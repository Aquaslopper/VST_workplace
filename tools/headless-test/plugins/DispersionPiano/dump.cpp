// Dumps the coefficient set the *plugin* produces (after snapParameters) and
// checks every loop element for passivity: loss filter magnitude over all w,
// dispersion allpass pole radius, junction reflection, damper factor.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>

int main() {
    const double sr = 48000.0;
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = 0.90f; p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;

    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);

    auto* cs = e.core ? e.core->activeCoeffSetMutable() : nullptr;
    if (!cs) { std::printf("no coeffs\n"); return 1; }
    double worstLoss = 0, worstA2 = 0, worstRefl = 0; int badA2 = 0, n = 0;
    int minN = 1 << 30;
    for (int k = 0; k < aether::kNumKeys && k < aether::kNumKeys; ++k) {
        const auto& kc = cs->keys[std::size_t(k)];
        if (kc.model != aether::StringModel::Waveguide) continue;
        ++n;
        minN = std::min(minN, kc.wg[0].N);
        // 1. loss filter: |H(w)| = b0 / |1 + a1 e^-jw|, worst case at w=0 and w=pi
        const double a1 = kc.wg[0].lossA1, b0 = kc.wg[0].lossB0;
        for (int i = 0; i <= 64; ++i) {
            const double w = M_PI * i / 64.0;
            const double den = std::sqrt(1 + a1 * a1 + 2 * a1 * std::cos(w));
            worstLoss = std::max(worstLoss, den > 1e-9 ? b0 / den : 1e9);
        }
        // 2. dispersion allpass pole radius sqrt(a2) must stay below 1
        for (int j = 0; j < kc.dispM; ++j) {
            worstA2 = std::max(worstA2, double(kc.dispA2[j]));
            if (kc.dispA2[j] >= 1.0f || kc.dispA2[j] < 0.0f) ++badA2;
        }
        // 3. bridge junction: single-string reflection |2*yR*Z/(1+yR*sumZ) - 1|
        const double yR = kc.yR, sumZ = kc.sumZ, Z = kc.wg[0].Z;
        const double refl = std::fabs(2.0 * yR * Z / (1.0 + yR * sumZ) - 1.0);
        worstRefl = std::max(worstRefl, refl);
    }
    // Which keys ask the design for a first partial above the fit band?
    std::printf("keys whose FIRST partial lies above the fit band (fmax = min(0.45 fs, 12 kHz)):\n");
    const double fmax = std::min(0.45 * sr, 12000.0);
    int patho = 0;
    for (int k = 0; k < aether::kNumKeys; ++k) {
        const auto& kc = cs->keys[std::size_t(k)];
        const double f0 = double(kc.f0[0]);
        const double p1 = aether::partialHz(f0, double(kc.B), 1);
        if (p1 <= fmax) continue;
        ++patho;
        if (patho <= 14)
            std::printf("   key %2d  f0 %8.1f Hz  B %8.2f  partial1 %9.0f Hz  N %3d  thiranA %+.3f  dispM %d  rmsCents %.1f\n",
                        k, f0, double(kc.B), p1, kc.wg[0].N, double(kc.wg[0].thiranA), kc.dispM, double(kc.dispRmsCents));
    }
    std::printf("   total: %d of %d keys\n", patho, aether::kNumKeys);
    std::printf("plugin coeffs: %d waveguide keys, min N %d\n", n, minN);
    std::printf("   worst |loss filter| over all w: %.7f  (must be < 1)\n", worstLoss);
    std::printf("   worst dispersion a2 (pole radius^2): %.6f  sections with a2 >= 1: %d  (must be < 1)\n", worstA2, badA2);
    std::printf("   worst |single-string junction reflection|: %.5f  (must be < 1)\n", worstRefl);
    return 0;
}
