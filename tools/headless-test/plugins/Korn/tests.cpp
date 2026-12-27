// Standalone pure-C++ ASan+UBSan DSP test suite for Korn.
//
// Korn keeps its engine in plugins/Korn/source/KornDSP.h, a JUCE-free header,
// so this suite compiles and runs directly with g++ (no JUCE checkout):
//
//   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra
//       -fsanitize=address,undefined -fno-sanitize-recover=all
//       -fsanitize=float-divide-by-zero
//       -Iplugins/Korn/source
//       tools/headless-test/plugins/Korn/tests.cpp
//       -o tools/headless-test/build/korn_dsp_test
//   tools/headless-test/build/korn_dsp_test 1
//
// The suite covers the Korn DESIGN.md test plan: endpoints/defaults, impulse
// and burst decay, DC, block invariance, rate sanity, hostile input, reset
// equality, freeze behaviour and an allocation trap. It does not cover the
// JUCE parameter ranges/skews (those live in PluginProcessor.cpp) or the GUI.

#include "KornDSP.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace
{

using SampleType = float;

constexpr double kPi = 3.14159265358979323846;

int failures = 0;
int passes = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void pass(const std::string& msg)
{
    ++passes;
    std::printf("  [pass] %s\n", msg.c_str());
}

std::atomic<int> gAllocCount { 0 };
std::atomic<bool> gTrapAllocs { false };

struct Render
{
    std::vector<SampleType> left;
    std::vector<SampleType> right;
};

struct Stats
{
    double peak = 0.0;
    double rms = 0.0;
    double dcMean = 0.0;
    bool finite = true;
    int samples = 0;
};

Korn::Params defaultParams()
{
    Korn::Params p;
    p.sizeMs = 80.0;
    p.density = 12.0;
    p.timeMs = 150.0;
    p.pitchSemi = 0.0;
    p.spray = 0.10;
    p.spread = 0.50;
    p.damp = 0.50;
    p.feedback = 0.20;
    p.mix = 1.0;
    p.frozen = false;
    return p;
}

Render render(Korn::Engine<SampleType>& engine, const Korn::Params& p,
              const std::vector<std::array<SampleType, 2>>& input, int blockSize)
{
    engine.setParams(p);
    engine.reset();

    Render out;
    out.left.assign(input.size(), SampleType(0));
    out.right.assign(input.size(), SampleType(0));

    std::vector<SampleType> inL(input.size());
    std::vector<SampleType> inR(input.size());
    for (size_t i = 0; i < input.size(); ++i)
    {
        inL[i] = input[i][0];
        inR[i] = input[i][1];
    }

    size_t pos = 0;
    while (pos < input.size())
    {
        const int n = static_cast<int>(std::min<size_t>(blockSize, input.size() - pos));
        const SampleType* inPtrs[2] = { inL.data() + pos, inR.data() + pos };
        SampleType* outPtrs[2] = { out.left.data() + pos, out.right.data() + pos };
        engine.process(inPtrs, outPtrs, 2, n);
        pos += static_cast<size_t>(n);
    }
    return out;
}

Stats statsOf(const Render& r, size_t begin = 0, size_t end = 0)
{
    if (end == 0 || end > r.left.size())
        end = r.left.size();
    Stats s;
    double sum = 0.0;
    double sumSq = 0.0;
    for (size_t i = begin; i < end; ++i)
    {
        for (const SampleType v : { r.left[i], r.right[i] })
        {
            if (!std::isfinite(static_cast<double>(v)))
                s.finite = false;
            const double a = std::fabs(static_cast<double>(v));
            if (a > s.peak)
                s.peak = a;
            sum += static_cast<double>(v);
            sumSq += static_cast<double>(v) * static_cast<double>(v);
            ++s.samples;
        }
    }
    s.rms = std::sqrt(sumSq / std::max(1.0, static_cast<double>(s.samples)));
    s.dcMean = sum / std::max(1.0, static_cast<double>(s.samples));
    return s;
}

std::vector<std::array<SampleType, 2>> sineInput(int numSamples, double sampleRate,
                                                 double frequency, double amplitude)
{
    std::vector<std::array<SampleType, 2>> input(numSamples);
    for (int i = 0; i < numSamples; ++i)
    {
        const double t = static_cast<double>(i) / sampleRate;
        const double v = amplitude * std::sin(2.0 * kPi * frequency * t);
        input[i][0] = static_cast<SampleType>(v);
        input[i][1] = static_cast<SampleType>(v * 0.8);
    }
    return input;
}

std::vector<std::array<SampleType, 2>> noiseInput(int numSamples, double sampleRate,
                                                   double amplitude, double seed)
{
    std::mt19937 rng(static_cast<uint32_t>(seed));
    std::uniform_real_distribution<double> dist(-1.0, 1.0);
    std::vector<std::array<SampleType, 2>> input(numSamples);
    for (int i = 0; i < numSamples; ++i)
    {
        input[i][0] = static_cast<SampleType>(dist(rng) * amplitude);
        input[i][1] = static_cast<SampleType>(dist(rng) * amplitude);
    }
    (void)sampleRate;
    return input;
}

bool bounded(const Stats& s, double ceiling = 2.0)
{
    return s.finite && s.peak <= ceiling;
}

// ---------------------------------------------------------------- neutral ----

void testMixZeroIsBitExact()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    auto p = defaultParams();
    p.mix = 0.0;

    auto input = noiseInput(8820, 44100.0, 0.5, 1234.0);
    const auto r = render(engine, p, input, 512);

    bool exact = true;
    for (size_t i = 0; i < input.size(); ++i)
        if (r.left[i] != input[i][0] || r.right[i] != input[i][1])
            exact = false;

    if (exact)
        pass("Mix 0 % is bit-exact dry passthrough (exact neutral point)");
    else
        fail("Mix 0 % was not bit-exact dry passthrough");
}

