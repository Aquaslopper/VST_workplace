// Standalone pure-C++ ASan+UBSan DSP test suite for YoinReverb.
//
// YoinReverb's engine (YoinReverbDSP.h) is JUCE-free, so per AGENTS.md §5
// this suite compiles and runs directly with g++ (no JUCE checkout):
//
//   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra
//       -fsanitize=address,undefined -fno-sanitize-recover=all
//       -fsanitize=float-divide-by-zero
//       -Iplugins/YoinReverb/source
//       plugins/YoinReverb/tests/tests.cpp -o /tmp/yoin_dsp_test
//   timeout 300s /tmp/yoin_dsp_test 1
//
// Thresholds are the pre-registered criteria in
// plugins/YoinReverb/DESIGN.md (peak <= 2.0, decay to silence, DC,
// partition invariance, reset-equals-fresh, no allocation in
// processBlock, every parameter audible). Never loosen them to pass.

#include "YoinReverbDSP.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <vector>

#if defined(__SSE__)
#include <immintrin.h>
#endif

namespace
{

// ---- allocation trap (counts only while armed) ----
std::atomic<long> g_allocCount { 0 };
std::atomic<bool> g_allocArmed { false };

} // namespace

void* operator new(std::size_t n)
{
    if (g_allocArmed.load(std::memory_order_relaxed))
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(n != 0 ? n : 1);
    if (p == nullptr)
        throw std::bad_alloc();
    return p;
}
void* operator new[](std::size_t n)
{
    if (g_allocArmed.load(std::memory_order_relaxed))
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(n != 0 ? n : 1);
    if (p == nullptr)
        throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace
{

using namespace yoinreverb;

std::mt19937 rng { 0x5EEDu };
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}
void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

bool finiteBounded(const std::vector<double>& v)
{
    for (double x : v)
        if (! (x >= -2.0 && x <= 2.0))
            return false;
    return true;
}

double windowRms(const std::vector<double>& v, double sr, double fromSec, double toSec)
{
    const int a = static_cast<int>(fromSec * sr);
    const int b = std::min(static_cast<int>(toSec * sr), static_cast<int>(v.size()));
    if (b <= a)
        return 0.0;
    double sq = 0.0;
    for (int i = a; i < b; ++i)
        sq += v[static_cast<size_t>(i)] * v[static_cast<size_t>(i)];
    return std::sqrt(sq / static_cast<double>(b - a));
}

double windowPeak(const std::vector<double>& v, double sr, double fromSec, double toSec)
{
    const int a = static_cast<int>(fromSec * sr);
    const int b = std::min(static_cast<int>(toSec * sr), static_cast<int>(v.size()));
    double m = 0.0;
    for (int i = a; i < b; ++i)
        m = std::max(m, std::abs(v[static_cast<size_t>(i)]));
    return m;
}

double windowMean(const std::vector<double>& v, double sr, double fromSec, double toSec)
{
    const int a = static_cast<int>(fromSec * sr);
    const int b = std::min(static_cast<int>(toSec * sr), static_cast<int>(v.size()));
    if (b <= a)
        return 0.0;
    double s = 0.0;
    for (int i = a; i < b; ++i)
        s += v[static_cast<size_t>(i)];
    return s / static_cast<double>(b - a);
}

double overallRms(const std::vector<double>& v)
{
    if (v.empty())
        return 0.0;
    double sq = 0.0;
    for (double x : v)
        sq += x * x;
    return std::sqrt(sq / static_cast<double>(v.size()));
}

enum class Excitation { Impulse, NoiseBurst, PinkBurst, DcStep, SineBurst, Constant, Hostile };

template <typename SampleType>
struct RenderResult
{
    std::vector<double> outL;
    std::vector<double> outR;
};

// Deterministic excitation as a function of absolute sample index.
double excite(Excitation kind, int index, double sr, int channel)
{
    const double t = static_cast<double>(index) / sr;
    switch (kind)
    {
        case Excitation::Impulse:
            return index == 0 ? 0.5 : 0.0;
        case Excitation::NoiseBurst:
        {
            if (t >= 1.0)
                return 0.0;
            // Per-sample deterministic hash noise (block-size independent).
            std::uint32_t h = static_cast<std::uint32_t>(index * 2654435761u
                                                       + static_cast<std::uint32_t>(channel * 40503) + 12345u);
            h ^= h >> 13;
            h *= 0x5bd1e995u;
            h ^= h >> 15;
            const double u = static_cast<double>(h & 0xffffffu) / 16777216.0;
            return (u * 2.0 - 1.0) * 0.3;
        }
        case Excitation::PinkBurst:
        {
            // Precomputed outside would be easier; approximate with smoothed hash noise
            // via a short deterministic recurrence keyed on index (same for all block sizes
            // because the harness below generates whole buffers up front).
            return 0.0; // filled by caller-side pre-render below (unused path)
        }
        case Excitation::DcStep:
            return t < 0.5 ? 0.5 : 0.0;
        case Excitation::SineBurst:
            return t < 1.0 ? 0.9 * std::sin(kTwoPi * 440.0 * t) : 0.0;
        case Excitation::Constant:
            return 100.0;
        case Excitation::Hostile:
        {
            const int m = index % 7;
            if (m == 0) return std::numeric_limits<double>::quiet_NaN();
            if (m == 1) return std::numeric_limits<double>::infinity();
            if (m == 2) return 1.0e30;
            if (m == 3) return -1.0e30;
            if (m == 4) return 100.0;
            if (m == 5) return -100.0;
            return 0.25;
        }
    }
    return 0.0;
}

template <typename SampleType>
RenderResult<SampleType> render(const Params& params, double sr, double seconds, int blockSize,
                                Excitation kind, bool snap = true)
{
    YoinEngine<SampleType> engine;
    engine.prepare(sr);
    if (snap)
        engine.snapParams(params);
    else
        engine.setParams(params);

    const int total = static_cast<int>(seconds * sr);
    RenderResult<SampleType> result;
    result.outL.assign(static_cast<size_t>(total), 0.0);
    result.outR.assign(static_cast<size_t>(total), 0.0);

    // Pink-ish burst: one-pole smoothed noise, pre-rendered whole so the
    // sequence is identical for every block size.
    std::vector<double> pinkL;
    if (kind == Excitation::PinkBurst)
    {
        pinkL.assign(static_cast<size_t>(total), 0.0);
        double state = 0.0;
        const double a = 1.0 - std::exp(-kTwoPi * 800.0 / sr);
        std::uint32_t h = 987654321u;
        for (int i = 0; i < total && static_cast<double>(i) / sr < 1.0; ++i)
        {
            h = h * 1664525u + 1013904223u;
            const double u = static_cast<double>((h >> 9) & 0x7fffffu) / 8388608.0 - 1.0;
            state += a * (u - state);
            pinkL[static_cast<size_t>(i)] = state * 1.2;
        }
    }

    const auto sampleAt = [&](int i, int ch) -> SampleType
    {
        if (kind == Excitation::PinkBurst)
            return static_cast<SampleType>(pinkL[static_cast<size_t>(i)]);
        return static_cast<SampleType>(excite(kind, i, sr, ch));
    };

    std::vector<SampleType> inL(static_cast<size_t>(std::max(1, blockSize)));
    std::vector<SampleType> inR(static_cast<size_t>(std::max(1, blockSize)));
    std::vector<SampleType> outL(static_cast<size_t>(std::max(1, blockSize)));
    std::vector<SampleType> outR(static_cast<size_t>(std::max(1, blockSize)));

    for (int start = 0; start < total; start += blockSize)
    {
        const int n = std::min(blockSize, total - start);
        for (int i = 0; i < n; ++i)
        {
            inL[static_cast<size_t>(i)] = sampleAt(start + i, 0);
            inR[static_cast<size_t>(i)] = sampleAt(start + i, 1);
        }
        engine.processBlock(inL.data(), inR.data(), outL.data(), outR.data(), n);
        for (int i = 0; i < n; ++i)
        {
            result.outL[static_cast<size_t>(start + i)] = static_cast<double>(outL[static_cast<size_t>(i)]);
            result.outR[static_cast<size_t>(start + i)] = static_cast<double>(outR[static_cast<size_t>(i)]);
        }
    }
    return result;
}

Params defaultsWet()
{
    Params p;
    p.dry = 0.0;
    p.wet = 1.0;
    return p;
}

void checkBounded(const std::vector<double>& v, double sr, const char* label)
{
    (void) sr;
    if (! finiteBounded(v))
        fail(std::string(label) + ": output non-finite or beyond [-2,2]");
}

// ---------------- tests ----------------

void testTables()
{
    std::printf("[test] tables: primes, gains, cards, hadamard, damping magnitude\n");
    for (int i = 0; i < kNumLines; ++i)
        if (! isPrimeDelay(kBaseDelaySamples44k[static_cast<size_t>(i)]))
            fail("FDN base delay not prime: " + std::to_string(kBaseDelaySamples44k[static_cast<size_t>(i)]));

    double erSum = 0.0;
    for (double g : kEarlyTapGains)
        erSum += std::abs(g);
    if (erSum > 1.6)
        fail("ER tap gain sum exceeds documented 1.6");

    double minSize = 1e9, maxT60 = 0.0;
    for (const auto& c : kCards)
    {
        minSize = std::min(minSize, c.sizeMul);
        maxT60 = std::max(maxT60, c.t60Mul);
        if (c.sizeMul < 0.8 || c.sizeMul > 1.31 || c.t60Mul > 1.61)
            fail("card multiplier outside documented bounds");
    }
    double gmax = 0.0;
    for (int i = 0; i < kNumLines; ++i)
    {
        const double tMinSec = baseDelayMs(i) * 0.001 * 0.25 * minSize;
        gmax = std::max(gmax, feedbackGain(tMinSec, 6.0 * maxT60));
    }
    note("worst legal feedback gain gmax=" + std::to_string(gmax));
    if (! (gmax < 0.999))
        fail("worst-case feedback gain not < 0.999");
    if (! (gmax > 0.98))
        fail("worst-case feedback gain unexpectedly low (table check broken?)");

    for (int card = 0; card < kNumCards; ++card)
    {
        for (int i = 0; i < kNumLines; ++i)
        {
            for (int j = 0; j < kNumLines; ++j)
            {
                double dot = 0.0;
                for (int k = 0; k < kNumLines; ++k)
                    dot += static_cast<double>(hadamardSign(card, i, k) * hadamardSign(card, j, k));
                const double expect = (i == j) ? 16.0 : 0.0;
                if (std::abs(dot - expect) > 1e-9)
                    fail("Hadamard not orthonormal for card " + std::to_string(card));
            }
        }
    }

    const double combos[][3] = { { 0, 0, 0 }, { 1, 1, 1 }, { 0.35, 0.20, 0.10 },
                                { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0.7, 0.4, 0.9 } };
    for (double sr : { 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (const auto& c : combos)
        {
            double worst = 0.0;
            for (int k = 0; k <= 600; ++k)
            {
                const double f = 20.0 * std::pow(1000.0, static_cast<double>(k) / 600.0); // 20 Hz..20 kHz
                worst = std::max(worst, dampingMagnitude(f, sr, c[0], c[1], c[2]));
            }
            if (worst > 1.0 + 1e-6)
                fail("damping cascade magnitude exceeds 1 at sr=" + std::to_string(sr)
                     + " worst=" + std::to_string(worst));
        }
    }
}

void testSmoke()
{
    std::printf("[test] smoke: defaults impulse + noise, float and double\n");
    const auto imp = render<double>(defaultsWet(), 44100.0, 2.0, 512, Excitation::Impulse);
    checkBounded(imp.outL, 44100.0, "smoke impulse double");
    if (windowPeak(imp.outL, 44100.0, 0.0, 0.5) < 1e-3)
        fail("smoke impulse: wet path silent");
    const auto noi = render<float>(defaultsWet(), 44100.0, 2.0, 512, Excitation::NoiseBurst);
    checkBounded(noi.outL, 44100.0, "smoke noise float");
    if (windowRms(noi.outL, 44100.0, 0.2, 1.0) < 1e-3)
        fail("smoke noise: wet path silent during burst");
    note("impulse peak=" + std::to_string(windowPeak(imp.outL, 44100.0, 0.0, 0.5))
         + " noise burst rms=" + std::to_string(windowRms(noi.outL, 44100.0, 0.2, 1.0)));
}

void testDecayGates()
{
    std::printf("[test] decay gates: worst corner 25 s, defaults\n");
    Params worst = defaultsWet();
    worst.decaySec = 6.0;
    worst.sizePct = 25.0;
    worst.card = 7; // Aug Pampas, t60Mul 1.6 -> T60eff 9.6 s
    worst.dampHigh = worst.dampMid = worst.dampLow = 0.0;
    worst.harmonics = 0.0;
    worst.modDepth = 1.0;
    worst.modRateHz = 5.0;
    worst.wash = 0.5;
    worst.preDelayMs = 300.0;

    const auto r = render<double>(worst, 44100.0, 25.0, 512, Excitation::Impulse);
    checkBounded(r.outL, 44100.0, "decay worst");
    const double tailRms = windowRms(r.outL, 44100.0, 24.0, 25.0);
    const double tailPeak = windowPeak(r.outL, 44100.0, 24.0, 25.0);
    note("worst-corner final-1s rms=" + std::to_string(tailRms) + " peak=" + std::to_string(tailPeak));
    if (tailRms >= 1e-3)
        fail("decay worst corner: final RMS >= 1e-3 (sustained plateau?)");
    if (tailPeak >= 0.01)
        fail("decay worst corner: final peak >= 0.01");

    double prev = std::numeric_limits<double>::max();
    for (int s = 2; s < 24; ++s)
    {
        const double w = windowRms(r.outL, 44100.0, static_cast<double>(s), static_cast<double>(s + 1));
        if (w > prev * 1.05 + 1e-12)
            fail("decay worst corner: RMS grew between 1s windows at s=" + std::to_string(s));
        prev = w;
    }

    Params worstH = worst;
    worstH.harmonics = 1.0;
    const auto rh = render<float>(worstH, 44100.0, 25.0, 512, Excitation::Impulse);
    checkBounded(rh.outL, 44100.0, "decay worst harm100");
    if (windowRms(rh.outL, 44100.0, 24.0, 25.0) >= 1e-3)
        fail("decay worst corner (harmonics 100%): final RMS >= 1e-3");

    const auto rd = render<double>(defaultsWet(), 44100.0, 9.0, 512, Excitation::Impulse);
    checkBounded(rd.outL, 44100.0, "decay defaults");
    if (windowRms(rd.outL, 44100.0, 8.0, 9.0) >= 1e-3)
        fail("decay defaults: final RMS >= 1e-3 after 8 s");
}

void testPartitionInvariance()
{
    std::printf("[test] partition invariance + oversized block\n");
    const Params p = defaultsWet();
    const auto a = render<double>(p, 44100.0, 2.0, 64, Excitation::NoiseBurst);
    const auto b = render<double>(p, 44100.0, 2.0, 512, Excitation::NoiseBurst);
    const auto c = render<double>(p, 44100.0, 2.0, 1024, Excitation::NoiseBurst);
    const auto big = render<double>(p, 44100.0, 2.0, 65536, Excitation::NoiseBurst);
    const auto cmp = [](const std::vector<double>& x, const std::vector<double>& y, const char* label)
    {
        if (x.size() != y.size())
        {
            fail(std::string(label) + ": size mismatch");
            return;
        }
        double m = 0.0;
        for (size_t i = 0; i < x.size(); ++i)
            m = std::max(m, std::abs(x[i] - y[i]));
        note(std::string("partition maxdiff ") + label + "=" + std::to_string(m));
        if (m >= 1e-6)
            fail(std::string("partition invariance violated: ") + label);
    };
    cmp(a.outL, b.outL, "64 vs 512");
    cmp(c.outL, b.outL, "1024 vs 512");
    cmp(big.outL, b.outL, "65536 vs 512");
}

void testResetEqualsFresh()
{
    std::printf("[test] reset-equals-fresh\n");
    const Params p = defaultsWet();
    YoinEngine<double> used;
    used.prepare(44100.0);
    used.snapParams(p);
    // Drive the used engine directly, then reset it.
    {
        std::vector<double> in(512, 0.3), o1(512), o2(512);
        for (int i = 0; i < 20; ++i)
            used.processBlock(in.data(), in.data(), o1.data(), o2.data(), 512);
    }
    used.reset();
    YoinEngine<double> fresh;
    fresh.prepare(44100.0);
    fresh.snapParams(p);

    const int n = 8192;
    std::vector<double> in(static_cast<size_t>(n), 0.0), aL(static_cast<size_t>(n)), aR(static_cast<size_t>(n));
    std::vector<double> bL(static_cast<size_t>(n)), bR(static_cast<size_t>(n));
    in[0] = 0.5;
    used.processBlock(in.data(), in.data(), aL.data(), aR.data(), n);
    fresh.processBlock(in.data(), in.data(), bL.data(), bR.data(), n);
    double m = 0.0;
    for (int i = 0; i < n; ++i)
        m = std::max(m, std::abs(aL[static_cast<size_t>(i)] - bL[static_cast<size_t>(i)]));
    if (m != 0.0)
        fail("reset-equals-fresh: outputs differ after reset, maxdiff=" + std::to_string(m));
}

void testHostileAndDc()
{
    std::printf("[test] hostile inputs + DC step\n");
    const Params p = defaultsWet();
    for (Excitation kind : { Excitation::Constant, Excitation::Hostile })
    {
        const auto r = render<double>(p, 44100.0, 1.5, 512, kind);
        checkBounded(r.outL, 44100.0, "hostile");
        checkBounded(r.outR, 44100.0, "hostile R");
    }
    const auto dc = render<double>(p, 44100.0, 6.0, 512, Excitation::DcStep);
    checkBounded(dc.outL, 44100.0, "dc step");
    const double mean = windowMean(dc.outL, 44100.0, 5.0, 6.0);
    note("dc-step final mean=" + std::to_string(mean));
    if (std::abs(mean) >= 1e-3)
        fail("DC step: output DC mean >= 1e-3 in final second");
    if (windowRms(dc.outL, 44100.0, 5.0, 6.0) >= 1e-3)
        fail("DC step: tail did not decay");
}

void testEndpointsAndCards()
{
    std::printf("[test] endpoints (all-min/all-max), card sweep\n");
    Params allMin = defaultsWet();
    allMin.preDelayMs = 0.0; allMin.earlyLevel = 0.0; allMin.edge = 0.0;
    allMin.wash = 0.0; allMin.decaySec = 0.20; allMin.sizePct = 25.0;
    allMin.dampHigh = allMin.dampMid = allMin.dampLow = 0.0;
    allMin.harmonics = 0.0; allMin.modDepth = 0.0; allMin.modRateHz = 0.05;
    allMin.card = 0;

    Params allMax = defaultsWet();
    allMax.preDelayMs = 300.0; allMax.earlyLevel = 1.0; allMax.edge = 1.0;
    allMax.wash = 1.0; allMax.decaySec = 6.0; allMax.sizePct = 300.0;
    allMax.dampHigh = allMax.dampMid = allMax.dampLow = 1.0;
    allMax.harmonics = 1.0; allMax.modDepth = 1.0; allMax.modRateHz = 5.0;
    allMax.card = 11;

    for (const Params& p : { allMin, allMax, defaultsWet() })
    {
        const auto r = render<float>(p, 44100.0, 1.5, 512, Excitation::NoiseBurst);
        checkBounded(r.outL, 44100.0, "endpoint");
        if (windowRms(r.outL, 44100.0, 0.1, 1.0) < 1e-5)
            fail("endpoint render unexpectedly silent (wet path dead?)");
    }

    for (int card = 0; card < kNumCards; ++card)
    {
        Params p = defaultsWet();
        p.card = card;
        p.decaySec = 6.0;
        const auto r = render<float>(p, 44100.0, 1.0, 512, Excitation::NoiseBurst);
        checkBounded(r.outL, 44100.0, "card sweep");
        if (windowRms(r.outL, 44100.0, 0.05, 1.0) < 1e-5)
            fail("card " + std::to_string(card) + ": wet path silent");
    }
}

double maxDiff(const std::vector<double>& a, const std::vector<double>& b)
{
    double m = 0.0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        m = std::max(m, std::abs(a[i] - b[i]));
    return m;
}

void expectDiffers(const char* label, const Params& base, const Params& variant,
                   Excitation kind, double seconds = 2.0)
{
    const auto a = render<double>(base, 44100.0, seconds, 512, kind);
    const auto b = render<double>(variant, 44100.0, seconds, 512, kind);
    const double d = maxDiff(a.outL, b.outL);
    const double rel = d / std::max(1e-12, std::max(overallRms(a.outL), overallRms(b.outL)));
    note(std::string(label) + ": maxdiff=" + std::to_string(d) + " rel=" + std::to_string(rel));
    if (! (d > 1e-4 && rel > 0.01))
        fail(std::string("dead-knob check failed: ") + label);
}

void testParametersDoSomething()
{
    std::printf("[test] every parameter does something (dead-knob detector)\n");
    const Params base = defaultsWet();

    { Params v = base; v.earlyLevel = 0.0; expectDiffers("early_level 0 vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.edge = 0.0; expectDiffers("edge 0 vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.wash = 0.0; expectDiffers("wash 0 vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.wash = 1.0; expectDiffers("wash 100 vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.decaySec = 0.20; expectDiffers("decay min vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.decaySec = 6.0; expectDiffers("decay max vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.sizePct = 25.0; expectDiffers("size min vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.sizePct = 300.0; expectDiffers("size max vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.dampHigh = 1.0; expectDiffers("damp_high max vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.dampMid = 1.0; expectDiffers("damp_mid max vs default", base, v, Excitation::NoiseBurst); }
    { Params v = base; v.dampLow = 1.0; expectDiffers("damp_low max vs default", base, v, Excitation::PinkBurst); }
    { Params v = base; v.harmonics = 1.0; expectDiffers("harmonics max vs default (loud sine)", base, v, Excitation::SineBurst); }
    { Params v = base; v.modDepth = 1.0; expectDiffers("mod_depth max vs default", base, v, Excitation::NoiseBurst); }
    { Params a = base; a.modDepth = 1.0; a.modRateHz = 0.05;
      Params b = base; b.modDepth = 1.0; b.modRateHz = 5.0;
      expectDiffers("mod_rate min vs max (depth max)", a, b, Excitation::NoiseBurst); }
    { Params v = base; v.card = 10; Params u = base; u.card = 2;
      expectDiffers("card Nov vs Mar", u, v, Excitation::NoiseBurst); }

    // Pre-delay shifts the wet onset.
    {
        Params a = defaultsWet(); a.preDelayMs = 0.0;
        Params b = defaultsWet(); b.preDelayMs = 250.0;
        const auto ra = render<double>(a, 44100.0, 1.0, 512, Excitation::Impulse);
        const auto rb = render<double>(b, 44100.0, 1.0, 512, Excitation::Impulse);
        const auto firstAbove = [](const std::vector<double>& v)
        {
            for (size_t i = 0; i < v.size(); ++i)
                if (std::abs(v[i]) > 1e-4)
                    return static_cast<double>(i);
            return -1.0;
        };
        const double shiftMs = (firstAbove(rb.outL) - firstAbove(ra.outL)) / 44.1;
        note("pre-delay onset shift=" + std::to_string(shiftMs) + " ms");
        if (shiftMs < 200.0)
            fail("pre-delay does not shift wet onset");
    }

    // Dry/Wet exactness.
    {
        Params p;
        p.dry = 1.0; p.wet = 0.0;
        const auto r = render<double>(p, 44100.0, 1.0, 512, Excitation::SineBurst);
        double m = 0.0;
        const int total = 44100;
        for (int i = 0; i < total; ++i)
        {
            const double expected = excite(Excitation::SineBurst, i, 44100.0, 0);
            m = std::max(m, std::abs(r.outL[static_cast<size_t>(i)] - expected));
        }
        if (m > 1e-9)
            fail("dry=100% wet=0% not exact passthrough, maxdiff=" + std::to_string(m));

        Params z;
        z.dry = 0.0; z.wet = 0.0;
        const auto rz = render<double>(z, 44100.0, 0.5, 512, Excitation::NoiseBurst);
        for (double x : rz.outL)
            if (x != 0.0)
            {
                fail("dry=0% wet=0% not exact silence");
                break;
            }
    }
}

void testRatesAndBlocks()
{
    std::printf("[test] sample rates 8k..192k, odd block sizes, morph click\n");
    for (double sr : { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        const auto r = render<float>(defaultsWet(), sr, 1.0, 512, Excitation::NoiseBurst);
        checkBounded(r.outL, sr, "rate sweep");
        if (windowRms(r.outL, sr, 0.1, 0.9) < 1e-5)
            fail("rate " + std::to_string(sr) + ": wet silent");
    }
    for (int block : { 1, 7, 333, 4096 })
    {
        const auto r = render<float>(defaultsWet(), 44100.0, 0.5, block, Excitation::NoiseBurst);
        checkBounded(r.outL, 44100.0, "block sweep");
    }

    // Card morph mid-tail must not blast.
    {
        YoinEngine<double> eng;
        eng.prepare(44100.0);
        Params p = defaultsWet();
        eng.snapParams(p);
        const int total = 44100 * 2;
        std::vector<double> in(static_cast<size_t>(total), 0.0), out(static_cast<size_t>(total), 0.0);
        std::uint32_t h = 2463534242u;
        for (int i = 0; i < 22050; ++i)
        {
            h = h * 1664525u + 1013904223u;
            in[static_cast<size_t>(i)] = (static_cast<double>((h >> 9) & 0x7fffffu) / 8388608.0 - 1.0) * 0.5;
        }
        eng.processBlock(in.data(), in.data(), out.data(), out.data(), 22050);
        p.card = 10;
        eng.setParams(p);
        eng.processBlock(in.data() + 22050, in.data() + 22050, out.data() + 22050, out.data() + 22050, total - 22050);
        checkBounded(out, 44100.0, "morph");
        double maxStep = 0.0;
        for (int i = 22050; i < total; ++i)
            maxStep = std::max(maxStep, std::abs(out[static_cast<size_t>(i)] - out[static_cast<size_t>(i - 1)]));
        note("morph max sample step=" + std::to_string(maxStep));
        if (! (maxStep < 0.5))
            fail("card morph produced a blast click");
    }
}

void testAllocationTrap()
{
    std::printf("[test] no allocation during processBlock\n");
    YoinEngine<float> engF;
    engF.prepare(44100.0);
    engF.snapParams(defaultsWet());
    YoinEngine<double> engD;
    engD.prepare(44100.0);
    engD.snapParams(defaultsWet());

    std::vector<float> fIn(512, 0.25f), fOut(512);
    std::vector<double> dIn(512, 0.25), dOut(512);
    engF.processBlock(fIn.data(), fIn.data(), fOut.data(), fOut.data(), 512); // warm-up
    engD.processBlock(dIn.data(), dIn.data(), dOut.data(), dOut.data(), 512);

    g_allocCount.store(0);
    g_allocArmed.store(true);
    for (int i = 0; i < 50; ++i)
    {
        engF.setParams(defaultsWet());
        engF.processBlock(fIn.data(), fIn.data(), fOut.data(), fOut.data(), 512);
        engD.setParams(defaultsWet());
        engD.processBlock(dIn.data(), dIn.data(), dOut.data(), dOut.data(), 512);
    }
    g_allocArmed.store(false);
    const long n = g_allocCount.load();
    note("allocations during processBlock: " + std::to_string(n));
    if (n != 0)
        fail("engine allocated during processBlock");
}

} // namespace

int main(int argc, char** argv)
{
    (void) argc;
    (void) argv;
#if defined(__SSE__)
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif

    testTables();
    testSmoke();
    testDecayGates();
    testPartitionInvariance();
    testResetEqualsFresh();
    testHostileAndDc();
    testEndpointsAndCards();
    testParametersDoSomething();
    testRatesAndBlocks();
    testAllocationTrap();

    if (failures == 0)
        std::printf("ALL ENGINE TESTS PASSED\n");
    else
        std::printf("%d ENGINE TEST FAILURE(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
