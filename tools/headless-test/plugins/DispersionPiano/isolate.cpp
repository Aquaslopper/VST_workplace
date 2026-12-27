// Render the CORE with the coefficients the plugin produced, bypassing the
// plugin's per-sample chain. Isolates "plugin coefficients" from "plugin chain".
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>
#include <vector>

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const bool pluginChain = (argc > 1) ? std::atoi(argv[1]) != 0 : false;
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = 0.90f; p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.0f; p.asymmetry = 0.0f; p.curve = 0.62f; p.velDrive = 0.0f;
    p.wear = 0.0f; p.pitchDrift = 0.0f; p.dampDrift = 0.0f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);

    const int total = int(6.0 * sr);
    std::vector<float> out(std::size_t(total), 0.0f);
    if (pluginChain) {
        e.noteOn(60, 0.95, p);
        double l = 0, r = 0;
        for (int i = 0; i < total; ++i) { e.processSample(p, l, r); out[std::size_t(i)] = float(0.5 * (l + r)); }
    } else {
        std::vector<float> L(std::size_t(total), 0.f), R(std::size_t(total), 0.f);
        aether::Event on; on.frame = 0; on.type = aether::EventType::NoteOn;
        on.data1 = 60; on.data2 = 95;
        // The plugin core is prepared for kChunkSize = 8 frame blocks.
        const int B = 8;
        e.core->process(L.data(), R.data(), B, &on, 1);
        for (int b = B; b < total; b += B)
            e.core->process(L.data() + b, R.data() + b, B, nullptr, 0);
        for (int i = 0; i < total; ++i) out[std::size_t(i)] = 0.5f * (L[std::size_t(i)] + R[std::size_t(i)]);
    }
    std::printf("%s: rms per 0.5 s:", pluginChain ? "plugin chain" : "core only (plugin coefficients)");
    double flipsPrev = 0; int flips = 0; double peak = 0;
    for (int b = 0; b + int(0.5 * sr) <= total; b += int(0.5 * sr)) {
        double s = 0;
        for (int i = b; i < b + int(0.5 * sr); ++i) {
            const double x = out[std::size_t(i)];
            s += x * x; peak = std::max(peak, std::fabs(x));
            if (i > b && (x > 0) != (flipsPrev > 0)) ++flips;
            flipsPrev = x;
        }
        std::printf(" %.3f", std::sqrt(s / int(0.5 * sr)));
    }
    std::printf("\n   peak %.3f  sign flips %.1f %%\n", peak, 100.0 * flips / double(total - 1));
    return 0;
}