void testFeedbackZeroWritesNothingBack()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    auto p = defaultParams();
    p.feedback = 0.0;
    p.mix = 1.0;

    auto input = noiseInput(22050, 44100.0, 0.5, 77.0);
    const auto r = render(engine, p, input, 512);
    const auto s = statsOf(r, 8820, 22050);

    // With no feedback the engine is a pure granular delay: bounded, finite.
    if (bounded(s) && s.rms > 0.0)
        pass("Feedback 0 % renders a bounded, non-silent granular delay");
    else
        fail("Feedback 0 % did not render a bounded, non-silent delay");
}

// ------------------------------------------------------------- endpoints ----

void testEndpointsBounded()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    auto input = sineInput(22050, 44100.0, 440.0, 0.5);
    auto noise = noiseInput(22050, 44100.0, 0.3, 9.0);
    for (size_t i = 0; i < input.size(); ++i)
    {
        input[i][0] = static_cast<SampleType>(input[i][0] * 0.6 + noise[i][0] * 0.4);
        input[i][1] = static_cast<SampleType>(input[i][1] * 0.6 + noise[i][1] * 0.4);
    }

    const auto probe = [&](const char* label, Korn::Params p)
    {
        const auto r = render(engine, p, input, 512);
        const auto s = statsOf(r);
        if (bounded(s))
            pass(std::string("bounded at ") + label);
        else
            fail(std::string("NOT bounded at ") + label + " (peak "
                 + std::to_string(s.peak) + ", finite " + std::to_string(s.finite) + ")");
    };

    probe("defaults", defaultParams());

    {
        auto p = defaultParams(); p.sizeMs = 10.0;  probe("size min", p);
        p = defaultParams();      p.sizeMs = 400.0; probe("size max", p);
        p = defaultParams();      p.density = 1.0;  probe("density min", p);
        p = defaultParams();      p.density = 60.0; probe("density max", p);
        p = defaultParams();      p.timeMs = 10.0;  probe("time min", p);
        p = defaultParams();      p.timeMs = 1500.0; probe("time max", p);
        p = defaultParams();      p.pitchSemi = -12.0; probe("pitch min", p);
        p = defaultParams();      p.pitchSemi = 12.0;  probe("pitch max", p);
        p = defaultParams();      p.spray = 0.0;  probe("spray min", p);
        p = defaultParams();      p.spray = 1.0;  probe("spray max", p);
        p = defaultParams();      p.spread = 0.0; probe("spread min", p);
        p = defaultParams();      p.spread = 1.0; probe("spread max", p);
        p = defaultParams();      p.damp = 0.0;    probe("damp min", p);
        p = defaultParams();      p.damp = 1.0;    probe("damp max", p);
        p = defaultParams();      p.feedback = 0.95; probe("feedback max", p);
        p = defaultParams();      p.mix = 0.0;     probe("mix min", p);
        p = defaultParams();      p.mix = 1.0;     probe("mix max", p);
        p = defaultParams();      p.frozen = true; probe("freeze on", p);
    }

    {
        auto p = defaultParams();
        p.sizeMs = 400.0; p.density = 60.0; p.timeMs = 1500.0; p.pitchSemi = 12.0;
        p.spray = 1.0; p.spread = 1.0; p.damp = 1.0; p.feedback = 0.95; p.mix = 1.0;
        probe("all-maxima", p);
    }
}

