// Why a knob move stalls: what does one parameter apply cost, per chunk?
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <chrono>
#include <cstdio>
#include <vector>
using Clock = std::chrono::steady_clock;

int main() {
    dispersion::DispersionEngine e;
    dispersion::Params p;
    p.stiffness = 0.50f;
    e.prepare(48000.0, 512, 0.50f);
    e.snapParameters(p);
    auto t = [&](const char* what, auto&& fn) {
        const auto t0 = Clock::now();
        fn();
        std::printf("  %-46s %8.3f ms\n", what, std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    };
    std::printf("cost of one parameter apply (88 keys):\n");
    t("no change (early out)",            [&] { e.applyRealtimeCoreParams(p, 0.0); });
    { auto q = p; q.strikePos = 0.40f;  t("strikePos change (geometry retune)", [&] { e.applyRealtimeCoreParams(q, 0.0); }); }
    { auto q = p; q.stages = 2;         t("stages change",                      [&] { e.applyRealtimeCoreParams(q, 0.0); }); }
    { auto q = p; q.decaySec = 12.0f;   t("decay change (loss only)",            [&] { e.applyRealtimeCoreParams(q, 0.0); }); }
    { auto q = p; q.unisonCents = 8.0f; t("unison change",                       [&] { e.applyRealtimeCoreParams(q, 0.0); }); }
    // with wear > 0 the damping gets a chaotic modulation every chunk, so the
    // loss path cannot early-out: that is the per-chunk cost while playing.
    { auto q = p; q.wear = 0.48f; q.dampDrift = 0.52f;
      t("damping swing from chaos (each chunk)", [&] { for (int i = 0; i < 100; ++i) e.applyRealtimeCoreParams(q, 0.01 * (i % 7)); }); }
    std::printf("(last line: 100 applies, i.e. per-chunk cost x100)\n");
    // What one geometry retune would cost if it ran per chunk at 6 kHz:
    std::printf("\nbudget: a chunk is %.3f ms (8 samples at 48 kHz)\n", 8.0 / 48.0);
    return 0;
}
