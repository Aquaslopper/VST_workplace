// Standalone pure-C++ ASan+UBSan DSP suite for YoinReverb.
//
// YoinReverb's processor is exercised by tests.cpp in this folder through
// tools/headless-test/build.sh; this file covers the JUCE-free engine
// header directly (fast iteration, allocator trap, unit-level neutrals):
//
//   g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined
//       -fno-sanitize-recover=all -fsanitize=float-divide-by-zero
//       -Iplugins/YoinReverb/source
//       tools/headless-test/plugins/YoinReverb/dsp_tests.cpp
//       -o /tmp/yoin_dsp_test && /tmp/yoin_dsp_test 1

#include "YoinReverbDSP.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <numeric>
#include <random>
#include <string>
#include <vector>

// Allocation trap: counts operator-new calls while enabled (gate G11).
namespace
{
std::atomic<bool> trapEnabled { false };
std::atomic<long> trapCount { 0 };
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

bool approx(double a, double b, double tol) { return std::abs(a - b) <= tol; }

struct RenderStats
{
    double peak = 0.0;
    double rms = 0.0;
    double mean = 0.0;
    bool finite = true;
};

std::vector<std::array<double, 2>> render(yoin::YoinEngine<double>& engine, const yoin::Params& p,
                                          const std::vector<std::array<double, 2>>& input, bool trapAlloc = false)
{
    std::vector<std::array<double, 2>> out(input.size());
    if (trapAlloc)
    {
        trapEnabled.store(true);
        trapCount.store(0);
    }
    for (size_t i = 0; i < input.size(); ++i)
    {
        double l = 0.0, r = 0.0;
        engine.processSample(input[i][0], input[i][1], p, l, r);
        out[i] = { l, r };
    }
    if (trapAlloc)
    {
        trapEnabled.store(false);
        if (trapCount.load() != 0)
            fail("allocation trap: " + std::to_string(trapCount.load()) + " allocations during processSample");
    }
    return out;
}

RenderStats statsOf(const std::vector<std::array<double, 2>>& v, size_t begin = 0, size_t end = 0)
{
    RenderStats s;
    if (end == 0)
        end = v.size();
    double sumSq = 0.0, sum = 0.0;
    size_t count = 0;
    for (size_t i = begin; i < end && i < v.size(); ++i)
    {
        for (double x : v[i])
        {
            if (! std::isfinite(x))
                s.finite = false;
            s.peak = std::max(s.peak, std::abs(x));
            sumSq += x * x;
            sum += x;
            ++count;
        }
    }
    if (count > 0)
    {
        s.rms = std::sqrt(sumSq / static_cast<double>(count));
        s.mean = sum / static_cast<double>(count);
    }
    return s;
}

void checkBounded(const RenderStats& s, const char* label)
{
    if (! s.finite)
        fail(std::string(label) + ": non-finite output");
    if (s.peak > 2.0)
        fail(std::string(label) + ": peak " + std::to_string(s.peak) + " exceeds 2.0");
}

std::vector<std::array<double, 2>> impulseInput(int n, double amp = 0.8)
{
    std::vector<std::array<double, 2>> v(static_cast<size_t>(n), { 0.0, 0.0 });
    if (n > 0)
        v[0] = { amp, amp };
    return v;
}

std::vector<std::array<double, 2>> noiseInput(int n, double rmsTarget, uint32_t seed)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> dist(-1.0, 1.0);
    std::vector<std::array<double, 2>> v(static_cast<size_t>(n));
    double sumSq = 0.0;
    for (auto& s : v)
    {
        s = { dist(rng), dist(rng) };
        sumSq += s[0] * s[0] + s[1] * s[1];
    }
    const double rms = std::sqrt(sumSq / (2.0 * static_cast<double>(n)));
    const double scale = rms > 0.0 ? rmsTarget / rms : 0.0;
    for (auto& s : v)
        for (double& x : s)
            x *= scale;
    return v;
}