void testImpulseBounded()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    std::vector<std::array<SampleType, 2>> input(8820, { SampleType(0), SampleType(0) });
    input[4410][0] = 1.0f;
    input[4410][1] = 1.0f;

    const auto p = defaultParams();
    const auto r = render(engine, p, input, 512);
    const auto s = statsOf(r);

    if (bounded(s))
        pass("impulse response stays bounded");
    else
        fail("impulse response escaped the output guard");
}

// ---------------------------------------------------------------- decay ----

void testDecayToSilence()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    const int burstSamples = 13230;  // 0.3 s
    const int tailSamples = 441000;  // 10 s
    const int total = burstSamples + tailSamples;

    std::vector<std::array<SampleType, 2>> input(total, { SampleType(0), SampleType(0) });
    auto burst = noiseInput(burstSamples, 44100.0, 0.5, 4242.0);
    for (int i = 0; i < burstSamples; ++i)
        input[i] = burst[i];

    const auto p = defaultParams();
    const auto r = render(engine, p, input, 512);

    const auto burstStats = statsOf(r, 0, burstSamples);
    const auto lastStats = statsOf(r, total - 44100, total);

    const double ratio = lastStats.rms / std::max(1e-12, burstStats.rms);
    std::printf("  [note] default decay: burst RMS %.6f, last-1s RMS %.3e (%.1f dB)\n",
                burstStats.rms, lastStats.rms, 20.0 * std::log10(std::max(1e-12, ratio)));

    if (bounded(lastStats) && ratio < 1e-3)
        pass("defaults decay below -60 dB after the input stops");
    else
        fail("defaults did not decay below -60 dB within 10 s");
}

void testWorstCaseDecay()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    auto p = defaultParams();
    p.sizeMs = 400.0; p.density = 1.0; p.timeMs = 1500.0;
    p.pitchSemi = 0.0; p.spray = 0.0; p.spread = 0.0;
    p.damp = 0.0; p.feedback = 0.95; p.mix = 1.0;

    const int burstSamples = 13230;
    const int total = 44100 * 25;  // 25 s
    std::vector<std::array<SampleType, 2>> input(total, { SampleType(0), SampleType(0) });
    auto burst = noiseInput(burstSamples, 44100.0, 0.5, 555.0);
    for (int i = 0; i < burstSamples; ++i)
        input[i] = burst[i];

    const auto r = render(engine, p, input, 512);
    const auto burstStats = statsOf(r, 0, burstSamples);
    const auto lastStats = statsOf(r, total - 44100, total);

    const double ratio = lastStats.rms / std::max(1e-12, burstStats.rms);
    std::printf("  [note] worst-case decay: burst RMS %.6f, last-1s RMS %.3e (%.1f dB)\n",
                burstStats.rms, lastStats.rms, 20.0 * std::log10(std::max(1e-12, ratio)));

    if (bounded(lastStats) && ratio < 1e-3)
        pass("worst case (max feedback, no damping, longest delay) decays below -60 dB");
    else
        fail("worst case did not decay below -60 dB within 25 s");
}

// ------------------------------------------------------------------- DC ----

