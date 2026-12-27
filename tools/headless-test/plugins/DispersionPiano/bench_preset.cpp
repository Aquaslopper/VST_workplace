// Reproduces the "Iron Cathedral" factory preset and hunts the sound burst.
#include "DispersionPianoDSP.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <cstdlib>

static dispersion::Params ironCathedral() {
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = 0.90f; p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f; p.keytrackDamp = 0.10f;
    p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    return p;
}

int main(int argc, char** argv) {
    const double sr = 48000.0;
    const int which = (argc > 1) ? std::atoi(argv[1]) : 0;   // 0 full preset, 1.. = single variant
    const int onlyNote = (argc > 2) ? std::atoi(argv[2]) : 0; // 0 = triad, else single MIDI note
    dispersion::Params p = ironCathedral();
    const char* label = "Iron Cathedral (full)";
    switch (which) {
        case 1: p.stiffness = 0.14f; label = "stiffness -> 0.14"; break;
        case 2: p.asymmetry = 0.0f;  label = "asymmetry -> 0"; break;
        case 3: p.drive = 0.0f; p.velDrive = 0.0f; label = "drive+velDrive -> 0"; break;
        case 4: p.stages = 4;        label = "stages -> 4"; break;
        case 5: p.wear = 0.0f; p.pitchDrift = 0.0f; p.dampDrift = 0.0f; label = "wear/drift -> 0"; break;
        case 6: p.decaySec = 4.5f;   label = "decay -> 4.5 s"; break;
        case 7: p.mass = 0.50f; p.hardness = 0.50f; label = "hardness+mass -> 50 %"; break;
        default: break;
    }

    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);

    const int total = int(4.0 * sr);
    std::vector<float> out(static_cast<size_t>(total), 0.0f);
    // A plain C-major triad, played an octave down by the preset's transpose.
    if (onlyNote > 0) e.noteOn(onlyNote, 0.95, p);
    else for (int n : {60, 64, 67}) e.noteOn(n, 0.95, p);
    double prev = 0.0, maxJump = 0.0; int maxJumpAt = 0;
    double peak = 0.0; int peakAt = 0; int over1 = 0; int nan = 0;
    for (int i = 0; i < total; ++i) {
        double l = 0.0, r = 0.0;
        e.processSample(p, l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) ++nan;
        out[size_t(i)] = float(0.5 * (l + r));
        const double a = std::fabs(0.5 * (l + r));
        if (a > peak) { peak = a; peakAt = i; }
        if (a > 1.0) ++over1;
        const double d = std::fabs(0.5 * (l + r) - prev);
        if (d > maxJump) { maxJump = d; maxJumpAt = i; }
        prev = 0.5 * (l + r);
    }
    std::printf("%-26s peak %.3f @ %.3fs   maxJump %.3f @ %.3fs   |x|>1: %d   non-finite: %d\n",
                label, peak, peakAt / sr, maxJump, maxJumpAt / sr, over1, nan);
    // 20 ms envelopes around the loudest event, to see whether it is a click or a swell
    const int win = int(0.02 * sr);
    const int w0 = std::max(0, maxJumpAt - 3 * win);
    std::printf("   envelope before/at/after the biggest jump (20 ms windows, rms):\n   ");
    for (int w = w0; w < std::min(total, w0 + 7 * win); w += win) {
        double s = 0; for (int i = w; i < w + win && i < total; ++i) s += double(out[size_t(i)]) * out[size_t(i)];
        std::printf("%.4f ", std::sqrt(s / win));
    }
    std::printf("\n");
    // The raw samples around the biggest jump: one-sample click or a swell?
    std::printf("   samples around the jump:");
    for (int i = std::max(0, maxJumpAt - 4); i < std::min(total, maxJumpAt + 6); ++i)
        std::printf(" %+.3f", out[size_t(i)]);
    std::printf("\n");
    // Count all isolated impulses: samples that jump by more than 0.2 but sit in
    // a quiet neighbourhood (a reset/click, not musical motion).
    int impulses = 0; double prev2 = 0.0;
    for (int i = 1; i < total; ++i) {
        const double d = std::fabs(out[size_t(i)] - prev2);
        if (d > 0.20) ++impulses;
        prev2 = out[size_t(i)];
    }
    std::printf("   steps > 0.20 : %d in %.1f s\n", impulses, total / sr);
    return 0;
}
