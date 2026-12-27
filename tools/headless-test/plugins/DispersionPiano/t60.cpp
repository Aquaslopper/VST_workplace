// T60 of the waveguide loss model versus frequency, for the played keys.
// A string must damp high partials FASTER than low ones.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>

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
    std::printf("stiffness %.2f: T60 of the loss filter per frequency (note 60 = key 39)\n", stiff);
    std::printf("  key    N    a1      b0   | loop delay |  T60@1k   T60@5k  T60@10k  T60@16k  T60@20k\n");
    for (int k : {27, 39, 45, 51}) {
        const auto& kc = cs->keys[std::size_t(k)];
        const double a1 = kc.wg[0].lossA1, b0 = kc.wg[0].lossB0;
        const double loop = double(kc.wg[0].N) + 1.0;   // + fractional delay, ~1 sample
        std::printf("  %3d %4d  %+.3f  %.5f  %8.1f  ", k, kc.wg[0].N, a1, b0, loop);
        for (double f : {1000.0, 5000.0, 10000.0, 16000.0, 20000.0}) {
            const double w = 2.0 * M_PI * f / sr;
            const double den = std::sqrt(1.0 + a1 * a1 + 2.0 * a1 * std::cos(w));
            const double H = b0 / std::max(1e-12, den);
            const double t60 = H >= 1.0 ? 1e9 : 6.907755 / (std::log(1.0 / H) * sr / loop);
            std::printf("%8.2f", t60);
        }
        std::printf("\n");
    }
    return 0;
}