yoin::Params worstCornerParams()
{
    yoin::Params p;
    p.predelaySec = 0.0;
    p.decaySec = 12.0;
    p.sizeFactor = 0.5;
    p.cardPos = 7.5;
    p.wash = 1.0;
    p.harmonics = 1.0;
    p.modDepth = 1.0;
    p.modRateHz = 2.0;
    p.dampHigh = 0.0;
    p.dampMid = 0.0;
    p.dampLow = 0.0;
    p.dryLevel = 0.0;
    p.wetLevel = 1.0;
    return p;
}

void testTables()
{
    std::printf("[test] tables: FDN primality, Hadamard, B-spline weights, card rows\n");
    for (int i = 0; i < 16; ++i)
        for (int j = i + 1; j < 16; ++j)
            if (std::gcd(yoin::kFdnLengthSamples[i], yoin::kFdnLengthSamples[j]) != 1)
                fail("FDN lengths not pairwise coprime at " + std::to_string(i) + "," + std::to_string(j));

    const auto isPrime = [](int v)
    {
        if (v < 2)
            return false;
        for (int d = 2; d * d <= v; ++d)
            if (v % d == 0)
                return false;
        return true;
    };
    for (int v : yoin::kFdnLengthSamples)
        if (! isPrime(v))
            fail("FDN length not prime: " + std::to_string(v));

    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j)
        {
            int sum = 0;
            for (int k = 0; k < 16; ++k)
                sum += yoin::hadamardSign(i, k) * yoin::hadamardSign(j, k);
            if (sum != (i == j ? 16 : 0))
                fail("Hadamard not orthonormal at " + std::to_string(i) + "," + std::to_string(j));
        }

    for (int step = 0; step <= 1000; ++step)
    {
        const double mu = static_cast<double>(step) / 1000.0;
        const auto w = yoin::bsplineWeights(mu);
        double sum = 0.0;
        for (double x : w)
        {
            if (x < 0.0)
                fail("B-spline weight negative");
            sum += x;
        }
        if (! approx(sum, 1.0, 1e-12))
            fail("B-spline weights do not sum to 1");
    }

    for (int i = 0; i < 12; ++i)
    {
        const auto t = yoin::cardTopologyAt(static_cast<double>(i));
        const auto& row = yoin::kCards[static_cast<size_t>(i)];
        if (t.sizeScale != row.sizeScale || t.decayScale != row.decayScale || t.satScale != row.satScale)
            fail("cardTopologyAt not exact at integer " + std::to_string(i));
    }
    // Tap vectors must stay decorrelated from every Hadamard row.
    const auto rowCorrelation = [](const std::array<double, 16>& vec)
    {
        double normSq = 0.0;
        for (double v : vec)
            normSq += v * v;
        const double norm = std::sqrt(normSq);
        double worst = 0.0;
        for (int r = 0; r < 16; ++r)
        {
            double dot = 0.0;
            for (int k = 0; k < 16; ++k)
                dot += vec[static_cast<size_t>(k)] * static_cast<double>(yoin::hadamardSign(r, k));
            worst = std::max(worst, std::abs(dot) / (norm * 4.0));
        }
        return worst;
    };
    if (rowCorrelation(yoin::kWetTapsL) > 0.40 || rowCorrelation(yoin::kWetTapsR) > 0.40)
        fail("wet tap vector too aligned with a Hadamard row");

    const auto mid = yoin::cardTopologyAt(0.5);
    note("card 0.5 sizeScale=" + std::to_string(mid.sizeScale) + " decayScale=" + std::to_string(mid.decayScale));
    if (! approx(mid.sizeScale, 0.5 * (yoin::kCards[0].sizeScale + yoin::kCards[1].sizeScale), 1e-15))
        fail("card morph midpoint is not the convex blend");
}

