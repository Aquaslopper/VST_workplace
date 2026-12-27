// Offline benchmark for Dispersion Piano: load time + per-sample CPU.

// ---------------------------------------------------------------------------
// How to build and run (manual tool, not part of CI, exactly like the harness):
//
//   bench_engine.cpp needs no JUCE:
//     g++ -std=c++20 -O2 -DNDEBUG -Iplugins/DispersionPiano/source \
//         -Iplugins/DispersionPiano/source/aether/include \
//         tools/headless-test/plugins/DispersionPiano/bench_engine.cpp -o /tmp/bench_engine
//     /tmp/bench_engine load 1 1      # quality, design threads
//     /tmp/bench_engine cpu 2 1 1 25  # busMode, horizontal, quality, notes
//     /tmp/bench_engine hash 4        # audio checksum at N design threads
//
//   bench.cpp drives the plugin-side DispersionEngine and needs the headless
//   JUCE stubs; it prints load time (cold/warm/stiffness/re-prepare) and the
//   per-scenario cost in % of one core.
//
// Numbers in DESIGN.md 8 were produced this way. They are wall-clock on a
// 2-core 2.6 GHz Xeon sandbox: absolute values will differ on a real machine,
// ratios and the shape of the matrix will not.
// ---------------------------------------------------------------------------
// Not a correctness test: no assertion, no threshold. Prints numbers only.
#include "DispersionPianoDSP.h"

#include <chrono>
#include <cstdio>
#include <vector>

using Clock = std::chrono::steady_clock;
static double msSince(Clock::time_point a) {
    return std::chrono::duration<double, std::milli>(Clock::now() - a).count();
}

struct RenderStats { double wallMs = 0.0, audioSec = 0.0, peak = 0.0; };

// Renders `blocks` blocks of `blockSize`; `mutate` runs once per block (knob/bend).
template <typename Mutate>
static RenderStats render(dispersion::DispersionEngine& e, dispersion::Params& p,
                          int blocks, int blockSize, double sr, Mutate mutate) {
    RenderStats st;
    st.audioSec = double(blocks) * blockSize / sr;
    const auto t0 = Clock::now();
    for (int b = 0; b < blocks; ++b) {
        mutate(b, p);
        e.setBlockTargets(p);
        for (int i = 0; i < blockSize; ++i) {
            double l = 0.0, r = 0.0;
            e.processSample(p, l, r);
            const double a = std::max(std::abs(l), std::abs(r));
            if (a > st.peak) st.peak = a;
        }
    }
    st.wallMs = msSince(t0);
    return st;
}

static void report(const char* name, const RenderStats& s) {
    const double corePct = 100.0 * s.wallMs / (s.audioSec * 1000.0);
    std::printf("  %-34s audio %4.1fs  wall %8.1fms  = %6.1f%% of one core   peak %.3f\n",
                name, s.audioSec, s.wallMs, corePct, s.peak);
}

int main() {
    constexpr double sr = 48000.0;
    constexpr int blockSize = 512;
    std::printf("=== Dispersion Piano benchmark (O2, no sanitizer) ===\n");

    // ---- 1. Load time (this is what prepareToPlay costs) -------------------
    for (int rep = 0; rep < 3; ++rep) {
        dispersion::DispersionEngine e;
        dispersion::Params p;
        const auto t0 = Clock::now();
        e.prepare(sr, blockSize);
        e.snapParameters(p);
        std::printf("  prepare() instance %d: %8.1f ms%s\n", rep, msSince(t0),
                    rep == 0 ? "   <- first load, cold process-wide memo"
                             : "   <- memo warm (same process, same rate)");
    }
    // Non-default stiffness: before the fix this paid for a calibrated-default
    // design (prepare) plus a full redesign (worker). Now: one design.
    {
        dispersion::DispersionEngine e;
        dispersion::Params p;
        p.stiffness = 0.50f;
        const auto t0 = Clock::now();
        e.prepare(sr, blockSize, p.stiffness);
        e.snapParameters(p);
        std::printf("  prepare() stiffness=0.50 : %8.1f ms   <- one design, requested stiffness\n", msSince(t0));
    }
    // Re-prepare on the same instance (DAW buffer-size change / device restart).
    {
        dispersion::DispersionEngine e;
        dispersion::Params p;
        e.prepare(sr, blockSize);
        const auto t0 = Clock::now();
        e.prepare(sr, 256, p.stiffness);
        std::printf("  re-prepare (buffer 512->256): %8.1f ms\n", msSince(t0));
    }

    dispersion::DispersionEngine e;
    dispersion::Params p;
    e.prepare(sr, blockSize);
    e.snapParameters(p);

    // ---- 2. Idle (nothing sounding) ---------------------------------------
    {
        dispersion::Params q = p;
        report("idle silence", render(e, q, 470, blockSize, sr, [](int, dispersion::Params&) {}));
    }

    // ---- 3. Single note, then 10-note chord -------------------------------
    {
        dispersion::Params q = p;
        e.noteOn(60, 0.8, q);
        report("1 note (M60)", render(e, q, 470, blockSize, sr, [](int, dispersion::Params&) {}));
    }
    for (int n : {48, 52, 55, 59, 64, 67, 71, 74, 76, 79}) e.noteOn(n, 0.8, p);
    {
        dispersion::Params q = p;
        report("10-note chord (all released decay)", render(e, q, 470, blockSize, sr, [](int, dispersion::Params&) {}));
    }
    {
        // fresh voices for the next scenarios
        for (int n : {36, 40, 43, 47, 50, 53, 57, 60, 63, 66, 69, 72, 75, 78, 81}) e.noteOn(n, 0.9, p);
        dispersion::Params q = p;
        report("25-note cluster, pedal-ish", render(e, q, 470, blockSize, sr, [](int, dispersion::Params&) {}));
    }

    // ---- 4. Pitch bend sweeping every block (vibrato / bend gesture) ------
    {
        dispersion::Params q = p;
        report("25 notes + pitch bend sweeping", render(e, q, 470, blockSize, sr,
            [&](int b, dispersion::Params&) {
                e.setPitchBend(0.5 * std::sin(0.3 * double(b)));   // moves > 1e-4 every block
            }));
    }
    e.setPitchBend(0.0);

    // ---- 5. Knob drag on a retune-triggering parameter --------------------
    {
        dispersion::Params q = p;
        report("25 notes + stages knob dragging", render(e, q, 470, blockSize, sr,
            [](int b, dispersion::Params& pp) { pp.stages = 1 + ((b / 4) % 8); }));
        p.stages = dispersion::Defaults::dispersionStages;
    }
    {
        dispersion::Params q = p;
        report("25 notes + strikePos knob dragging", render(e, q, 470, blockSize, sr,
            [](int b, dispersion::Params& pp) { pp.strikePos = 0.10f + 0.0005f * float(b % 200); }));
        p.strikePos = dispersion::Defaults::strikePos;
    }

    // ---- 6. Cost of the design itself at the other quality levels ---------
    for (int ql : {0, 1, 2}) {
        dispersion::DispersionEngine q;
        dispersion::Params pp;
        // Quality is not exposed to users; measure it via the engine directly.
        const auto t0 = Clock::now();
        q.prepare(sr, blockSize);
        q.snapParameters(pp);
        (void) ql;   // see note in the report: quality is hardcoded in prepare()
        std::printf("  (quality %d: adapter hardcodes Standard; %.1f ms)\n", ql, msSince(t0));
        break;
    }
    std::printf("=== done ===\n");
    return 0;
}
