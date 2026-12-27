// The plugin's retuned set makes the core grow. Bisect which field does it.
// kill=b0|disp|taps|hammer|none, applied AFTER the slot adoption.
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

static const char* arg(int argc, char** argv, const char* key, const char* def) {
    const std::size_t n = std::strlen(key);
    for (int i = 1; i < argc; ++i)
        if (std::strncmp(argv[i], key, n) == 0 && argv[i][n] == '=') return argv[i] + n + 1;
    return def;
}

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const char* kill = arg(argc, argv, "kill", "none");
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = 0.90f; p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);

    // adoption first, so later writes are not discarded
    { std::vector<float> a(8, 0.f), b(8, 0.f); e.core->process(a.data(), b.data(), 8, nullptr, 0); }

    double before = e.core->activeCoeffSetMutable()->keys[39].wg[0].lossB0;
    auto* cs = e.core->activeCoeffSetMutable();
    if (std::strcmp(kill, "b0") == 0)
        for (int k = 0; k < aether::kNumKeys; ++k)
            for (int s = 0; s < cs->keys[std::size_t(k)].numStrings; ++s) {
                cs->keys[std::size_t(k)].wg[s].lossB0 *= 0.97f;
                cs->keys[std::size_t(k)].wgH[s].lossB0 *= 0.97f;
            }
    if (std::strcmp(kill, "disp") == 0)
        for (int k = 0; k < aether::kNumKeys; ++k) cs->keys[std::size_t(k)].dispM = 0;
    if (std::strcmp(kill, "taps") == 0)
        for (int k = 0; k < aether::kNumKeys; ++k) { cs->keys[std::size_t(k)].tapNear = 1; cs->keys[std::size_t(k)].tapFar = 2; }
    if (std::strcmp(kill, "hammer") == 0)
        for (int k = 0; k < aether::kNumKeys; ++k) cs->keys[std::size_t(k)].hammer.cCur = 0.0f;
    {   // symp=<value>: scale the sympathetic bus gain
        const char* sv = arg(argc, argv, "symp", nullptr);
        if (sv) e.core->setParam(aether::ParamId::SympResonance, float(std::atof(sv)));
    }
    if (std::strcmp(kill, "room") == 0) e.core->setParam(aether::ParamId::RoomOn, 0.0f);
    if (std::strcmp(kill, "symp") == 0) e.core->setParam(aether::ParamId::SympResonance, 0.0f);
    if (std::strcmp(kill, "duplex") == 0) e.core->setParam(aether::ParamId::Duplex, 0.0f);
    if (std::strcmp(kill, "board") == 0) e.core->setParam(aether::ParamId::BoardLevel, 0.0f);
    if (std::strcmp(kill, "horiz") == 0)
        for (int k = 0; k < aether::kNumKeys; ++k) cs->keys[std::size_t(k)].hOn = false;

    const int total = int(6.0 * sr);
    std::vector<float> L(std::size_t(total), 0.f), R(std::size_t(total), 0.f);
    aether::Event on; on.frame = 0; on.type = aether::EventType::NoteOn; on.data1 = 60; on.data2 = 95;
    e.core->process(L.data(), R.data(), 8, &on, 1);
    for (int b = 8; b < total; b += 8) e.core->process(L.data() + b, R.data() + b, 8, nullptr, 0);

    double peak = 0; double win[12] = {0};
    for (int i = 0; i < total; ++i) {
        const double x = 0.5 * (double(L[std::size_t(i)]) + double(R[std::size_t(i)]));
        peak = std::max(peak, std::fabs(x));
        win[std::min(11, i / (total / 12))] += x * x;
    }
    std::printf("kill=%-6s (key39 b0 before %.5f after %.5f) rms:", kill, before,
                e.core->activeCoeffSetMutable()->keys[39].wg[0].lossB0);
    for (int i = 0; i < 12; ++i) std::printf(" %.2f", std::sqrt(win[i] / (total / 12)));
    std::printf("  peak %.2f\n", peak);
    return 0;
}
