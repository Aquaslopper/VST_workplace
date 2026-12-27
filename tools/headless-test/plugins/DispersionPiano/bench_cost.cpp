// Where the RAM and the CPU actually go: sizes per structure, and the render
// cost of each subsystem, measured by ablation (same buffer, one at a time).
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

static long rssKb() {
    std::ifstream f("/proc/self/status"); std::string l;
    while (std::getline(f, l)) if (l.rfind("VmRSS:", 0) == 0) return std::atol(l.c_str() + 6);
    return -1;
}
using namespace aether;
using Clock = std::chrono::steady_clock;

int main() {
    std::printf("== RAM ==\n");
    std::printf("sizeof(KeyCoeffs)  %7zu B  x88 = %5.2f MB per slot\n", sizeof(KeyCoeffs), sizeof(KeyCoeffs) * 88.0 / 1048576);
    std::printf("   ModalString     %7zu B  (8 arrays x kMaxStringModes=%d)\n", sizeof(ModalString), int(kMaxStringModes));
    std::printf("   WaveguideString %7zu B\n", sizeof(WaveguideString));
    std::printf("sizeof(CoeffSet)   %7zu B  x88 keys = %5.2f MB, x3 slots = %5.2f MB\n",
        sizeof(CoeffSet), sizeof(CoeffSet) / 1048576.0, 3.0 * sizeof(CoeffSet) / 1048576.0);
    std::printf("BoardCoeffs        %7zu B  (kMaxBoardModes=%d)\n", sizeof(BoardCoeffs), int(kMaxBoardModes));

    dispersion::DispersionEngine e;
    dispersion::Params p; p.stiffness = 0.50f;
    const long r0 = rssKb();
    e.prepare(48000.0, 512, 0.50f);
    e.snapParameters(p);
    const long r1 = rssKb();
    long long lines = 0;
    for (int k = 0; k < kNumKeys; ++k) for (int s = 0; s < 3; ++s) lines += e.core->chorus_[k].cap[s];
    std::printf("prepare()+snapParameters(): +%.2f MB RSS   (string delay lines %.2f MB)\n", (r1 - r0) / 1024.0, lines * 4.0 / 1048576);

    std::printf("\n== CPU (ms of CPU per second of audio, 25 notes held) ==\n");
    auto run = [&](const char* what, int keys, int stages, bool hOn, int strings) {
        dispersion::Params q = p; q.stages = stages;
        dispersion::DispersionEngine en;
        en.prepare(48000.0, 512, q.stiffness);
        en.snapParameters(q);
        // force the coefficient knobs the ablation needs
        for (int k = 0; k < kNumKeys; ++k) {
            auto& kc = const_cast<KeyCoeffs&>(en.core->activeCoefficients().keys[std::size_t(k)]);
            kc.hOn = hOn; kc.numStrings = strings;
        }
        std::vector<float> L(512), R(512);
        std::vector<aether::Event> on;
        on.resize(std::size_t(keys));
        for (int i = 0; i < keys; ++i) {
            on[std::size_t(i)].frame = 0;
            on[std::size_t(i)].type  = aether::EventType::NoteOn;
            on[std::size_t(i)].data1 = (uint8_t)(48 + i);
            on[std::size_t(i)].data2 = 110;
        }
        auto t0 = Clock::now();
        for (int b = 0; b < 94; ++b) {                 // 94 x 512 = 1 s at 48 kHz
            std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
            for (int k = 0; k < 512; k += 8)
                en.core->process(L.data() + k, R.data() + k, 8,
                                 b == 0 ? on.data() : nullptr, b == 0 ? keys : 0);
        }
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        std::printf("  %-34s %7.1f ms/s  (%.1f %% of one core)\n", what, ms, ms / 10.0);
    };
    run("full (as shipped)",            25, 8, true, 3);
    run("horizontal plane off",         25, 8, false, 3);
    run("dispersion stages 8 -> 4",     25, 4, true, 3);
    run("dispersion stages 8 -> 0",     25, 0, true, 3);
    run("1 unison string instead of 3", 25, 8, true, 1);
    run("1 note",                        1, 8, true, 3);
    return 0;
}
