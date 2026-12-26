// Standalone pure-C++ ASan+UBSan suite for the JUCE-free YoinReverb DSP
// engine (YoinReverbDSP.h). Per AGENTS.md §5 the JUCE-free-DSP route is a
// standalone suite compiled directly with g++ (no JUCE checkout needed):
//
//   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra \
//       -fsanitize=address,undefined -fno-sanitize-recover=all \
//       -fsanitize=float-divide-by-zero 
//       -Iplugins/YoinReverb/source
//       plugins/YoinReverb/tests/dsp_tests.cpp -o /tmp/yoin_dsp_test
//   /tmp/yoin_dsp_test
//
// Thresholds below were pre-registered in ../DESIGN.md §11 before the
// engine was run (peak <= 2.0, decay to silence, DC ~ 0, block-partition
// null < 1e-6). They are not loosened to make failures pass.

#include "YoinReverbDSP.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <new>
#include <vector>

#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#if defined(__SSE3__)
#include <pmmintrin.h>
#endif
#endif

namespace
{

// Allocation trap (realtime-safety-rules): count allocations only while
// the gate is on, which the render helper enables strictly around
// Engine::processBlock calls (prepare allocations happen outside).
std::atomic<long> allocationCount { 0 };
std::atomic<bool> allocationTrapArmed { false };

void* operatorNewImpl(std::size_t size)
{
    if (allocationTrapArmed.load(std::memory_order_relaxed))
        allocationCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(size != 0 ? size : 1);
    if (p == nullptr)
        throw std::bad_alloc();
    return p;
}

} // namespace