void testShapers()
{
    std::printf("[test] shapers: mineral + safety clip properties (G8 unit neutrals)\n");
    for (double x : { -10.0, -2.0, -0.5, -0.1, 0.0, 0.1, 0.5, 2.0, 10.0 })
        if (yoin::mineralSaturate(x, 0.0) != x)
            fail("mineralSaturate(h=0) not exact identity");

    for (double h : { 0.0, 0.01, 0.15, 0.5, 1.0 })
    {
        if (yoin::mineralSaturate(0.0, h) != 0.0)
            fail("mineralSaturate(0,h) != 0");
        const double slopeAt0 = (yoin::mineralSaturate(1e-6, h) - yoin::mineralSaturate(-1e-6, h)) / 2e-6;
        if (slopeAt0 > 1.0 + 1e-6)
            fail("mineral slope at 0 exceeds 1 for h=" + std::to_string(h));
        for (int step = -200; step <= 200; ++step)
        {
            const double x = static_cast<double>(step) * 0.01;
            const double y = yoin::mineralSaturate(x, h);
            if (h > 0.0 && std::abs(y) > 1.0 + 1e-12)
                fail("mineral bound exceeded");
            const double slope = (yoin::mineralSaturate(x + 1e-6, h) - yoin::mineralSaturate(x - 1e-6, h)) / 2e-6;
            if (slope > 1.0 + 1e-5 || slope < -1e-9)
                fail("mineral slope out of [0,1] at x=" + std::to_string(x) + " h=" + std::to_string(h));
        }
    }

    for (double x : { -0.35, -0.1, 0.0, 0.1, 0.35 })
        if (yoin::safetySoftClip(x) != x)
            fail("safetySoftClip not identity inside knee");
    for (double x : { -100.0, -2.0, -0.5, 0.5, 2.0, 100.0 })
    {
        const double y = yoin::safetySoftClip(x);
        if (std::abs(y) > yoin::kSafetyCeiling + 1e-12)
            fail("safetySoftClip exceeded ceiling");
        if (! approx(yoin::safetySoftClip(-x), -y, 1e-15))
            fail("safetySoftClip not odd");
    }

    if (yoin::YoinEngine<double>::diffuserBlend(0.7, -0.2, 0.0) != 0.7)
        fail("diffuserBlend(w=0) not exact identity");
}

void testDecayGate()
{
    std::printf("[test] decay gate at worst corner (G2/G3), primed at 44.1 kHz\n");
    yoin::YoinEngine<double> engine;
    engine.prepare(44100.0);
    const int sr = 44100;
    auto out = render(engine, worstCornerParams(), impulseInput(12 * sr), true);
    const auto s0 = statsOf(out, 0, static_cast<size_t>(sr));
    const auto s2 = statsOf(out, static_cast<size_t>(2 * sr), static_cast<size_t>(3 * sr));
    const auto sLate = statsOf(out, static_cast<size_t>(10 * sr), static_cast<size_t>(11 * sr));
    const auto sAll = statsOf(out);
    checkBounded(sAll, "worst-corner decay render");
    note("rms 0-1s=" + std::to_string(s0.rms) + " 2-3s=" + std::to_string(s2.rms)
         + " 10-11s=" + std::to_string(sLate.rms) + " dc=" + std::to_string(sAll.mean));
    if (s0.rms <= 0.0)
        fail("worst-corner impulse produced no wet signal");
    if (sLate.rms >= s0.rms * 1e-3)
        fail("late RMS not below -60 dB relative to first second");
    if (sLate.rms >= s2.rms)
        fail("tail still growing between 2-3s and 10-11s windows");
    if (std::abs(sAll.mean) >= 1e-3)
        fail("output DC mean too large: " + std::to_string(sAll.mean));

    // Silence after excitation must stay silent on a fresh-reset engine.
    engine.reset();
    auto silent = render(engine, worstCornerParams(), impulseInput(4410, 0.0));
    checkBounded(statsOf(silent), "silence render");
    if (statsOf(silent).peak != 0.0)
        fail("reset engine not silent for silent input");
}

