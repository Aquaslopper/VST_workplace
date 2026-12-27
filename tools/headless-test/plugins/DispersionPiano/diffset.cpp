// Field-by-field: the set the core designs vs the set the plugin retunes.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>

static void dumpKey(const char* who, const aether::KeyCoeffs& kc) {
    std::printf("  %-8s model %d  B %.2f  ns %d  yR %.5g sumZ %.5g  hOn %d kap %+.4f yH %.5g dH %.5f  taps %d/%d  dispM %d\n",
                who, int(kc.model), double(kc.B), kc.numStrings, double(kc.yR), double(kc.sumZ),
                int(kc.hOn), double(kc.hKappa), double(kc.hYR), double(kc.hDH), kc.tapNear, kc.tapFar, kc.dispM);
    for (int s = 0; s < kc.numStrings; ++s) {
        const auto& w = kc.wg[s];
        std::printf("           wg%d N %4d A %+.4f b0 %.6f a1 %+.5f Z %.4g wt %.4f | modal n %2d r[0] %.6f r[last] %.6f\n",
                    s, w.N, double(w.thiranA), double(w.lossB0), double(w.lossA1), double(w.Z), double(w.weight),
                    kc.modal[s].numModes,
                    kc.modal[s].numModes ? double(kc.modal[s].r[0]) : 0.0,
                    kc.modal[s].numModes ? double(kc.modal[s].r[std::size_t(kc.modal[s].numModes - 1)]) : 0.0);
    }
    std::printf("           hammer F0 %.4g p %.3f eps %.3f tau %.3g a %.6f cCur %.6g cPrev %.6g | lnDamper %.5g\n",
                kc.hammer.F0, kc.hammer.p, kc.hammer.eps, kc.hammer.tau, kc.hammer.a, kc.hammer.cCur, kc.hammer.cPrev,
                double(kc.lnDamperPerLoop));
}

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const double stiff = (argc > 1) ? std::atof(argv[1]) : 0.90;

    // (A) core design, exactly as prepare() does it, no plugin retune.
    aether::Engine core;
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = float(stiff); p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;

    // (B) plugin path
    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);
    auto* pluginSet = e.core->activeCoeffSetMutable();

    // (A) rebuild a plain core the same way, from the plugin's own baseline desc
    aether::InstrumentDesc desc = e.baseInstrument;
    dispersion::DispersionEngine::applyStiffnessToDesc(desc, p.stiffness);
    aether::EngineOptions opt;
    opt.workers = 0; opt.subBlock = 8; opt.modalFromKey = 64; opt.busMode = 2;
    opt.horizontal = true; opt.sleepEnabled = true; opt.designThreads = 1;
    core.setInstrument(desc);
    core.prepare(sr, 8, opt);
    core.setParam(aether::ParamId::Quality, 1.0f);
    core.updateCoefficients();
    auto* plainSet = core.activeCoeffSetMutable();

    std::printf("stiffness %.2f: core design (A) vs plugin retune (B)\n", stiff);
    for (int k : {3, 39}) {
        std::printf("key %d (%s)\n", k, k == 3 ? "the growing one" : "C4, the reported note");
        dumpKey("core", plainSet->keys[std::size_t(k)]);
        dumpKey("plugin", pluginSet->keys[std::size_t(k)]);
    }
    return 0;
}