void* operator new(std::size_t size) { return operatorNewImpl(size); }
void* operator new[](std::size_t size) { return operatorNewImpl(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace
{

int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void check(bool condition, const std::string& msg)
{
    if (!condition)
        fail(msg);
}

struct Stats
{
    double peak = 0.0;
    bool finite = true;
    std::vector<double> segmentRms; // per 0.5 s segment, both channels pooled
    double dcMeanLastSecond = 0.0;
};

using InputFn = std::function<double(long long sampleIndex, int channel)>;

double hashNoise(long long i)
{
    std::uint64_t x = static_cast<std::uint64_t>(i + 1) * 0x9E3779B97F4A7C15ULL;
    x ^= x >> 29;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 32;
    return (static_cast<double>(x % 2000001ULL) / 1000000.0) - 1.0; // [-1, 1]
}

InputFn impulseInput()
{
    return [](long long i, int) { return i == 0 ? 0.5 : 0.0; };
}

InputFn sineInput(double amp)
{
    return [amp](long long i, int ch) {
        const double f = ch == 0 ? 440.0 : 554.0;
        return amp * std::sin(2.0 * 3.141592653589793 * f * static_cast<double>(i) / 44100.0);
    };
}

InputFn mixedInput()
{
    auto sine = sineInput(0.4);
    return [sine](long long i, int ch) {
        double v = sine(i, ch) + 0.3 * hashNoise(i * 2 + ch);
        if (i == 0)
            v += 0.5;
        return v;
    };
}

template <typename Sample>
std::vector<std::vector<double>> render(yoin::Engine<Sample>& engine, const yoin::Params& params,
                                        const InputFn& input, double seconds, int blockSize,
                                        int channels, double sampleRate)
{
    const long long total = static_cast<long long>(seconds * sampleRate);
    std::vector<std::vector<double>> out(static_cast<size_t>(channels),
                                         std::vector<double>(static_cast<size_t>(total), 0.0));
    std::vector<Sample> left(static_cast<size_t>(blockSize));
    std::vector<Sample> right(static_cast<size_t>(blockSize));
    long long done = 0;
    while (done < total)
    {
        const int n = static_cast<int>(std::min<long long>(blockSize, total - done));
        for (int i = 0; i < n; ++i)
        {
            left[static_cast<size_t>(i)] = static_cast<Sample>(input(done + i, 0));
            if (channels > 1)
                right[static_cast<size_t>(i)] = static_cast<Sample>(input(done + i, 1));
        }
        allocationTrapArmed.store(true, std::memory_order_relaxed);
        engine.processBlock(left.data(), channels > 1 ? right.data() : nullptr, n, params);
        allocationTrapArmed.store(false, std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
        {
            out[0][static_cast<size_t>(done + i)] = static_cast<double>(left[static_cast<size_t>(i)]);
            if (channels > 1)
                out[1][static_cast<size_t>(done + i)] = static_cast<double>(right[static_cast<size_t>(i)]);
        }
        done += n;
    }
    return out;
}

Stats analyse(const std::vector<std::vector<double>>& out, double sampleRate)
{
    Stats s;
    const size_t total = out.empty() ? 0 : out[0].size();
    const size_t segLen = static_cast<size_t>(0.5 * sampleRate);
    double lastSecondSum = 0.0;
    long long lastSecondCount = 0;
    for (size_t ch = 0; ch < out.size(); ++ch)
    {
        for (size_t i = 0; i < total; ++i)
        {
            const double v = out[ch][i];
            if (!std::isfinite(v))
            {
                s.finite = false;
                continue;
            }
            s.peak = std::max(s.peak, std::abs(v));
            if (i + static_cast<size_t>(sampleRate) >= total)
            {
                lastSecondSum += v;
                ++lastSecondCount;
            }
        }
    }
    s.dcMeanLastSecond = lastSecondCount > 0 ? lastSecondSum / static_cast<double>(lastSecondCount) : 0.0;
    for (size_t start = 0; start < total; start += segLen)
    {
        double sum = 0.0;
        long long count = 0;
        const size_t end = std::min(total, start + segLen);
        for (size_t ch = 0; ch < out.size(); ++ch)
            for (size_t i = start; i < end; ++i)
            {
                sum += out[ch][i] * out[ch][i];
                ++count;
            }
        s.segmentRms.push_back(count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0);
    }
    return s;
}

double maxDiff(const std::vector<std::vector<double>>& a, const std::vector<std::vector<double>>& b)
{
    double d = 0.0;
    for (size_t ch = 0; ch < a.size() && ch < b.size(); ++ch)
        for (size_t i = 0; i < a[ch].size() && i < b[ch].size(); ++i)
            d = std::max(d, std::abs(a[ch][i] - b[ch][i]));
    return d;
}

void checkBoundedDecaying(const Stats& s, const std::string& label, bool requireSilenceTail)
{
    check(s.finite, label + ": output not finite");
    check(s.peak <= 2.0, label + ": peak " + std::to_string(s.peak) + " exceeds final clamp 2.0");
    if (s.segmentRms.size() >= 2)
    {
        const double firstTail = s.segmentRms[1];
        const double last = s.segmentRms.back();
        // Strict decay, with the degenerate exact-silence case allowed
        // (e.g. wetGain=0 endpoints: both tail segments are exactly 0).
        check(last < firstTail || last < 1.0e-9,
              label + ": tail not decaying (first tail RMS " + std::to_string(firstTail)
                  + ", last " + std::to_string(last) + ")");
        if (requireSilenceTail)
            check(last < 1.0e-4, label + ": tail RMS " + std::to_string(last) + " not decayed to silence (<1e-4)");
    }
}

using EngineD = yoin::Engine<double>;

EngineD makeEngine(double sr, const yoin::Params& p)
{
    EngineD e;
    e.prepare(sr, p);
    return e;
}

void testPrimesAndMorph()
{
    std::printf("[test] prime lengths, morph averaging, RT60 map\n");
    auto isPrime = [](int v) {
        if (v < 2)
            return false;
        for (int d = 2; d * d <= v; ++d)
            if (v % d == 0)
                return false;
        return true;
    };
    std::vector<int> seen;
    for (int prime : EngineD::kBasePrimes)
    {
        check(isPrime(prime), "FDN length " + std::to_string(prime) + " is not prime");
        check(std::find(seen.begin(), seen.end(), prime) == seen.end(),
              "FDN length " + std::to_string(prime) + " duplicated");
        seen.push_back(prime);
    }
    for (int prime : EngineD::kAllpassPrimes)
        check(isPrime(prime), "all-pass length " + std::to_string(prime) + " is not prime");

    const auto neutral = yoin::morphForMask(0);
    check(std::abs(neutral[yoin::kMorphSize] - 1.0) < 1e-12, "neutral morph size != 1");
    check(std::abs(neutral[yoin::kMorphModMul] - 1.0) < 1e-12, "neutral morph modMul != 1");

    const auto jan = yoin::morphForMask(1u << 0);
    check(std::abs(jan[yoin::kMorphSize] - 0.82) < 1e-12, "January morph size mismatch");
    check(std::abs(jan[yoin::kMorphDampHighAdd] - (-0.25)) < 1e-12, "January morph dampHigh mismatch");

    const auto pair = yoin::morphForMask((1u << 7) | (1u << 9)); // Aug + Oct collage
    const auto& aug = yoin::kCardFactors[7];
    const auto& oct = yoin::kCardFactors[9];
    check(std::abs(pair[yoin::kMorphSize] - 0.5 * (aug.sizeMul + oct.sizeMul)) < 1e-12,
          "collage morph is not the mean of active cards");
    check(std::abs(pair[yoin::kMorphErTimeMul] - 0.5 * (aug.erTimeMul + oct.erTimeMul)) < 1e-12,
          "collage ER morph mismatch");

    check(std::abs(yoin::rt60Seconds(0.0, 1.0) - 0.4) < 1e-9, "RT60 at Decay 0% != 0.4 s");
    check(std::abs(yoin::rt60Seconds(1.0, 1.0) - 20.0) < 1e-9, "RT60 at Decay 100% != 20 s");
    check(std::abs(yoin::rt60Seconds(0.55, 1.0) - 0.4 * std::pow(50.0, 0.55)) < 1e-9, "RT60 mid mismatch");
}

void testDefaultsImpulseDecay()
{
    std::printf("[test] defaults: impulse decays to silence, DC ~0, no plateau\n");
    const yoin::Params p;
    auto engine = makeEngine(44100.0, p);
    const auto out = render(engine, p, impulseInput(), 6.0, 512, 2, 44100.0);
    const auto s = analyse(out, 44100.0);
    checkBoundedDecaying(s, "defaults impulse", true);
    check(s.peak > 1.0e-3, "defaults impulse: no audible output peak");
    check(std::abs(s.dcMeanLastSecond) < 1.0e-3,
          "defaults impulse: output DC mean " + std::to_string(s.dcMeanLastSecond) + " >= 1e-3");
}

void testNeutralPoints()
{
    std::printf("[test] exact neutrals: dry-only bit-exact, wet-only alive\n");
    yoin::Params p;
    p.dryGainLin = 1.0;
    p.wetGainLin = 0.0;
    auto engine = makeEngine(44100.0, p);
    const auto in = sineInput(0.5);
    std::vector<std::vector<double>> expected(2, std::vector<double>(44100, 0.0));
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 44100; ++i)
            expected[static_cast<size_t>(ch)][static_cast<size_t>(i)] = in(i, ch);
    const auto out = render(engine, p, in, 1.0, 512, 2, 44100.0);
    check(maxDiff(out, expected) == 0.0, "dry-only neutral is not bit-exact unity");

    yoin::Params wetOnly;
    wetOnly.dryGainLin = 0.0;
    wetOnly.wetGainLin = 1.0;
    auto engine2 = makeEngine(44100.0, wetOnly);
    const auto out2 = render(engine2, wetOnly, impulseInput(), 2.0, 512, 2, 44100.0);
    const auto s2 = analyse(out2, 44100.0);
    check(s2.finite && s2.peak <= 2.0, "wet-only: not finite/bounded");
    // A single impulse's energy is spread over seconds by the tail, so
    // audibility is judged on peak (and a loose RMS floor), not seg0 RMS.
    check(s2.peak > 1.0e-3, "wet-only: no audible wet signal (peak)");
    check(!s2.segmentRms.empty() && s2.segmentRms[0] > 1.0e-4, "wet-only: no audible wet signal (RMS)");
}

void testEndpoints()
{
    std::printf("[test] parameter endpoints + all-min/all-max bounded and decaying\n");
    struct Field
    {
        const char* name;
        void (*set)(yoin::Params&, double);
        double lo;
        double hi;
    };
    const Field fields[] = {
        { "preDelayMs", [](yoin::Params& p, double v) { p.preDelayMs = v; }, 0.0, 200.0 },
        { "earlyGainLin", [](yoin::Params& p, double v) { p.earlyGainLin = v; }, 0.0, 1.0 },
        { "edge01", [](yoin::Params& p, double v) { p.edge01 = v; }, 0.0, 1.0 },
        { "wash01", [](yoin::Params& p, double v) { p.wash01 = v; }, 0.0, 1.0 },
        { "decay01", [](yoin::Params& p, double v) { p.decay01 = v; }, 0.0, 1.0 },
        { "size01", [](yoin::Params& p, double v) { p.size01 = v; }, 0.0, 1.0 },
        { "dampHigh01", [](yoin::Params& p, double v) { p.dampHigh01 = v; }, 0.0, 1.0 },
        { "dampMid01", [](yoin::Params& p, double v) { p.dampMid01 = v; }, 0.0, 1.0 },
        { "dampLow01", [](yoin::Params& p, double v) { p.dampLow01 = v; }, 0.0, 1.0 },
        { "harmonics01", [](yoin::Params& p, double v) { p.harmonics01 = v; }, 0.0, 1.0 },
        { "modDepth01", [](yoin::Params& p, double v) { p.modDepth01 = v; }, 0.0, 1.0 },
        { "modRateHz", [](yoin::Params& p, double v) { p.modRateHz = v; }, 0.05, 8.0 },
        { "dryGainLin", [](yoin::Params& p, double v) { p.dryGainLin = v; }, 0.0, 1.9952623149688795 },
        { "wetGainLin", [](yoin::Params& p, double v) { p.wetGainLin = v; }, 0.0, 1.9952623149688795 },
    };
    const auto noiseBurst = [](long long i, int ch) {
        return i < 11025 ? 0.5 * hashNoise(i * 3 + ch) : 0.0;
    };
    for (const auto& field : fields)
    {
        for (double value : { field.lo, field.hi })
        {
            yoin::Params p;
            field.set(p, value);
            auto engine = makeEngine(44100.0, p);
            const auto out = render(engine, p, noiseBurst, 3.0, 256, 2, 44100.0);
            checkBoundedDecaying(analyse(out, 44100.0),
                                 std::string(field.name) + "=" + std::to_string(value), false);
        }
    }
    for (double which : { 0.0, 1.0 })
    {
        yoin::Params p;
        for (const auto& field : fields)
            field.set(p, which == 0.0 ? field.lo : field.hi);
        auto engine = makeEngine(44100.0, p);
        const auto out = render(engine, p, noiseBurst, 3.0, 256, 2, 44100.0);
        checkBoundedDecaying(analyse(out, 44100.0), which == 0.0 ? "all-min" : "all-max", false);
    }
}

void testCards()
{
    std::printf("[test] every card, all-cards collage, pairs: bounded and decaying\n");
    for (int i = 0; i < 12; ++i)
    {
        yoin::Params p;
        p.cardMask = (1u << static_cast<unsigned>(i));
        auto engine = makeEngine(44100.0, p);
        const auto out = render(engine, p, impulseInput(), 4.0, 512, 2, 44100.0);
        checkBoundedDecaying(analyse(out, 44100.0), "card " + std::to_string(i), false);
    }
    for (std::uint32_t mask : { 0xFFFu, (1u << 9) | (1u << 7), (1u << 0) | (1u << 10) })
    {
        yoin::Params p;
        p.cardMask = mask;
        auto engine = makeEngine(44100.0, p);
        const auto out = render(engine, p, impulseInput(), 4.0, 512, 2, 44100.0);
        checkBoundedDecaying(analyse(out, 44100.0), "collage mask " + std::to_string(mask), false);
    }
}

void testHostile()
{
    std::printf("[test] hostile inputs: huge finite, NaN burst, recovery\n");
    const yoin::Params p;
    const double big = 1.0e30;
    const auto hostile = [big](long long i, int) {
        if (i < 22050)
            return big;
        if (i < 44100)
            return (i % 2 == 0) ? big : -big;
        return 0.4 * std::sin(2.0 * 3.141592653589793 * 440.0 * static_cast<double>(i) / 44100.0);
    };
    auto engine = makeEngine(44100.0, p);
    const auto out = render(engine, p, hostile, 2.0, 512, 2, 44100.0);
    const auto s = analyse(out, 44100.0);
    check(s.finite, "hostile huge input: output not finite");
    check(s.peak <= 2.0, "hostile huge input: peak exceeds 2.0");

    const auto nanBurst = [](long long i, int ch) {
        if (i >= 10000 && i < 10100)
            return std::numeric_limits<double>::quiet_NaN();
        if (i >= 20000 && i < 20010)
            return std::numeric_limits<double>::infinity();
        return 0.4 * std::sin(2.0 * 3.141592653589793 * (ch == 0 ? 440.0 : 660.0)
                              * static_cast<double>(i) / 44100.0);
    };
    auto engine2 = makeEngine(44100.0, p);
    const auto out2 = render(engine2, p, nanBurst, 1.5, 512, 2, 44100.0);
    const auto s2 = analyse(out2, 44100.0);
    check(s2.finite, "NaN/Inf burst: output not finite after sanitiser");
    check(s2.peak <= 2.0, "NaN/Inf burst: peak exceeds 2.0");
    check(s2.segmentRms.size() >= 3 && s2.segmentRms.back() > 1.0e-3,
          "NaN/Inf burst: engine did not recover (silent afterwards)");
}

void testBlockPartition()
{
    std::printf("[test] B1 partition invariance (512 vs 37 vs 1, constant settings)\n");
    yoin::Params p;
    p.cardMask = (1u << 10) | (1u << 7);
    p.modDepth01 = 0.8;
    const auto input = mixedInput();
    auto e1 = makeEngine(44100.0, p);
    const auto a = render(e1, p, input, 1.5, 512, 2, 44100.0);
    auto e2 = makeEngine(44100.0, p);
    const auto b = render(e2, p, input, 1.5, 37, 2, 44100.0);
    auto e3 = makeEngine(44100.0, p);
    const auto c = render(e3, p, input, 1.5, 1, 2, 44100.0);
    const double d1 = maxDiff(a, b);
    const double d2 = maxDiff(a, c);
    check(d1 < 1.0e-6, "B1: 512 vs 37 max diff " + std::to_string(d1) + " >= 1e-6");
    check(d2 < 1.0e-6, "B1: 512 vs 1 max diff " + std::to_string(d2) + " >= 1e-6");
}

void testSampleRates()
{
    std::printf("[test] B2 rates 8000..192000 bounded/decaying; same-instance rate switch\n");
    const yoin::Params p;
    for (double sr : { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        auto engine = makeEngine(sr, p);
        const auto out = render(engine, p, impulseInput(), 3.0, 512, 2, sr);
        checkBoundedDecaying(analyse(out, sr), "rate " + std::to_string(static_cast<int>(sr)), false);
    }

    auto switched = makeEngine(44100.0, p);
    (void) render(switched, p, impulseInput(), 0.5, 512, 2, 44100.0);
    switched.prepare(48000.0, p);
    const auto a = render(switched, p, mixedInput(), 1.0, 512, 2, 48000.0);
    auto fresh = makeEngine(48000.0, p);
    // mixedInput's sine is defined at 44.1 kHz ticks; both renders use
    // the same absolute-sample input function, so they must null.
    const auto b = render(fresh, p, mixedInput(), 1.0, 512, 2, 48000.0);
    check(maxDiff(a, b) < 1.0e-6, "rate switch on same instance does not match fresh instance");
}

void testResetAndZeroBlock()
{
    std::printf("[test] reset-equals-fresh, zero/oversized blocks\n");
    yoin::Params p;
    p.cardMask = 1u << 3;
    auto used = makeEngine(44100.0, p);
    (void) render(used, p, mixedInput(), 0.7, 128, 2, 44100.0);
    used.reset();
    const auto a = render(used, p, mixedInput(), 1.0, 512, 2, 44100.0);
    auto fresh = makeEngine(44100.0, p);
    const auto b = render(fresh, p, mixedInput(), 1.0, 512, 2, 44100.0);
    const double d = maxDiff(a, b);
    check(d <= 1.0e-9, "reset-equals-fresh max diff " + std::to_string(d) + " > 1e-9");

    // Zero-length and oversized blocks must be safe.
    std::vector<double> buf(65536, 0.25);
    allocationTrapArmed.store(true, std::memory_order_relaxed);
    used.processBlock(buf.data(), nullptr, 0, p);
    used.processBlock(buf.data(), nullptr, 65536, p);
    allocationTrapArmed.store(false, std::memory_order_relaxed);
    bool finite = true;
    for (double v : buf)
        finite = finite && std::isfinite(v) && std::abs(v) <= 2.0;
    check(finite, "oversized block: output not finite/bounded");
}

void testParamAudible()
{
    std::printf("[test] every parameter audibly moves the render (no dead knobs)\n");
    struct Field
    {
        const char* name;
        void (*set)(yoin::Params&, double);
        double lo;
        double hi;
        double seconds;
    };
    yoin::Params base;
    base.modDepth01 = 0.8;     // so rate/depth are observable
    base.harmonics01 = 0.0;
    const Field fields[] = {
        { "preDelayMs", [](yoin::Params& p, double v) { p.preDelayMs = v; }, 0.0, 200.0, 1.0 },
        { "earlyGainLin", [](yoin::Params& p, double v) { p.earlyGainLin = v; }, 0.0, 1.0, 1.0 },
        { "edge01", [](yoin::Params& p, double v) { p.edge01 = v; }, 0.0, 1.0, 1.0 },
        { "wash01", [](yoin::Params& p, double v) { p.wash01 = v; }, 0.0, 1.0, 1.0 },
        { "decay01", [](yoin::Params& p, double v) { p.decay01 = v; }, 0.0, 1.0, 2.0 },
        { "size01", [](yoin::Params& p, double v) { p.size01 = v; }, 0.0, 1.0, 1.5 },
        { "dampHigh01", [](yoin::Params& p, double v) { p.dampHigh01 = v; }, 0.0, 1.0, 2.0 },
        { "dampMid01", [](yoin::Params& p, double v) { p.dampMid01 = v; }, 0.0, 1.0, 2.0 },
        { "dampLow01", [](yoin::Params& p, double v) { p.dampLow01 = v; }, 0.0, 1.0, 2.0 },
        { "harmonics01", [](yoin::Params& p, double v) { p.harmonics01 = v; }, 0.0, 1.0, 2.0 },
        { "modDepth01", [](yoin::Params& p, double v) { p.modDepth01 = v; }, 0.0, 1.0, 1.5 },
        { "modRateHz", [](yoin::Params& p, double v) { p.modRateHz = v; }, 0.05, 8.0, 1.5 },
        { "dryGainLin", [](yoin::Params& p, double v) { p.dryGainLin = v; }, 0.0, 1.9952623149688795, 1.0 },
        { "wetGainLin", [](yoin::Params& p, double v) { p.wetGainLin = v; }, 0.0, 1.9952623149688795, 1.0 },
    };
    for (const auto& field : fields)
    {
        yoin::Params lo = base;
        yoin::Params hi = base;
        field.set(lo, field.lo);
        field.set(hi, field.hi);
        auto eLo = makeEngine(44100.0, lo);
        const auto outLo = render(eLo, lo, mixedInput(), field.seconds, 512, 2, 44100.0);
        auto eHi = makeEngine(44100.0, hi);
        const auto outHi = render(eHi, hi, mixedInput(), field.seconds, 512, 2, 44100.0);
        const double d = maxDiff(outLo, outHi);
        check(d > 1.0e-4, std::string(field.name) + " appears dead (max diff " + std::to_string(d) + ")");
    }
    // Card toggle itself must change the sound vs no card.
    yoin::Params noCard = base;
    yoin::Params card = base;
    card.cardMask = 1u << 10;
    auto eA = makeEngine(44100.0, noCard);
    const auto outA = render(eA, noCard, mixedInput(), 2.0, 512, 2, 44100.0);
    auto eB = makeEngine(44100.0, card);
    const auto outB = render(eB, card, mixedInput(), 2.0, 512, 2, 44100.0);
    check(maxDiff(outA, outB) > 1.0e-4, "card morph appears dead (Yanagi vs none)");
}

void testFloatEngine()
{
    std::printf("[test] float engine smoke (defaults + all-max)\n");
    using EngineF = yoin::Engine<float>;
    const yoin::Params p;
    EngineF e;
    e.prepare(44100.0, p);
    const auto out = render(e, p, impulseInput(), 3.0, 512, 2, 44100.0);
    checkBoundedDecaying(analyse(out, 44100.0), "float defaults", false);

    yoin::Params hot;
    hot.decay01 = 1.0; hot.size01 = 1.0; hot.wetGainLin = 1.9952623149688795;
    hot.harmonics01 = 1.0; hot.modDepth01 = 1.0; hot.modRateHz = 8.0; hot.cardMask = 0xFFFu;
    EngineF e2;
    e2.prepare(48000.0, hot);
    const auto burst = [](long long i, int ch) {
        return i < 12000 ? 0.5 * hashNoise(i * 3 + ch) : 0.0;
    };
    const auto out2 = render(e2, hot, burst, 2.0, 512, 2, 48000.0);
    checkBoundedDecaying(analyse(out2, 48000.0), "float all-max-ish", false);
}

void testMono()
{
    std::printf("[test] mono path bounded/decaying\n");
    const yoin::Params p;
    auto engine = makeEngine(44100.0, p);
    const auto out = render(engine, p, impulseInput(), 3.0, 512, 1, 44100.0);
    checkBoundedDecaying(analyse(out, 44100.0), "mono defaults", true);
}

} // namespace

int main()
{
#if defined(__x86_64__) || defined(__i386__)
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
#if defined(__SSE3__)
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif
#endif

    testPrimesAndMorph();
    testDefaultsImpulseDecay();
    testNeutralPoints();
    testEndpoints();
    testCards();
    testHostile();
    testBlockPartition();
    testSampleRates();
    testResetAndZeroBlock();
    testParamAudible();
    testFloatEngine();
    testMono();

    const long allocs = allocationCount.load(std::memory_order_relaxed);
    check(allocs == 0, "allocations during processBlock: " + std::to_string(allocs) + " (must be 0)");

    std::printf("%s (%d failures)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
