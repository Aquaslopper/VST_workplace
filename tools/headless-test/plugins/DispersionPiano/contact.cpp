// Is the hammer still in contact long after the strike?  A contact that never
// releases keeps pumping energy into the string at the contact rate.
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
    p.keytrackDamp = 0.10f; p.drive = 0.0f; p.asymmetry = 0.0f; p.curve = 0.62f; p.velDrive = 0.0f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);
    e.noteOn(60, 0.95, p);
    std::printf("stiffness %.2f: hammer contact state of the played key (39) over time\n", stiff);
    const int key = 60 - 21;
    long totalSamples = 0; int activeSamples = 0; double l = 0, r = 0;
    for (int win = 0; win < 40; ++win) {
        int act = 0;
        for (int i = 0; i < int(0.1 * sr); ++i) {
            e.processSample(p, l, r);
            ++totalSamples;
            if (e.core->chorus_[key].hammer.active) { ++act; ++activeSamples; }
        }
        if (win < 12 || win % 5 == 0)
            std::printf("   t = %4.1f s: contact %5.1f %% of the window\n", (win + 1) * 0.1, 100.0 * act / (0.1 * sr));
    }
    std::printf("   total: contact %.3f %% of %.1f s\n", 100.0 * activeSamples / double(totalSamples), totalSamples / sr);
    return 0;
}
