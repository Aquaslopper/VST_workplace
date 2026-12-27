// Matrix benchmark on aether::Engine directly: isolates the cost of each option.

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
// Usage: bench2 load <quality>  |  bench2 cpu <busMode> <horizontal> <quality> <notes>
#include "aether/AetherCore.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <cstring>
#include <string>

using Clock = std::chrono::steady_clock;
static double msSince(Clock::time_point a) {
    return std::chrono::duration<double, std::milli>(Clock::now() - a).count();
}

int main(int argc, char** argv) {
    constexpr double sr = 48000.0;
    if (argc < 2) { std::printf("usage: load <q> | cpu <bus> <horiz> <q> <notes>\n"); return 2; }
    const bool loadOnly = (std::string(argv[1]) == "load");
    const bool hashOnly = (std::string(argv[1]) == "hash");
    const bool fidOnly  = (std::string(argv[1]) == "fidelity");
    const int quality = loadOnly ? std::atoi(argv[2]) : (hashOnly ? 1 : (fidOnly ? std::atoi(argv[2]) : std::atoi(argv[4])));

    aether::EngineOptions opt;
    opt.workers = 0;
    opt.subBlock = 8;
    opt.modalFromKey = 64;
    opt.deferDesign = false;
    opt.busMode = loadOnly ? 2 : (hashOnly || fidOnly ? 2 : std::atoi(argv[2]));
    opt.horizontal = loadOnly ? true : (hashOnly || fidOnly ? true : (std::atoi(argv[3]) != 0));
    opt.sleepEnabled = true;
    opt.designThreads = loadOnly ? ((argc > 3) ? std::atoi(argv[3]) : 1)
                                 : ((argc > 8) ? std::atoi(argv[8]) : 1);

    aether::Engine e;
    e.setInstrument(aether::makeConcertGrand());
    e.setParam(aether::ParamId::Quality, float(quality));
    e.setParam(aether::ParamId::RoomOn, 1.0f);
    e.setParam(aether::ParamId::SympResonance, 1.0f);
    e.setParam(aether::ParamId::Duplex, 0.65f);
    e.setParam(aether::ParamId::OutputGain, -12.5f);

    const auto t0 = Clock::now();
    e.prepare(sr, 8, opt);
    e.updateCoefficients();
    const double loadMs = msSince(t0);
    if (loadOnly) { std::printf("load q=%d : %8.1f ms\n", quality, loadMs); return 0; }

    if (std::string(argv[1]) == "hash") {   // argv[2] = designThreads
        opt.designThreads = std::atoi(argv[2]);
        e.prepare(sr, 8, opt); e.updateCoefficients();
        std::vector<aether::Event> ev;
        for (int n : {36, 48, 55, 60, 64, 72, 84}) {
            aether::Event x; x.frame = 0; x.type = aether::EventType::NoteOn;
            x.data1 = uint8_t(n); x.data2 = 96; ev.push_back(x);
        }
        std::vector<float> L(256), R(256);
        e.process(L.data(), R.data(), 256, ev.data(), int(ev.size()));
        unsigned long long h = 1469598103934665603ULL;
        for (int b = 0; b < 600; ++b) {
            e.process(L.data(), R.data(), 256, nullptr, 0);
            for (int i = 0; i < 256; ++i) {
                unsigned u; std::memcpy(&u, &L[i], 4);
                h = (h ^ u) * 1099511628211ULL;
                std::memcpy(&u, &R[i], 4);
                h = (h ^ u) * 1099511628211ULL;
            }
        }
        std::printf("hash threads=%d : %016llx\n", opt.designThreads, h);
        return 0;
    }
    if (std::string(argv[1]) == "fidelity") {   // argv[2] = quality
        const int ql = std::atoi(argv[2]);
        e.setParam(aether::ParamId::Quality, float(ql));
        opt.modalFromKey = 64;
        e.prepare(sr, 8, opt);
        e.updateCoefficients();
        auto* cs = e.activeCoeffSetMutable();
        if (!cs) { std::printf("no coeff set\n"); return 1; }
        double worst = 0, sum = 0; int n = 0, sections = 0, partials = 0, board = cs->board.numModes;
        for (int k = 0; k < aether::kNumKeys; ++k) {
            const auto& kc = cs->keys[std::size_t(k)];
            if (kc.dispM <= 0) continue;
            worst = std::max(worst, double(kc.dispRmsCents));
            sum += double(kc.dispRmsCents); ++n;
            sections = kc.dispM; partials = kc.dispFitPartials;
        }
        std::printf("quality %d : dispersion sections %d, fit partials %2d, board modes %3d | "
                    "inharmonicity error: mean %.3f cents, worst %.3f cents (over %d waveguide keys)\n",
                    ql, sections, partials, board, n ? sum / n : 0.0, worst, n);
        return 0;
    }
    const int notes = std::atoi(argv[5]);
    const float roomOn = (argc > 6) ? float(std::atof(argv[6])) : 1.0f;
    const int modalFrom = (argc > 7) ? std::atoi(argv[7]) : 64;
    e.setParam(aether::ParamId::RoomOn, roomOn);
    if (argc > 7) { opt.modalFromKey = modalFrom; e.prepare(sr, 8, opt); e.updateCoefficients(); }
    std::vector<aether::Event> ev;
    const int ks[] = {36, 40, 43, 47, 50, 53, 57, 60, 63, 66, 69, 72, 75, 78, 81, 84, 45, 48, 52, 55, 59, 64, 67, 71, 74};
    for (int i = 0; i < notes && i < 25; ++i) {
        aether::Event n; n.frame = 0; n.type = aether::EventType::NoteOn;
        n.data1 = uint8_t(ks[i]); n.data2 = 90; ev.push_back(n);
    }
    std::vector<float> L(2048), R(2048);
    e.process(L.data(), R.data(), 256, ev.data(), int(ev.size()));   // strike
    const int blocks = 940;                                          // ~5 s at 256
    const auto t1 = Clock::now();
    for (int b = 0; b < blocks; ++b) e.process(L.data(), R.data(), 256, nullptr, 0);
    const double wall = msSince(t1);
    const double audioSec = double(blocks) * 256 / sr;
    std::printf("cpu bus=%d horiz=%d q=%d notes=%2d : %6.1f%% of one core\n",
                opt.busMode, int(opt.horizontal), quality, notes, 100.0 * wall / (audioSec * 1000.0));
    return 0;
}
