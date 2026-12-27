// Standalone pure-C++ ASan+UBSan DSP test suite for Saite.
//
// Saite keeps its engine in a JUCE-free header (plugins/Saite/source/
// SaiteDSP.h), so per AGENTS.md §5 this suite compiles and runs directly
// with g++ (no JUCE checkout, no CMake, no X11):
//
//   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra
//       -fsanitize=address,undefined -fno-sanitize-recover=all
//       -fsanitize=float-divide-by-zero -Iplugins/Saite/source
//       tools/headless-test/plugins/Saite/tests.cpp
//       -o tools/headless-test/build/saite_dsp_test
//   tools/headless-test/build/saite_dsp_test 1
//
// Thresholds below are the pre-registered bounds from
// plugins/Saite/DESIGN.md; a failure means the DSP is wrong, never that a
// threshold should move (docs/DSP_RULES.md §6).

#include "SaiteDSP.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#if defined(__i386__) || defined(__x86_64__)
#include <immintrin.h>
#endif

namespace
{
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void check(bool ok, const std::string& msg)
{
    if (!ok)
        fail(msg);
}

sait::Engine makeEngine(double sr, const sait::Params& p)
{
    sait::Engine e;
    e.prepare(sr);
    e.setTargets(p);
    e.snapToTargets();
    return e;
}

struct Stats
{
    double peak = 0.0;
    double rms = 0.0;
    double dc = 0.0;
    bool finite = true;
    bool bounded = true;
};

// Render L/R buffers through the engine, calling setTargets(p) once per
// chunk (the same snapshot discipline the processor uses per block).
Stats render(sait::Engine& e, const sait::Params& p, const std::vector<double>& inL,
             const std::vector<double>& inR, size_t chunk = 512,
             std::vector<double>* outL = nullptr, std::vector<double>* outR = nullptr)
{
    Stats s;
    const size_t n = std::min(inL.size(), inR.size());
    if (outL != nullptr)
        outL->assign(n, 0.0);
    if (outR != nullptr)
        outR->assign(n, 0.0);

    double sumSq = 0.0;
    double sum = 0.0;
    size_t done = 0;
    while (done < n)
    {
        e.setTargets(p);
        const size_t block = std::min(chunk, n - done);
        for (size_t i = 0; i < block; ++i)
        {
            double l = 0.0;
            double r = 0.0;
            e.processSample(inL[done + i], inR[done + i], l, r);
            if (!std::isfinite(l) || !std::isfinite(r))
                s.finite = false;
            if (std::abs(l) > 2.0 || std::abs(r) > 2.0)
                s.bounded = false;
            s.peak = std::max({ s.peak, std::abs(l), std::abs(r) });
            sumSq += 0.5 * (l * l + r * r);
            sum += 0.5 * (l + r);
            if (outL != nullptr)
                (*outL)[done + i] = l;
            if (outR != nullptr)
                (*outR)[done + i] = r;
        }
        done += block;
    }
    s.rms = n > 0 ? std::sqrt(sumSq / static_cast<double>(n)) : 0.0;
    s.dc = n > 0 ? sum / static_cast<double>(n) : 0.0;
    return s;
}

std::vector<double> sineBuffer(size_t n, double freq, double sr, double amp)
{
    std::vector<double> v(n);
    for (size_t i = 0; i < n; ++i)
        v[i] = amp * std::sin(2.0 * sait::kPi * freq * static_cast<double>(i) / sr);
    return v;
}

std::vector<double> impulseBuffer(size_t n, double amp = 1.0)
{
    std::vector<double> v(n, 0.0);
    if (!v.empty())
        v[0] = amp;
    return v;
}

void checkStats(const Stats& s, const std::string& label, bool requireAudible = false)
{
    if (!s.finite)
        fail(label + ": non-finite output");
    if (!s.bounded)
        fail(label + ": output exceeded [-2.0, 2.0]");
    if (requireAudible && s.rms < 1.0e-4)
        fail(label + ": unexpectedly silent");
}

// ---------------------------------------------------------------- tests

void testParameterRecord()
{
    std::printf("[test] parameter record: defaults and hostile clamping\n");
    const sait::Params d;
    check(d.rootMidi == 48 && d.scale == 0 && d.numStrings == 8, "record: discrete defaults (C3/Major/8)");
    check(d.decay == 0.85 && d.bright == 0.5 && d.exciteGain == 0.10 && d.strumSeconds == 0.075
              && d.spread == 0.7 && d.mix == 0.35 && d.outputGain == 1.0,
          "record: continuous defaults");
    check(sait::kMaxDecay == 0.98 && sait::kSoftClipCeiling == 0.40 && sait::kMaxExciteGain == 0.25
              && sait::kMaxStrumSeconds == 0.25,
          "record: safety constants match DESIGN.md");
    check(std::abs(sait::dbToGain(0.0) - 1.0) < 1e-15 && std::abs(sait::dbToGain(6.020599913279624) - 2.0) < 1e-9,
          "record: dbToGain definition");
    check(std::abs(sait::midiToFreq(69) - 440.0) < 1e-12 && std::abs(sait::midiToFreq(36) - 65.40639132514966) < 1e-9,
          "record: midiToFreq definition");

    sait::Params hostile;
    hostile.rootMidi = 999;
    hostile.scale = -3;
    hostile.numStrings = 0;
    hostile.decay = 5.0;
    hostile.bright = -1.0;
    hostile.exciteGain = std::bit_cast<double>(std::uint64_t { 0x7ff8000000000000 }); // NaN
    hostile.strumSeconds = 1e30;
    hostile.spread = -2.0;
    hostile.mix = 7.0;
    hostile.outputGain = std::bit_cast<double>(std::uint64_t { 0x7ff0000000000000 }); // Inf
    const auto c = sait::clampParams(hostile);
    check(c.rootMidi == sait::kMaxRootMidi && c.scale == 0 && c.numStrings == 1, "clamp: discrete fields");
    // Sanitise semantics (DESIGN.md): insane magnitudes degrade to 0, sane
    // out-of-range values clamp to the edge.
    check(c.decay == sait::kMaxDecay && c.bright == 0.0 && c.exciteGain == 0.0 && c.strumSeconds == 0.0
              && c.spread == 0.0 && c.mix == 1.0 && c.outputGain == 0.0,
          "clamp: continuous fields (NaN/Inf/huge degrade to safe values)");
}

void testScaleMath()
{
    std::printf("[test] scale maths: string lengths follow root+scale, wrapped octaves\n");
    const double sr = 44100.0;
    sait::Params p;
    p.mix = 1.0;
    auto e = makeEngine(sr, p);

    const int majorSemis[] = { 0, 2, 4, 5, 7, 9, 11, 12 };
    for (int i = 0; i < 8; ++i)
    {
        const double expected = sr / sait::midiToFreq(48 + majorSemis[i]);
        check(std::abs(e.delaySamples(i) - expected) < 0.75,
              "scale: Major string " + std::to_string(i) + " length");
    }
    check(e.activeStrings() == 8, "scale: active count");

    p.scale = 3; // Pentatonic Min {0,3,5,7,10}
    p.numStrings = 8;
    e.setTargets(p);
    const int pentaSemis[] = { 0, 3, 5, 7, 10, 12, 15, 17 };
    for (int i = 0; i < 8; ++i)
    {
        const double expected = sr / sait::midiToFreq(48 + pentaSemis[i]);
        check(std::abs(e.delaySamples(i) - expected) < 0.75,
              "scale: Pentatonic Min string " + std::to_string(i) + " length");
    }

    p.scale = 5; // Whole Tone {0,2,4,6,8,10}
    p.rootMidi = 36;
    e.setTargets(p);
    check(std::abs(e.delaySamples(0) - sr / sait::midiToFreq(36)) < 0.75, "scale: Whole Tone root C2 length");
    check(std::abs(e.delaySamples(7) - sr / sait::midiToFreq(36 + 14)) < 0.75, "scale: Whole Tone wrapped string");
}

void testSilence()
{
    std::printf("[test] silence in -> exact silence out (defaults and extremes)\n");
    const size_t n = 44100;
    const std::vector<double> zeros(n, 0.0);
    const sait::Params def;

    auto e1 = makeEngine(44100.0, def);
    std::vector<double> o1;
    const auto s1 = render(e1, def, zeros, zeros, 512, &o1, nullptr);
    checkStats(s1, "silence defaults");
    check(std::all_of(o1.begin(), o1.end(), [](double v) { return v == 0.0; }), "silence defaults: bit-exact zero");

    sait::Params hot;
    hot.decay = sait::kMaxDecay;
    hot.exciteGain = sait::kMaxExciteGain;
    hot.bright = 1.0;
    hot.mix = 1.0;
    hot.strumSeconds = sait::kMaxStrumSeconds;
    auto e2 = makeEngine(192000.0, hot);
    const auto s2 = render(e2, hot, zeros, zeros);
    checkStats(s2, "silence extremes");
    check(s2.peak == 0.0, "silence extremes: bit-exact zero");
}

void testMixZeroExactDry()
{
    std::printf("[test] Mix 0%% == dry exactly (pre-clamp), incl. Output gain\n");
    const size_t n = 22050;
    auto in = sineBuffer(n, 440.0, 44100.0, 0.75);
    for (size_t i = 0; i < n; ++i)
        in[i] += 0.2 * std::sin(2.0 * sait::kPi * 1234.0 * static_cast<double>(i) / 44100.0);

    sait::Params p;
    p.mix = 0.0;
    auto e = makeEngine(44100.0, p);
    std::vector<double> out;
    const auto s = render(e, p, in, in, 333, &out, nullptr);
    checkStats(s, "mix0");
    double maxDiff = 0.0;
    for (size_t i = 0; i < n; ++i)
        maxDiff = std::max(maxDiff, std::abs(out[i] - in[i]));
    check(maxDiff == 0.0, "mix0: output bit-exact dry at unity Output");

    p.outputGain = 0.5;
    auto e2 = makeEngine(44100.0, p);
    const auto s2 = render(e2, p, in, in, 512, &out, nullptr);
    checkStats(s2, "mix0 gain");
    maxDiff = 0.0;
    for (size_t i = 0; i < n; ++i)
        maxDiff = std::max(maxDiff, std::abs(out[i] - in[i] * 0.5));
    check(maxDiff == 0.0, "mix0: output bit-exact dry x Output gain");
}

void testImpulseAndDecayGate()
{
    std::printf("[test] impulse rings, then decays to silence (defaults; worst-case tail at Decay 98%%/C2)\n");
    const double sr = 44100.0;
    const size_t tailSec = 3;
    const size_t n = static_cast<size_t>(sr) * tailSec;
    // Excite with a 50 ms sine burst at string 0's fundamental: a lone
    // 1-sample impulse carries almost no energy at 130 Hz, so a burst is
    // the representative excitation for "does it ring".
    std::vector<double> imp(n, 0.0);
    const size_t burstN = static_cast<size_t>(sr * 0.05);
    for (size_t i = 0; i < burstN; ++i)
        imp[i] = std::sin(2.0 * sait::kPi * sait::midiToFreq(48) * static_cast<double>(i) / sr);

    sait::Params p;
    p.mix = 1.0;
    auto e = makeEngine(sr, p);
    std::vector<double> out;
    const auto s = render(e, p, imp, imp, 512, &out, nullptr);
    checkStats(s, "impulse defaults");
    check(s.peak > 0.02, "impulse defaults: strings audibly ring (peak=" + std::to_string(s.peak) + ")");

    const size_t lastWindow = 4410;
    double lastPeak = 0.0;
    for (size_t i = n - lastWindow; i < n; ++i)
        lastPeak = std::max(lastPeak, std::abs(out[i]));
    check(lastPeak < 1e-4, "impulse defaults: decayed to <1e-4 after 3 s (last=" + std::to_string(lastPeak) + ")");

    // Worst-case tail: Decay 0.98, lowest root, Bright 100 %.
    sait::Params worst;
    worst.mix = 1.0;
    worst.decay = sait::kMaxDecay;
    worst.rootMidi = 36;
    worst.bright = 1.0;
    const size_t nWorst = static_cast<size_t>(sr) * 8;
    auto impWorst = impulseBuffer(nWorst);
    auto ew = makeEngine(sr, worst);
    std::vector<double> outW;
    const auto sw = render(ew, worst, impWorst, impWorst, 512, &outW, nullptr);
    checkStats(sw, "impulse worst tail");
    lastPeak = 0.0;
    double ringPeak = 0.0;
    for (size_t i = 0; i < nWorst; ++i)
    {
        if (i < sr / 2)
            ringPeak = std::max(ringPeak, std::abs(outW[i]));
        if (i >= nWorst - lastWindow)
            lastPeak = std::max(lastPeak, std::abs(outW[i]));
    }
    check(lastPeak < 2e-3 && lastPeak < ringPeak * 0.0032,
          "worst tail: < -50 dB within 8 s (last=" + std::to_string(lastPeak) + ", ring=" + std::to_string(ringPeak) + ")");

    // DC of the tail must vanish (in-loop blocker); mean over the final second.
    double dc = 0.0;
    for (size_t i = nWorst - static_cast<size_t>(sr); i < nWorst; ++i)
        dc += outW[i];
    dc /= sr;
    check(std::abs(dc) < 1e-3, "worst tail: DC ~ 0 (dc=" + std::to_string(dc) + ")");
}

void testDecayZeroDies()
{
    std::printf("[test] Decay 0%% kills recirculation (no autonomous ring)\n");
    const double sr = 44100.0;
    const size_t n = static_cast<size_t>(sr);
    auto imp = impulseBuffer(n);
    sait::Params p;
    p.mix = 1.0;
    p.decay = 0.0;
    p.bright = 0.9;
    p.exciteGain = sait::kMaxExciteGain;
    auto e = makeEngine(sr, p);
    std::vector<double> out;
    render(e, p, imp, imp, 512, &out, nullptr);
    double latePeak = 0.0;
    for (size_t i = n / 2; i < n; ++i)
        latePeak = std::max(latePeak, std::abs(out[i]));
    check(latePeak < 1e-4, "decay0: silent by 0.5 s (late=" + std::to_string(latePeak) + ")");
}

void testSustainedResonantWorstCase()
{
    std::printf("[test] sustained sine at a string fundamental, max settings: bounded RMS, decays after stop\n");
    const double sr = 44100.0;
    const size_t exciteN = static_cast<size_t>(sr) * 3;
    const size_t totalN = exciteN + static_cast<size_t>(sr) * 3;
    std::vector<double> in(totalN, 0.0);
    const double f0 = sait::midiToFreq(48);
    for (size_t i = 0; i < exciteN; ++i)
        in[i] = std::sin(2.0 * sait::kPi * f0 * static_cast<double>(i) / sr);

    sait::Params p;
    p.mix = 1.0;
    p.decay = sait::kMaxDecay;
    p.bright = 1.0;
    p.exciteGain = sait::kMaxExciteGain;
    p.strumSeconds = 0.0;
    auto e = makeEngine(sr, p);
    std::vector<double> out;
    const auto s = render(e, p, in, in, 512, &out, nullptr);
    checkStats(s, "sustained resonant");

    double steadySq = 0.0;
    double steadyDc = 0.0;
    const size_t steadyBegin = exciteN - static_cast<size_t>(sr);
    for (size_t i = steadyBegin; i < exciteN; ++i)
    {
        steadySq += out[i] * out[i];
        steadyDc += out[i];
    }
    const double steadyRms = std::sqrt(steadySq / static_cast<double>(sr));
    steadyDc /= static_cast<double>(sr);
    // Pre-registered construction bound (DESIGN.md): state <= 0.65 by
    // construction, so steady wet RMS at unity Output stays <= 0.70.
    check(steadyRms <= 0.70, "sustained: steady RMS <= 0.70 (rms=" + std::to_string(steadyRms) + ")");
    check(std::abs(steadyDc) < 1e-2, "sustained: DC ~ 0 (dc=" + std::to_string(steadyDc) + ")");

    double latePeak = 0.0;
    for (size_t i = totalN - 4410; i < totalN; ++i)
        latePeak = std::max(latePeak, std::abs(out[i]));
    check(latePeak < 0.01 * std::max(steadyRms, 1e-9) || latePeak < 1e-4,
          "sustained: decayed >40 dB after input stops (late=" + std::to_string(latePeak) + ")");
}

void testBandEnergies()
{
    std::printf("[test] spectrum: no subsonic/ultrasonic emphasis (Hann Goertzel band sums, steady state)\n");
    const double sr = 44100.0;
    const size_t n = static_cast<size_t>(sr) * 2;
    auto in = sineBuffer(n, sait::midiToFreq(48), sr, 1.0);
    sait::Params p;
    p.mix = 1.0;
    auto e = makeEngine(sr, p);
    std::vector<double> out;
    render(e, p, in, in, 512, &out, nullptr);

    // Steady-state window (envelope constant, so no decay-skirt leakage);
    // Hann window suppresses sidelobe leakage into the measurement bins.
    const size_t begin = static_cast<size_t>(sr * 1.5);
    const size_t count = static_cast<size_t>(sr * 0.5);
    std::vector<double> seg(count);
    for (size_t i = 0; i < count; ++i)
    {
        const double hann = 0.5 - 0.5 * std::cos(2.0 * sait::kPi * static_cast<double>(i) / static_cast<double>(count - 1));
        seg[i] = out[begin + i] * hann;
    }

    const auto goertzelPower = [&](double freq)
    {
        const double w = 2.0 * sait::kPi * freq / sr;
        const double coeff = 2.0 * std::cos(w);
        double s0 = 0.0;
        double s1 = 0.0;
        for (const double v : seg)
        {
            const double s = v + coeff * s0 - s1;
            s1 = s0;
            s0 = s;
        }
        return (s0 * s0 + s1 * s1 - coeff * s0 * s1) / static_cast<double>(count * count);
    };

    const double atString = goertzelPower(sait::midiToFreq(48));
    double sub = 0.0;
    for (double f = 2.0; f <= 20.0; f += 2.0)
        sub += goertzelPower(f);
    double ultra = 0.0;
    for (double f = 18000.0; f <= 22000.0; f += 250.0)
        ultra += goertzelPower(f);

    check(atString > 0.0, "bands: string fundamental present in steady state");
    check(sub < atString * 1e-4, "bands: <20 Hz band energy < -40 dB rel. fundamental");
    check(ultra < atString * 1e-4, "bands: >18 kHz band energy < -40 dB rel. fundamental");
}

void testBlockInvariance()
{
    std::printf("[test] B1 partition invariance: chunk 1 / 512 / 4096 bit-identical (constant + ramping params)\n");
    const double sr = 44100.0;
    const size_t n = 100000;
    std::vector<double> inL(n), inR(n);
    std::mt19937 rng(12345);
    std::uniform_real_distribution<double> uni(-0.8, 0.8);
    for (size_t i = 0; i < n; ++i)
    {
        inL[i] = uni(rng) * 0.5 + 0.3 * std::sin(2.0 * sait::kPi * 220.0 * static_cast<double>(i) / sr);
        inR[i] = uni(rng) * 0.5;
    }
    if (n > 10)
        inL[5] = 1.0;

    sait::Params p;
    p.mix = 0.6;
    p.decay = 0.9;

    std::vector<double> outA, outB, outC;
    {
        auto e = makeEngine(sr, p);
        render(e, p, inL, inR, 512, &outA, nullptr);
    }
    {
        auto e = makeEngine(sr, p);
        render(e, p, inL, inR, 1, &outB, nullptr);
    }
    {
        // Ramp-active: no snap, targets differ from engine defaults, so the
        // 20 ms ramps are genuinely running during the render.
        auto e = makeEngine(sr, p);
        e.reset();
        e.setTargets(p);
        render(e, p, inL, inR, 4096, &outC, nullptr);
        auto e2 = makeEngine(sr, p);
        e2.reset();
        e2.setTargets(p);
        std::vector<double> outD;
        render(e2, p, inL, inR, 512, &outD, nullptr);
        double maxDiff = 0.0;
        for (size_t i = 0; i < n; ++i)
            maxDiff = std::max(maxDiff, std::abs(outC[i] - outD[i]));
        check(maxDiff == 0.0, "B1: ramping render identical at chunk 4096 vs 512");
    }
    double maxDiff = 0.0;
    for (size_t i = 0; i < n; ++i)
        maxDiff = std::max(maxDiff, std::abs(outA[i] - outB[i]));
    check(maxDiff == 0.0, "B1: constant-param render identical at chunk 1 vs 512");
}

void testResetEqualsFresh()
{
    std::printf("[test] reset-equals-fresh: used+reset engine renders bit-identical to a fresh one\n");
    sait::Params p;
    p.mix = 0.8;
    p.decay = 0.92;
    p.rootMidi = 52;

    auto used = makeEngine(48000.0, p);
    const size_t junkN = 24000;
    std::vector<double> junk(junkN), junkR(junkN);
    std::mt19937 rng(777);
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    for (size_t i = 0; i < junkN; ++i)
    {
        junk[i] = uni(rng);
        junkR[i] = uni(rng);
    }
    junk[0] = 1.0;
    render(used, p, junk, junkR);
    used.reset();

    const size_t n = 8192;
    auto probe = sineBuffer(n, 330.0, 48000.0, 0.5);
    std::vector<double> outUsed;
    render(used, p, probe, probe, 512, &outUsed, nullptr);

    auto fresh = makeEngine(48000.0, p);
    std::vector<double> outFresh;
    render(fresh, p, probe, probe, 512, &outFresh, nullptr);

    double maxDiff = 0.0;
    for (size_t i = 0; i < n; ++i)
        maxDiff = std::max(maxDiff, std::abs(outUsed[i] - outFresh[i]));
    check(maxDiff == 0.0, "reset: bit-identical to fresh engine");
}

// Goertzel power-scan peak near the expected fundamental. (Autocorrelation
// was tried first and is biased toward short lags by the decaying envelope
// at high sample rates; the scan has no such bias.)
double estimateFundamental(const std::vector<double>& out, double sr, double expectedHz)
{
    double bestPower = -1.0;
    double bestFreq = expectedHz;
    for (double f = expectedHz * 0.94; f <= expectedHz * 1.06; f += 0.25)
    {
        const double w = 2.0 * sait::kPi * f / sr;
        const double coeff = 2.0 * std::cos(w);
        double s0 = 0.0;
        double s1 = 0.0;
        for (const double v : out)
        {
            const double s = v + coeff * s0 - s1;
            s1 = s0;
            s0 = s;
        }
        const double power = s0 * s0 + s1 * s1 - coeff * s0 * s1;
        if (power > bestPower)
        {
            bestPower = power;
            bestFreq = f;
        }
    }
    return bestFreq;
}

void testRateTracking()
{
    std::printf("[test] B2 rate behaviour: single string tracks C4 within 3 %% at 44.1 kHz and 192 kHz\n");
    for (const double sr : { 44100.0, 192000.0 })
    {
        sait::Params p;
        p.mix = 1.0;
        p.numStrings = 1;
        p.rootMidi = 60; // C4 = 261.6255653005986 Hz
        p.decay = 0.97;
        p.bright = 0.85;
        p.exciteGain = sait::kMaxExciteGain;
        p.strumSeconds = 0.0;
        const size_t n = static_cast<size_t>(sr * 0.8);
        auto imp = impulseBuffer(n);
        auto e = makeEngine(sr, p);
        std::vector<double> out;
        const auto s = render(e, p, imp, imp, 512, &out, nullptr);
        checkStats(s, "rate tracking");

        const size_t begin = static_cast<size_t>(sr * 0.15);
        const size_t count = static_cast<size_t>(sr * 0.25);
        std::vector<double> tail(out.begin() + static_cast<std::ptrdiff_t>(begin),
                                 out.begin() + static_cast<std::ptrdiff_t>(begin + count));
        const double est = estimateFundamental(tail, sr, sait::midiToFreq(60));
        const double relErr = std::abs(est - sait::midiToFreq(60)) / sait::midiToFreq(60);
        check(relErr < 0.03, "rate " + std::to_string(static_cast<int>(sr)) + ": fundamental within 3% (est "
                                 + std::to_string(est) + " Hz)");
    }
}

void testStrumStagger()
{
    std::printf("[test] strum stagger delays excitation of the upper strings\n");
    const double sr = 44100.0;
    const size_t n = static_cast<size_t>(sr * 0.5);
    auto imp = impulseBuffer(n);

    sait::Params base;
    base.mix = 1.0;
    base.decay = 0.9;
    base.exciteGain = sait::kMaxExciteGain;
    base.strumSeconds = 0.0;

    auto e0 = makeEngine(sr, base);
    std::vector<double> out0;
    render(e0, base, imp, imp, 512, &out0, nullptr);

    base.strumSeconds = sait::kMaxStrumSeconds;
    auto e1 = makeEngine(sr, base);
    std::vector<double> out1;
    render(e1, base, imp, imp, 512, &out1, nullptr);

    const size_t early = static_cast<size_t>(sr * 0.02);
    double rms0 = 0.0;
    double rms1 = 0.0;
    for (size_t i = 0; i < early; ++i)
    {
        rms0 += out0[i] * out0[i];
        rms1 += out1[i] * out1[i];
    }
    rms0 = std::sqrt(rms0 / static_cast<double>(early));
    rms1 = std::sqrt(rms1 / static_cast<double>(early));
    check(rms0 > 0.0 && rms1 < 0.7 * rms0,
          "strum: first 20 ms much quieter with full strum (rms0=" + std::to_string(rms0)
              + ", rms1=" + std::to_string(rms1) + ")");
}

void testRetuneClick()
{
    std::printf("[test] retune while ringing: no click beyond the inherent signal slope\n");
    const double sr = 44100.0;
    const size_t n = static_cast<size_t>(sr * 0.6);
    auto imp = impulseBuffer(n);
    sait::Params p;
    p.mix = 1.0;
    p.decay = 0.9;

    const auto maxDeltaAfter = [](const std::vector<double>& out, size_t begin)
    {
        double m = 0.0;
        for (size_t i = begin + 1; i < out.size(); ++i)
            m = std::max(m, std::abs(out[i] - out[i - 1]));
        return m;
    };

    auto baseEngine = makeEngine(sr, p);
    std::vector<double> baseOut;
    render(baseEngine, p, imp, imp, 512, &baseOut, nullptr);
    const double baseline = maxDeltaAfter(baseOut, static_cast<size_t>(sr * 0.1));

    auto e = makeEngine(sr, p);
    std::vector<double> out;
    out.reserve(n);
    sait::Params retuned = p;
    retuned.rootMidi = 55; // G2
    size_t done = 0;
    const size_t switchAt = static_cast<size_t>(sr * 0.3);
    while (done < n)
    {
        const auto& current = done >= switchAt ? retuned : p;
        e.setTargets(current);
        const size_t block = std::min<size_t>(512, n - done);
        for (size_t i = 0; i < block; ++i)
        {
            double l = 0.0;
            double r = 0.0;
            e.processSample(imp[done + i], imp[done + i], l, r);
            out.push_back(l);
        }
        done += block;
    }
    const double retuneDelta = maxDeltaAfter(out, static_cast<size_t>(sr * 0.1));
    check(retuneDelta < 0.05,
          "retune: max |delta| < 0.05 (delta=" + std::to_string(retuneDelta) + ", baseline=" + std::to_string(baseline) + ")");
    check(retuneDelta < 3.0 * baseline + 0.002, "retune: delta within 3x inherent slope + 2e-3");
}

void testMonoSumExcitation()
{
    std::printf("[test] left-only input still excites both wet channels (mono-sum excitation)\n");
    const double sr = 44100.0;
    const size_t n = static_cast<size_t>(sr * 0.5);
    auto inL = sineBuffer(n, 196.0, sr, 0.8);
    const std::vector<double> inR(n, 0.0);
    sait::Params p;
    p.mix = 1.0;
    auto e = makeEngine(sr, p);
    std::vector<double> outR;
    const auto s = render(e, p, inL, inR, 512, nullptr, &outR);
    checkStats(s, "mono sum", true);
    double rmsR = 0.0;
    for (const double v : outR)
        rmsR += v * v;
    rmsR = std::sqrt(rmsR / static_cast<double>(n));
    check(rmsR > 1e-3, "mono sum: right wet channel rings from left input (rms=" + std::to_string(rmsR) + ")");
}

void testUnpreparedAndDegenerateRates()
{
    std::printf("[test] unprepared / degenerate sample rates never crash and stay safe\n");
    sait::Engine raw;
    double l = 0.0;
    double r = 0.0;
    raw.processSample(0.5, -0.5, l, r);
    check(std::isfinite(l) && std::isfinite(r) && std::abs(l) <= 2.0 && std::abs(r) <= 2.0, "unprepared: safe dry passthrough");

    for (const double badSr : { 0.0, -44100.0, std::bit_cast<double>(std::uint64_t { 0x7ff8000000000000 }) })
    {
        sait::Params p;
        auto e = makeEngine(badSr, p);
        const auto s = render(e, p, impulseBuffer(4096), impulseBuffer(4096));
        checkStats(s, "degenerate rate");
    }
}

void testHostileFuzz(int rounds)
{
    std::printf("[test] hostile fuzz: random params/inputs incl. NaN/Inf/huge, all rates (%d rounds)\n", rounds);
    std::mt19937 rng(0x5EEDu);
    std::uniform_real_distribution<double> uni(-1.0, 1.0);
    std::uniform_int_distribution<int> srPick(0, 3);
    std::uniform_int_distribution<int> chunkPick(0, 4);
    const double rates[] = { 44100.0, 48000.0, 96000.0, 192000.0 };
    const size_t chunks[] = { 1, 7, 64, 511, 4096 };
    const double nanValue = std::bit_cast<double>(std::uint64_t { 0x7ff8000000000000 });
    const double infValue = std::bit_cast<double>(std::uint64_t { 0x7ff0000000000000 });

    for (int round = 0; round < rounds; ++round)
    {
        const double sr = rates[static_cast<size_t>(srPick(rng))];
        auto e = makeEngine(sr, sait::Params {});
        const size_t total = chunks[static_cast<size_t>(chunkPick(rng))] * 37;
        size_t done = 0;
        while (done < total)
        {
            sait::Params p;
            p.rootMidi = static_cast<int>(rng() % 60) - 10; // sometimes out of range
            p.scale = static_cast<int>(rng() % 12) - 2;
            p.numStrings = static_cast<int>(rng() % 12);
            p.decay = uni(rng) * 1.6 - 0.3; // sometimes > cap / negative
            p.bright = uni(rng) * 2.0;
            p.exciteGain = uni(rng) * 0.6;
            p.strumSeconds = uni(rng) * 0.6;
            p.spread = uni(rng) * 2.0;
            p.mix = uni(rng) * 2.0 - 0.5;
            p.outputGain = uni(rng) * 40.0;
            if ((rng() % 16) == 0)
                p.mix = nanValue;
            if ((rng() % 16) == 0)
                p.decay = infValue;

            e.setTargets(p);
            const size_t block = std::min<size_t>(chunks[static_cast<size_t>(chunkPick(rng))], total - done);
            for (size_t i = 0; i < block; ++i)
            {
                double inL = uni(rng);
                double inR = uni(rng);
                const unsigned hostile = rng() % 32;
                if (hostile == 0)
                    inL = 100.0;
                else if (hostile == 1)
                    inR = -1e30;
                else if (hostile == 2)
                    inL = nanValue;
                else if (hostile == 3)
                    inR = infValue;
                double l = 0.0;
                double r = 0.0;
                e.processSample(inL, inR, l, r);
                if (!std::isfinite(l) || !std::isfinite(r) || std::abs(l) > 2.0 || std::abs(r) > 2.0)
                {
                    fail("fuzz round " + std::to_string(round) + ": unsafe output (l=" + std::to_string(l)
                         + ", r=" + std::to_string(r) + ")");
                    return;
                }
            }
            done += block;
        }
    }
}

} // namespace

int main(int argc, char* argv[])
{
#if defined(__i386__) || defined(__x86_64__)
    _mm_setcsr(_mm_getcsr() | 0x8000); // pin FTZ so baselines cannot flip between runners
#endif

    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) * 20 : 20;

    testParameterRecord();
    testScaleMath();
    testSilence();
    testMixZeroExactDry();
    testImpulseAndDecayGate();
    testDecayZeroDies();
    testSustainedResonantWorstCase();
    testBandEnergies();
    testBlockInvariance();
    testResetEqualsFresh();
    testRateTracking();
    testStrumStagger();
    testRetuneClick();
    testMonoSumExcitation();
    testUnpreparedAndDegenerateRates();
    testHostileFuzz(rounds);

    std::printf("%s (%d failure(s))\n", failures == 0 ? "[PASS] Saite DSP suite" : "[FAIL] Saite DSP suite", failures);
    return failures == 0 ? 0 : 1;
}
