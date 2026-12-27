// How large is the soundboard velocity that returns into the string junctions?
// That number is the yardstick for the clamp ceiling: it must be far above the
// normal signal (so the clamp never colours the instrument) and far below the
// runaway (so the clamp actually stops it).
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static double argd(int argc, char** argv, const char* key, double def) {
    const std::size_t n = std::strlen(key);
    for (int i = 1; i < argc; ++i)
        if (std::strncmp(argv[i], key, n) == 0 && argv[i][n] == '=') return std::atof(argv[i] + n + 1);
    return def;
}

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const double stiff = argd(argc, argv, "stiffness", 0.50);
    const int note = int(argd(argc, argv, "note", 60));
    dispersion::Params p;
    if (argd(argc, argv, "default", 0) != 0) { /* keep the plugin defaults */ }
    else {
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = float(stiff); p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    }
    dispersion::DispersionEngine eng;
    eng.prepare(sr, 512, p.stiffness);
    eng.snapParameters(p);

    auto* core = eng.core.get();
    const int total = int(3.0 * sr);
    std::vector<float> L(8), R(8);
    const bool chord = argd(argc, argv, "chord", 0) != 0;
    std::vector<aether::Event> ev;
    const int notes[] = {36, 48, 55, 60, 64, 72, 84};
    if (chord) {
        for (int n : notes) {
            aether::Event e2; e2.frame = 0; e2.type = aether::EventType::NoteOn;
            e2.data1 = uint8_t(n); e2.data2 = 96; ev.push_back(e2);
        }
    } else {
        aether::Event e2; e2.frame = 0; e2.type = aether::EventType::NoteOn;
        e2.data1 = uint8_t(note); e2.data2 = 96; ev.push_back(e2);
    }
    core->process(L.data(), R.data(), 8, ev.data(), int(ev.size()));
    double vbMax = 0, outMax = 0;
    for (int b = 8; b < total; b += 8) {
        core->process(L.data(), R.data(), 8, nullptr, 0);
        for (int z = 0; z < aether::kNumZones; ++z)
            for (int s = 0; s < 8; ++s) vbMax = std::max(vbMax, double(std::fabs(core->vbPred_[z][s])));
        for (int i = 0; i < 8; ++i) outMax = std::max(outMax, std::fabs(0.5 * (double(L[i]) + double(R[i]))));
    }
    std::printf("stiffness %.2f %s: max |board velocity returned to the strings| = %.4f, "
                "max |output| = %.3f\n", stiff, chord ? "7-note fff chord" : "single fff note", vbMax, outMax);
    return 0;
}