void testDcBlocked()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    auto p = defaultParams();
    p.mix = 1.0;

    std::vector<std::array<SampleType, 2>> input(44100, { SampleType(0.5), SampleType(0.5) });
    const auto r = render(engine, p, input, 512);
    const auto s = statsOf(r, 4410, 44100);

    if (bounded(s) && std::fabs(s.dcMean) < 1e-3)
        pass("DC step leaves no output DC plateau (|mean| < 1e-3)");
    else
        fail("DC step produced an output DC plateau (mean " + std::to_string(s.dcMean) + ")");
}

// ----------------------------------------------------- block invariance ----

void testBlockInvariance()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    auto p = defaultParams();
    p.pitchSemi = 7.0;
    p.spray = 0.5;

    auto input = noiseInput(20000, 44100.0, 0.4, 31337.0);

    const auto reference = render(engine, p, input, 512);
    bool ok = true;
    double worst = 0.0;

    for (const int blockSize : { 1, 7, 4096 })
    {
        const auto r = render(engine, p, input, blockSize);
        double maxDiff = 0.0;
        for (size_t i = 0; i < input.size(); ++i)
        {
            maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(r.left[i] - reference.left[i])));
            maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(r.right[i] - reference.right[i])));
        }
        worst = std::max(worst, maxDiff);
        if (maxDiff > 1e-6)
            ok = false;
        std::printf("  [note] block %d vs 512: max diff %.3e\n", blockSize, maxDiff);
    }

    if (ok)
        pass("block sizes 1 / 7 / 4096 null against 512 to < 1e-6 (B1)");
    else
        fail("block-size invariance failed (worst diff " + std::to_string(worst) + ")");
}

// -------------------------------------------------------------- rate/edge ----

void testRateSanity()
{
    bool ok = true;

    for (const double rate : { 44100.0, 96000.0, 192000.0 })
    {
        Korn::Engine<SampleType> engine;
        engine.prepare(rate);
        const auto p = defaultParams();
        auto input = noiseInput(static_cast<int>(rate * 0.5), rate, 0.4, 2024.0);
        const auto r = render(engine, p, input, 512);
        const auto s = statsOf(r, static_cast<size_t>(rate * 0.2), input.size());
        const bool good = bounded(s) && s.rms > 1e-4;
        std::printf("  [note] %.0f Hz: peak %.4f rms %.5f finite %d\n",
                    rate, s.peak, s.rms, s.finite ? 1 : 0);
        if (!good)
            ok = false;
    }

    if (ok)
        pass("44.1 / 96 / 192 kHz all render bounded, non-silent audio (B2/B4)");
    else
        fail("a sample rate failed to render bounded, non-silent audio");
}

void testMonoFoldDown()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    const auto p = defaultParams();

    auto input = noiseInput(22050, 44100.0, 0.4, 31337.0);

    std::vector<SampleType> inMono(input.size());
    std::vector<SampleType> outMono(input.size());
    for (size_t i = 0; i < input.size(); ++i)
        inMono[i] = input[i][0];

    engine.setParams(p);
    engine.reset();

    size_t pos = 0;
    while (pos < input.size())
    {
        const int n = static_cast<int>(std::min<size_t>(512, input.size() - pos));
        const SampleType* inPtrs[2] = { inMono.data() + pos, inMono.data() + pos };
        SampleType* outPtrs[2] = { outMono.data() + pos, outMono.data() + pos };
        engine.process(inPtrs, outPtrs, 1, n);
        pos += static_cast<size_t>(n);
    }

    double peak = 0.0;
    bool finite = true;
    for (const SampleType v : outMono)
    {
        if (!std::isfinite(static_cast<double>(v)))
            finite = false;
        peak = std::max(peak, std::fabs(static_cast<double>(v)));
    }

    if (finite && peak > 1e-3 && peak <= 2.0)
        pass("mono input folds down to bounded, non-silent mono output");
    else
        fail("mono fold-down produced silence, non-finite, or unbounded output");
}

void testZeroAndOversizedBlocks()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    const auto p = defaultParams();

    auto input = noiseInput(9000, 44100.0, 0.4, 88.0);

    const auto zero = render(engine, p, std::vector<std::array<SampleType, 2>>(), 512);
    const auto normal = render(engine, p, input, 512);
    const auto oversized = render(engine, p, input, 8192);

    const auto s0 = statsOf(zero);
    const auto s1 = statsOf(normal);
    const auto s2 = statsOf(oversized);

    if (bounded(s0) && bounded(s1) && bounded(s2) && s1.peak == s2.peak)
        pass("zero-length and oversized blocks are safe");
    else
        fail("zero-length or oversized block handling failed");
}

