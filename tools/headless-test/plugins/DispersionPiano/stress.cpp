// What does the design produce at extreme stiffness? Prints loop-delay and
// Thiran-interpolator extremes (the Thiran allpass is stable only for |A| < 1).
#include "aether/AetherCore.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    const double stiffness = (argc > 1) ? std::atof(argv[1]) : 0.90;
    const double sr = 48000.0;
    aether::InstrumentDesc desc = aether::makeConcertGrand();
    std::string err;
    aether::applyInstrumentOverride(desc, aether::calibratedGrandJson(), &err);

    const double stiffRatio = (stiffness <= 0.14) ? std::max(0.08, stiffness / 0.14)
                                                  : std::pow(120.0, (stiffness - 0.14) / 0.86);
    const double dScale = std::clamp(std::pow(stiffRatio, 0.25), 0.40, 3.6);
    for (auto& ks : desc.keys) ks.coreDiameter = std::clamp(ks.coreDiameter * dScale, 0.0002, 0.0045);

    aether::EngineOptions opt;
    opt.workers = 0; opt.subBlock = 8; opt.modalFromKey = 64; opt.deferDesign = false;
    opt.busMode = 2; opt.horizontal = true; opt.sleepEnabled = true; opt.designThreads = 1;
    aether::Engine e;
    e.setInstrument(desc);
    e.setParam(aether::ParamId::Quality, 1.0f);
    e.prepare(sr, 8, opt);
    e.updateCoefficients();

    auto* cs = e.activeCoeffSetMutable();
    if (!cs) { std::printf("no coeffs\n"); return 1; }
    double maxAbsA = 0.0, worstRms = 0.0, minR = 1e9, maxPd = 0;
    int outside = 0, wgKeys = 0, stubby = 0;
    for (int k = 0; k < aether::kNumKeys; ++k) {
        const auto& kc = cs->keys[std::size_t(k)];
        if (kc.dispM <= 0 && kc.model == aether::StringModel::Modal) continue;
        ++wgKeys;
        if (kc.dispM == 0) ++stubby;                       // fit produced no sections at all
        worstRms = std::max(worstRms, double(kc.dispRmsCents));
        for (int i = 0; i < kc.numStrings; ++i) {
            maxAbsA = std::max(maxAbsA, double(std::fabs(kc.wg[i].thiranA)));
            if (std::fabs(kc.wg[i].thiranA) >= 1.0) ++outside;
        }
    }
    // Per-key feasibility: R = fs/f - (phase delay of loss filter + dispersion)
    // is the delay left for the integer+fractional part. R < 0 means the design
    // asked for a loop shorter than the dispersion cascade itself.
    if (argc > 2) {
        std::printf("   key  f0(Hz)   fs/f    filterPd      R      N   thiranA\n");
        for (int k = 0; k < aether::kNumKeys; ++k) {
            const auto& kc = cs->keys[std::size_t(k)];
            if (kc.model != aether::StringModel::Waveguide || kc.dispM <= 0) continue;
            const double f = std::max(1e-6, double(kc.f0[0]));
            const double w = 2.0 * M_PI * f / sr;
            double pd = aether::phaseDelayOnePole(double(kc.wg[0].lossA1), w);
            for (int j = 0; j < kc.dispM; ++j) {
                const double a1 = kc.dispA1[j], a2 = kc.dispA2[j];
                const double r = std::sqrt(std::max(0.0, a2));
                const double th = std::acos(std::clamp(-a1 / std::max(1e-12, 2.0 * r), -1.0, 1.0));
                pd += aether::phaseDelayAllpass2(r, th, w);
            }
            // Horizontal plane: designed at fh = fi * hRho, same dispersion.
            const double hRho = (kc.hOn && cs->keys[std::size_t(k)].hKappa != 0.0f) ? 0.0 : 0.0;
            (void)hRho;
            const double period = sr / f;
            std::printf("   %3d  %7.2f  %6.1f  %9.2f  %8.2f  %3d  %+7.4f | hOn %d Nh %3d %+7.4f\n",
                        k, f, period, pd, period - pd, kc.wg[0].N, double(kc.wg[0].thiranA),
                        int(kc.hOn), kc.wgH[0].N, double(kc.wgH[0].thiranA));
        }
    }
    std::printf("stiffness %.2f (dScale x%.2f): waveguide keys %d, keys whose fit gave 0 sections %d\n"
                "   max |thiranA| %.4f   keys with |A| >= 1 (unstable allpass): %d\n"
                "   worst dispersion residual %.3f cents\n",
                stiffness, dScale, wgKeys, stubby, maxAbsA, outside, worstRms);
    return 0;
}
