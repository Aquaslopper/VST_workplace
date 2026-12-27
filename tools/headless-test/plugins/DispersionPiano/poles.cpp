// Full pole audit of a coefficient set: every recursive element must have its
// poles strictly inside the unit circle.  Reports the worst offender per type.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>
#include <complex>

// Largest root magnitude of z^2 + a1 z + a2
static double pole2(double a1, double a2) {
    const std::complex<double> disc = std::complex<double>(a1 * a1 - 4.0 * a2, 0.0);
    const std::complex<double> sq = std::sqrt(disc);
    const double r1 = std::abs((-a1 + sq) / 2.0), r2 = std::abs((-a1 - sq) / 2.0);
    return std::max(r1, r2);
}

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const double stiff = (argc > 1) ? std::atof(argv[1]) : 0.90;
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = float(stiff); p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);
    auto* cs = e.core->activeCoeffSetMutable();
    std::printf("stiffness %.2f\n", stiff);

    double worstDisp = 0, worstDuplex = 0, worstModal = 0, worstBoard = 0;
    int kDisp = -1, kDup = -1, kMod = -1, kBoard = -1;
    for (int k = 0; k < aether::kNumKeys; ++k) {
        const auto& kc = cs->keys[std::size_t(k)];
        for (int j = 0; j < kc.dispM; ++j) {
            const double r = std::sqrt(std::max(0.0f, kc.dispA2[j]));
            if (r > worstDisp) { worstDisp = r; kDisp = k; }
        }
        for (int m = 0; m < kc.duplex.numModes; ++m) {
            const double r = pole2(kc.duplex.a1[m], kc.duplex.a2[m]);
            if (r > worstDuplex) { worstDuplex = r; kDup = k; }
        }
        for (int s = 0; s < kc.numStrings; ++s) {
            for (int m = 0; m < kc.modal[s].numModes; ++m) {
                const double r = kc.modal[s].r[std::size_t(m)];
                if (r > worstModal) { worstModal = r; kMod = k; }
            }
            for (int m = 0; m < kc.modalH[s].numModes; ++m) {
                const double r = kc.modalH[s].r[std::size_t(m)];
                if (r > worstModal) { worstModal = r; kMod = k; }
            }
        }
    }
    for (int m = 0; m < cs->board.numModes; ++m) {
        const double r = pole2(cs->board.a1[std::size_t(m)], cs->board.a2[std::size_t(m)]);
        if (r > worstBoard) { worstBoard = r; kBoard = m; }
    }
    std::printf("  worst dispersion pole radius  %.6f  (key %d)   %s\n", worstDisp, kDisp, worstDisp < 1 ? "ok" : "UNSTABLE");
    std::printf("  worst duplex pole radius      %.6f  (key %d)   %s\n", worstDuplex, kDup, worstDuplex < 1 ? "ok" : "UNSTABLE");
    std::printf("  worst modal pole radius       %.6f  (key %d)   %s\n", worstModal, kMod, worstModal < 1 ? "ok" : "UNSTABLE");
    std::printf("  worst board pole radius       %.6f  (mode %d)  %s\n", worstBoard, kBoard, worstBoard < 1 ? "ok" : "UNSTABLE");

    // Duplex detail: the modes that are actually used by the played key.
    for (int k : {27, 39, 45}) {
        const auto& kc = cs->keys[std::size_t(k)];
        std::printf("  key %2d duplex: modes %d", k, kc.duplex.numModes);
        for (int m = 0; m < kc.duplex.numModes; ++m)
            std::printf("  [a1 %+.4f a2 %.5f -> r %.5f @ %.0f Hz]", kc.duplex.a1[m], kc.duplex.a2[m],
                        pole2(kc.duplex.a1[m], kc.duplex.a2[m]), kc.duplex.freq);
        std::printf("\n");
    }
    return 0;
}