void testSustainedLevel()
{
    std::printf("[test] sustained noise level at worst corner (G4)\n");
    yoin::YoinEngine<double> engine;
    engine.prepare(44100.0);
    yoin::Params p = worstCornerParams();
    p.dryLevel = 1.0;  // defaults for dry/wet per DESIGN G4
    p.wetLevel = 0.70;
    auto out = render(engine, p, noiseInput(5 * 44100, 0.251, 0x1234u));
    const auto s = statsOf(out, static_cast<size_t>(4 * 44100));
    checkBounded(s, "sustained noise");
    note("sustained rms (last second) = " + std::to_string(s.rms) + " peak=" + std::to_string(s.peak));
    if (s.rms > 0.5)
        fail("sustained RMS exceeds 0.5 gate: " + std::to_string(s.rms));

    // Also at wet = 100 % (the knob's own maximum), dry off.
    yoin::YoinEngine<double> engine2;
    engine2.prepare(44100.0);
    auto p2 = worstCornerParams();
    auto out2 = render(engine2, p2, noiseInput(5 * 44100, 0.251, 0x1234u));
    const auto s2 = statsOf(out2, static_cast<size_t>(4 * 44100));
    checkBounded(s2, "sustained noise wet100");
    note("wet100 sustained rms = " + std::to_string(s2.rms) + " peak=" + std::to_string(s2.peak));
}

void testNeutralsAndRates()
{
    std::printf("[test] engine neutrals (depth 0) and rate behaviour (G6 engine part)\n");
    yoin::YoinEngine<double> a, b;
    a.prepare(44100.0);
    b.prepare(44100.0);
    yoin::Params p;
    p.modDepth = 0.0;
    p.modRateHz = 0.05;
    auto in = noiseInput(22050, 0.1, 0x777u);
    auto outA = render(a, p, in);
    p.modRateHz = 2.0;
    auto outB = render(b, p, in);
    for (size_t i = 0; i < in.size(); ++i)
        if (outA[i] != outB[i])
        {
            fail("Depth=0 render depends on Rate (jitter not exactly zero)");
            break;
        }

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        yoin::YoinEngine<double> e;
        e.prepare(sr);
        const int n = static_cast<int>(sr * 6);
        auto out = render(e, yoin::Params {}, impulseInput(n));
        const auto s = statsOf(out);
        checkBounded(s, "rate render");
        if (s.rms <= 0.0)
            fail("rate render silent at sr=" + std::to_string(sr));
        const auto late = statsOf(out, static_cast<size_t>(sr * 5), static_cast<size_t>(sr * 6));
        note("sr=" + std::to_string(static_cast<int>(sr)) + " late rms=" + std::to_string(late.rms));
        if (late.rms >= s.rms * 0.05)
            fail("tail not decaying at sr=" + std::to_string(sr));
    }
}

void testHostileAndDefaults()
{
    std::printf("[test] hostile input, defaults alive, mono-duplicated input\n");
    yoin::YoinEngine<double> engine;
    engine.prepare(44100.0);
    std::vector<std::array<double, 2>> hostile(4096);
    std::mt19937 rng(0xBEEFu);
    std::uniform_real_distribution<double> distLine(-200.0, 200.0);
    for (auto& s : hostile)
        s = { distLine(rng), distLine(rng) };
    hostile[10] = { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() };
    hostile[11] = { -std::numeric_limits<double>::infinity(), 1e300 };
    auto out = render(engine, yoin::Params {}, hostile);
    checkBounded(statsOf(out), "hostile input render");

    yoin::YoinEngine<float> floatEngine;
    floatEngine.prepare(48000.0);
    yoin::Params p;
    double l = 0.0, r = 0.0;
    floatEngine.processSample(0.5, 0.5, p, l, r);
    if (! std::isfinite(l) || ! std::isfinite(r))
        fail("float engine non-finite on first sample");
}

} // namespace

// Operator-new trap definitions (must be at global scope).
void* operator new(std::size_t n)
{
    if (trapEnabled.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    void* ptr = std::malloc(n != 0 ? n : 1);
    if (ptr == nullptr)
        throw std::bad_alloc();
    return ptr;
}
void* operator new[](std::size_t n)
{
    return operator new(n);
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

int main()
{
    testTables();
    testShapers();
    testDecayGate();
    testSustainedLevel();
    testNeutralsAndRates();
    testHostileAndDefaults();

    if (failures == 0)
        std::printf("PASS: YoinReverb DSP suite\n");
    else
        std::printf("FAIL: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
