// Which stage sustains the ~16 kHz tone at high stiffness?  The artefact is
// note-independent, so it is not a string resonance.  Bisect with the engine's
// structural switches (rigid bridge = no soundboard, horizontal plane on/off).
//   bench_loop stiffness=0.90 note=60 rigid=1 horiz=1 bus=2
#include "aether/AetherCore.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static double argd(int argc, char** argv, const char* key, double def) {
    const size_t n = std::strlen(key);
    for (int i = 1; i < argc; ++i)
        if (std::strncmp(argv[i], key, n) == 0 && argv[i][n] == '=')
            return std::atof(argv[i] + n + 1);
    return def;
}

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const double stiffness = argd(argc, argv, "stiffness", 0.90);
    const int note = int(argd(argc, argv, "note", 60));
    const bool rigid = argd(argc, argv, "rigid", 0) != 0;
    const bool horiz = argd(argc, argv, "horiz", 1) != 0;
    const int bus = int(argd(argc, argv, "bus", 2));

    aether::InstrumentDesc desc = aether::makeConcertGrand();
    std::string err;
    aether::applyInstrumentOverride(desc, aether::calibratedGrandJson(), &err);
    const double stiffRatio = (stiffness <= 0.14) ? std::max(0.08, stiffness / 0.14)
                                                  : std::pow(120.0, (stiffness - 0.14) / 0.86);
    const double dScale = std::clamp(std::pow(stiffRatio, 0.25), 0.40, 3.6);
    for (auto& ks : desc.keys) ks.coreDiameter = std::clamp(ks.coreDiameter * dScale, 0.0002, 0.0045);

    aether::EngineOptions opt;
    opt.workers = 0; opt.subBlock = 8; opt.modalFromKey = 64; opt.deferDesign = false;
    opt.busMode = bus; opt.horizontal = horiz; opt.rigidBridge = rigid; opt.sleepEnabled = true;
    opt.designThreads = 1;
    aether::Engine e;
    e.setInstrument(desc);
    e.setParam(aether::ParamId::Quality, 1.0f);
    e.prepare(sr, int(argd(argc, argv, "maxblock", 8)), opt);
    // The plugin's own baseline parameter set (DispersionPianoDSP.h:513-525).
    // symp/duplex/room can be switched off individually to bisect the loop.
    e.setParam(aether::ParamId::VelocityCurve, 0.85f);
    e.setParam(aether::ParamId::MicPreset, 2.0f);
    e.setParam(aether::ParamId::MicDistance, 1.53f);
    e.setParam(aether::ParamId::BoardLevel, 1.01f);
    e.setParam(aether::ParamId::Lid, 2.0f);
    e.setParam(aether::ParamId::RoomOn, float(argd(argc, argv, "room", 1)));
    e.setParam(aether::ParamId::RoomSize, 0.20f);
    e.setParam(aether::ParamId::ReverbTime, 0.65f);
    e.setParam(aether::ParamId::StereoWidth, 0.85f);
    e.setParam(aether::ParamId::SympResonance, float(argd(argc, argv, "symp", 1)));
    e.setParam(aether::ParamId::Duplex, float(argd(argc, argv, "duplex", 0.65)));
    e.setParam(aether::ParamId::OutputGain, -12.5f);
    e.updateCoefficients();

    // The engine swaps cs_ to the audio-owned slot on the first process()
    // call, so mutate only after that adoption or the write is discarded.
    {
        float tl[8] = {0}, tr[8] = {0};
        e.process(tl, tr, 8, nullptr, 0);
    }
    // Optional: force the loss coefficients (the plugin's decay=28 s retune
    // leaves ~7e-5 per round trip, i.e. an almost lossless resonator).
    const double forceB0 = argd(argc, argv, "b0", -1);
    const double forceA1 = argd(argc, argv, "a1", -999);
    if (forceB0 > 0 && e.activeCoeffSetMutable()) {
        auto* csm = e.activeCoeffSetMutable();
        for (int k = 0; k < aether::kNumKeys; ++k) {
            auto& kc = csm->keys[std::size_t(k)];
            for (int s2 = 0; s2 < kc.numStrings; ++s2) {
                kc.wg[s2].lossB0 = float(forceB0);
                kc.wgH[s2].lossB0 = float(forceB0);
                if (forceA1 > -900) {
                    kc.wg[s2].lossA1 = float(forceA1);
                    kc.wgH[s2].lossA1 = float(forceA1);
                }
            }
        }
    }

    if (forceB0 > 0) {
        auto* chk = e.activeCoeffSetMutable();
        std::printf("   [forced loss: requested b0 %.5f a1 %+.5f -> key 39 reads b0 %.5f a1 %+.5f]\n",
                    forceB0, forceA1, chk ? double(chk->keys[39].wg[0].lossB0) : -1.0,
                    chk ? double(chk->keys[39].wg[0].lossA1) : -1.0);
    }

    const int total = int(2.0 * 48000);
    std::vector<float> l(size_t(total), 0.f), r(size_t(total), 0.f);
    aether::Event on; on.frame = 0; on.type = aether::EventType::NoteOn;
    on.data1 = uint8_t(note); on.data2 = 100;
    e.process(l.data(), r.data(), 256, &on, 1);

    for (int b = 256; b < total; b += 256)
        e.process(l.data() + b, r.data() + b, std::min(256, total - b), nullptr, 0);
    double peak = 0, rms[8] = {0}; int flips = 0; double prev = 0;
    for (int i = 0; i < total; ++i) {
        const double x = 0.5 * (double(l[size_t(i)]) + double(r[size_t(i)]));
        peak = std::max(peak, std::fabs(x));
        rms[(i / (total / 8)) % 8] += x * x;
        if ((x > 0) != (prev > 0)) ++flips;
        prev = x;
    }
    std::printf("stiff %.2f note %d rigid %d horiz %d bus %d | peak %.3f rms:", stiffness, note,
                int(rigid), int(horiz), bus, peak);
    for (int b = 0; b < 8; ++b) std::printf(" %.4f", std::sqrt(rms[b] / double(total / 8)));
    std::printf(" | flips %.1f %%\n", 100.0 * flips / double(total - 1));

    return 0;
}
