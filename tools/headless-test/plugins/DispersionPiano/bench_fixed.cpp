// The 1-note cost barely differs from the 25-note cost (167 vs 357 ms/s), so the
// fixed per-sample chain dominates. Which part?
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>
using Clock = std::chrono::steady_clock;

int main() {
    auto run = [&](const char* what, int keys, float room, float boardLevel, bool idle) {
        dispersion::DispersionEngine e;
        dispersion::Params p; p.stiffness = 0.50f;
        e.prepare(48000.0, 512, 0.50f);
        e.snapParameters(p);
        e.core->setParam(aether::ParamId::RoomOn, room);
        e.core->setParam(aether::ParamId::BoardLevel, boardLevel);
        std::vector<float> L(512), R(512);
        std::vector<aether::Event> on;
        on.resize(std::size_t(keys));
        for (int i = 0; i < keys; ++i) {
            on[std::size_t(i)].frame = 0; on[std::size_t(i)].type = aether::EventType::NoteOn;
            on[std::size_t(i)].data1 = (uint8_t)(48 + i); on[std::size_t(i)].data2 = 110;
        }
        auto t0 = Clock::now();
        for (int b = 0; b < 94; ++b) {
            std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
            for (int k = 0; k < 512; k += 8)
                e.core->process(L.data() + k, R.data() + k, 8,
                                (!idle && b == 0) ? on.data() : nullptr, (!idle && b == 0) ? keys : 0);
        }
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::printf("  %-40s %6.1f ms/s  (%4.1f %%)\n", what, ms, ms / 10.0);
    };
    std::printf("CPU per second of audio (48 kHz):\n");
    run("idle, nothing played",            0, 1.0f, 1.01f, true);
    run("1 note, room on, board 1.01",     1, 1.0f, 1.01f, false);
    run("1 note, room off",                1, 0.0f, 1.01f, false);
    run("1 note, room off, board 0",       1, 0.0f, 0.0f,  false);
    run("1 note, room on, board 0",        1, 1.0f, 0.0f,  false);
    run("25 notes, room off, board 0",    25, 0.0f, 0.0f,  false);
    return 0;
}