// ----------------------------------------------------------- hostile input ----

void testHostileInput()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    const auto p = defaultParams();

    std::vector<std::array<SampleType, 2>> input(22050, { SampleType(0), SampleType(0) });
    for (int i = 0; i < 22050; ++i)
    {
        const double v = 0.4 * std::sin(2.0 * kPi * 330.0 * i / 44100.0);
        input[i][0] = static_cast<SampleType>(v);
        input[i][1] = static_cast<SampleType>(v);
    }

    input[100][0] = std::numeric_limits<SampleType>::quiet_NaN();
    input[100][1] = std::numeric_limits<SampleType>::infinity();
    input[200][0] = -std::numeric_limits<SampleType>::infinity();
    input[200][1] = static_cast<SampleType>(1e30);
    input[300][0] = static_cast<SampleType>(-1e30);
    input[301][0] = static_cast<SampleType>(1.0);
    input[301][1] = static_cast<SampleType>(-1.0);

    const auto r = render(engine, p, input, 512);
    const auto s = statsOf(r);

    if (bounded(s))
        pass("NaN / Inf / 1e30 hostile input stays finite and bounded");
    else
        fail("hostile input produced non-finite or unbounded output");
}

// ------------------------------------------------------------- reset/freeze ----

void testResetEqualsFresh()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    auto p = defaultParams();
    p.pitchSemi = -5.0;

    auto input = noiseInput(12000, 44100.0, 0.4, 606.0);

    const auto first = render(engine, p, input, 512);
    const auto again = render(engine, p, input, 512);

    bool identical = true;
    for (size_t i = 0; i < input.size(); ++i)
        if (first.left[i] != again.left[i] || first.right[i] != again.right[i])
            identical = false;

    if (identical)
        pass("reset() reproduces a never-used engine exactly");
    else
        fail("reset() did not reproduce a fresh engine");
}

void testFreezeHoldsAndStaysBounded()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    auto p = defaultParams();
    p.frozen = false;
    p.mix = 1.0;

    const int inputSamples = 22050;  // 0.5 s of noise to fill the buffer
    const int tailSamples = 44100;   // 1 s of silence while frozen
    auto burst = noiseInput(inputSamples, 44100.0, 0.5, 909.0);
    std::vector<std::array<SampleType, 2>> silence(tailSamples, { SampleType(0), SampleType(0) });

    // Phase 1: fill the buffer with the write head running.
    const auto fill = render(engine, p, burst, 512);

    // Phase 2: engage freeze WITHOUT resetting, then feed silence. The
    // frozen buffer must keep rendering bounded audio on its own.
    p.frozen = true;
    engine.setParams(p);

    Render held;
    held.left.assign(silence.size(), SampleType(0));
    held.right.assign(silence.size(), SampleType(0));
    std::vector<SampleType> zeros(silence.size(), SampleType(0));
    size_t pos = 0;
    while (pos < silence.size())
    {
        const int n = static_cast<int>(std::min<size_t>(512, silence.size() - pos));
        const SampleType* inPtrs[2] = { zeros.data() + pos, zeros.data() + pos };
        SampleType* outPtrs[2] = { held.left.data() + pos, held.right.data() + pos };
        engine.process(inPtrs, outPtrs, 2, n);
        pos += static_cast<size_t>(n);
    }

    const auto fillStats = statsOf(fill, 8820, inputSamples);
    const auto heldStats = statsOf(held);

    std::printf("  [note] freeze: fill RMS %.5f, held RMS %.5f\n",
                fillStats.rms, heldStats.rms);

    if (bounded(fillStats) && bounded(heldStats) && heldStats.rms > 1e-4)
        pass("freeze holds the buffer and keeps rendering bounded audio after input stops");
    else
        fail("freeze did not hold a bounded buffer loop");
}

// ------------------------------------------------------------- allocation ----

