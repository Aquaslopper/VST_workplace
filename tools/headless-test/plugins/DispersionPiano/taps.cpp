// Does the retuned loop length still fit the buffer that prepare() allocated?
// N >= cap makes the write pointer run into the sample being read: the delay
// line degenerates and the loop excites itself.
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
    std::printf("stiffness %.2f  (N vs allocated buffer cap, and the taps)\n", stiff);
    int bad = 0, checked = 0;
    for (int k = 0; k < aether::kNumKeys; ++k) {
        const auto& kc = cs->keys[std::size_t(k)];
        const auto& c = e.core->chorus_[k];
        if (kc.model != aether::StringModel::Waveguide) continue;
        for (int s = 0; s < kc.numStrings; ++s) {
            ++checked;
            if (c.cap[s] > 0 && kc.wg[s].N >= c.cap[s]) {
                ++bad;
                if (bad <= 8)
                    std::printf("   key %2d string %d: N %4d  cap %4d  taps %d/%d  -> LOOP OVERRUNS ITS BUFFER\n",
                                k, s, kc.wg[s].N, c.cap[s], kc.tapNear, kc.tapFar);
            }
            if (kc.tapFar >= kc.wg[s].N)
                std::printf("   key %2d string %d: tapFar %d >= N %d\n", k, s, kc.tapFar, kc.wg[s].N);
        }
    }
    std::printf("   %d of %d string buffers overrun (N >= cap)\n", bad, checked);
    return 0;
}
