// Two questions about live parameter changes:
//  1. does a strikePos change jump into a ringing note? (it must not)
//  2. how long does a stiffness redesign take now? (that is the latency)
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>
using Clock = std::chrono::steady_clock;

int main() {
    const double sr = 48000.0;
    dispersion::DispersionEngine e;
    dispersion::Params p; p.stiffness = 0.50f;
    e.prepare(sr, 512, 0.50f);
    e.snapParameters(p);

    // 1 s of a ringing note, then change strikePos mid-ring
    double l = 0, r = 0;
    std::vector<double> out;
    e.noteOn(60, 0.9, p);
    for (int i = 0; i < int(0.6 * sr); ++i) { e.processSample(p, l, r); out.push_back(l); }
    auto q = p; q.strikePos = 0.55f;
    const std::size_t changeAt = out.size();
    double maxJumpAfter = 0, maxJumpBefore = 0;
    for (int i = 0; i < int(0.4 * sr); ++i) {
        e.processSample(q, l, r);
        out.push_back(l);
        if (i > 0) {
            const double j = std::fabs(out.back() - out[out.size() - 2]);
            if (i < 240) maxJumpAfter = std::max(maxJumpAfter, j);       // 5 ms window
        }
    }
    for (std::size_t i = changeAt - 240; i < changeAt; ++i)
        maxJumpBefore = std::max(maxJumpBefore, std::fabs(out[i] - out[i - 1]));
    std::printf("strikePos change while the note rings: jump before %.6f, after %.6f (5 ms window)\n",
                maxJumpBefore, maxJumpAfter);
    std::printf("  -> %s\n", maxJumpAfter <= maxJumpBefore * 1.5 + 1e-4 ? "no pop (held back, applied on next strike)"
                                                                        : "POP");

    // does the NEXT strike carry the new geometry?
    e.noteOff(60);
    for (int i = 0; i < int(0.2 * sr); ++i) e.processSample(q, l, r);
    e.noteOn(60, 0.9, q);
    for (int i = 0; i < int(0.2 * sr); ++i) e.processSample(q, l, r);
    std::printf("next strike used pendingGeometry: %s\n",
                e.pendingGeometry_[60 - aether::kFirstMidiNote] == false ? "yes (flag cleared)" : "no");

    // stiffness redesign cost (this is the seconds of latency)
    for (float target : { 0.35f, 0.70f, 0.90f }) {
        const auto t0 = Clock::now();
        e.setStiffnessInstrument(target);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::printf("stiffness %.2f redesign: %7.1f ms\n", target, ms);
    }
    return 0;
}