void testAllocationTrap()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    const auto p = defaultParams();

    std::vector<SampleType> inL(1024, 0.1f);
    std::vector<SampleType> inR(1024, -0.1f);
    std::vector<SampleType> outL(1024, 0.0f);
    std::vector<SampleType> outR(1024, 0.0f);
    const SampleType* inPtrs[2] = { inL.data(), inR.data() };
    SampleType* outPtrs[2] = { outL.data(), outR.data() };

    engine.setParams(p);
    engine.reset();

    gAllocCount.store(0, std::memory_order_relaxed);
    gTrapAllocs.store(true, std::memory_order_release);
    engine.process(inPtrs, outPtrs, 2, 1024);
    gTrapAllocs.store(false, std::memory_order_release);

    const int allocs = gAllocCount.load(std::memory_order_relaxed);
    if (allocs == 0)
        pass("process() performs no heap allocation");
    else
        fail("process() allocated " + std::to_string(allocs) + " times");
}

// ------------------------------------------------------------------ pitch ----

void testPitchKnobDoesSomething()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);

    auto input = noiseInput(17640, 44100.0, 0.4, 1212.0);

    auto base = defaultParams();
    auto up = base; up.pitchSemi = 12.0;
    auto down = base; down.pitchSemi = -12.0;

    const auto r0 = render(engine, base, input, 512);
    const auto r1 = render(engine, up, input, 512);
    const auto r2 = render(engine, down, input, 512);

    auto diff = [](const Render& a, const Render& b)
    {
        double d = 0.0;
        for (size_t i = 0; i < a.left.size(); ++i)
            d = std::max(d, static_cast<double>(std::fabs(a.left[i] - b.left[i])));
        return d;
    };

    const double dUp = diff(r0, r1);
    const double dDown = diff(r0, r2);

    std::printf("  [note] pitch +/-12 output difference: %.4f / %.4f\n", dUp, dDown);

    const auto s1 = statsOf(r1);
    const auto s2 = statsOf(r2);

    if (dUp > 1e-3 && dDown > 1e-3 && bounded(s1) && bounded(s2))
        pass("Pitch shifts the grain read rate audibly and stays bounded");
    else
        fail("Pitch did not change the output as expected");
}

void testGrainsAreActive()
{
    Korn::Engine<SampleType> engine;
    engine.prepare(44100.0);
    const auto p = defaultParams();

    std::vector<SampleType> inL(4410, 0.2f);
    std::vector<SampleType> inR(4410, 0.2f);
    std::vector<SampleType> outL(4410, 0.0f);
    std::vector<SampleType> outR(4410, 0.0f);
    const SampleType* inPtrs[2] = { inL.data(), inR.data() };
    SampleType* outPtrs[2] = { outL.data(), outR.data() };

    engine.setParams(p);
    engine.reset();
    engine.process(inPtrs, outPtrs, 2, 4410);

    if (engine.getActiveGrains() > 0)
        pass("grain scheduler spawns grains at the default density");
    else
        fail("no grains were active at the default density");
}

} // namespace

void* operator new(std::size_t sz)
{
    if (gTrapAllocs.load(std::memory_order_acquire))
        gAllocCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(sz == 0 ? 1 : sz);
    if (!p)
        throw std::bad_alloc();
    return p;
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

int main()
{
    // Pin FTZ/DAZ so baselines do not flip between CI runners and CPUs
    // (docs/realtime-safety-rules.md: every test main() must pin them).
#if defined(__x86_64__) || defined(__i386__)
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif

    std::printf("=== Korn DSP ASan+UBSan Suite ===\n");

    testMixZeroIsBitExact();
    testFeedbackZeroWritesNothingBack();
    testEndpointsBounded();
    testImpulseBounded();
    testDecayToSilence();
    testWorstCaseDecay();
    testDcBlocked();
    testBlockInvariance();
    testRateSanity();
    testMonoFoldDown();
    testZeroAndOversizedBlocks();
    testHostileInput();
    testResetEqualsFresh();
    testFreezeHoldsAndStaysBounded();
    testAllocationTrap();
    testPitchKnobDoesSomething();
    testGrainsAreActive();

    std::printf("=== Korn: %d passed, %d failed ===\n", passes, failures);
    return failures == 0 ? 0 : 1;
}
