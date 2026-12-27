// Why does the loop not decay? Two numbers: the net per-round-trip gain
// (derived from the measured growth rate) and the memory the engine actually
// allocates.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

static long rssKb() {
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line))
        if (line.rfind("VmRSS:", 0) == 0) return std::atol(line.c_str() + 6);
    return -1;
}

int main() {
    const double sr = 48000.0;
    const long rss0 = rssKb();
    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = 0.90f; p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;
    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    e.snapParameters(p);
    const long rss1 = rssKb();

    // Delay-line memory the engine holds: per key, per string, both planes.
    long long samples = 0; int buffers = 0;
    for (int k = 0; k < aether::kNumKeys; ++k) {
        const auto& c = e.core->chorus_[k];
        const auto& kc = e.core->activeCoeffSetMutable()->keys[std::size_t(k)];
        for (int s = 0; s < kc.numStrings; ++s) {
            if (c.cap[s] > 0) { samples += c.cap[s]; ++buffers; }
            if (kc.hOn && c.cap[s] > 0) { samples += c.cap[s]; ++buffers; }
        }
    }
    std::printf("prepare(): RSS %ld kB -> %ld kB (delta %.1f MB)\n", rss0, rss1, double(rss1 - rss0) / 1024.0);
    std::printf("string delay lines: %d buffers, %.2f MB of float samples\n",
                buffers, double(samples) * 4.0 / (1024.0 * 1024.0));

    // Net loop gain from the measured growth: RMS 0.885 -> 2.638 is +9.5 dB in 2.5 s.
    const double loopSamples = 104.0;              // key 39 at stiffness 0.90
    const double tripsPerSec = sr / loopSamples;
    const double growthDbPerSec = 20.0 * std::log10(2.638 / 0.885) / 2.5;
    const double dbPerTrip = growthDbPerSec / tripsPerSec;
    std::printf("growth %.2f dB/s -> %.5f dB per round trip -> net loop gain %.6f (must be < 1.000000)\n",
                growthDbPerSec, dbPerTrip, std::pow(10.0, dbPerTrip / 20.0));
    return 0;
}
