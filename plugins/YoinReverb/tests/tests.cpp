// Headless ASan+UBSan suite for YoinReverb (XenoKoi-pattern host, adapted).
//
// Covers, against the pre-registered criteria in ../DESIGN.md §3.4/§7:
// parameter inventory (ranges/defaults/skew centres/text), neutral-point
// exactness, per-section functional effects (measured, not assumed), the
// audio-safety matrix (peak/RMS/DC/decay gates, hostile inputs, automation
// fuzz, corrupt state), block/rate audit bars B1–B4, mono/stereo, float/
// double agreement, reset-equals-fresh, and an allocation trap armed only
// around processBlock after a warm-up block.
//
// Run: TESTS=plugins/YoinReverb/tests/tests.cpp \
//        ./tools/headless-test/build.sh plugins/YoinReverb \
//      && timeout 600s tools/headless-test/build/harness 1
// (suite source stays inside the plugin folder; harness artefacts are the
// gitignored tools/headless-test/build output.)

#include "PluginProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace
{
// Allocation trap: armed only around processBlock in one dedicated test.
std::atomic<bool> trapArmed { false };
std::atomic<long> trapCount { 0 };
} // namespace

void* operator new(std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(size);
    if (p == nullptr)
        throw std::bad_alloc();
    return p;
}

void* operator new[](std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(size);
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
int failures = 0;
int checks = 0;

void check(bool ok, const std::string& msg)
{
    ++checks;
    if (! ok)
    {
        ++failures;
        std::printf("  [FAIL] %s\n", msg.c_str());
    }
}

void checkNear(double actual, double expected, double tol, const std::string& msg)
{
    ++checks;
    if (std::abs(actual - expected) > tol)
    {
        ++failures;
        std::printf("  [FAIL] %s (actual %.9g expected %.9g tol %.3g)\n",
                    msg.c_str(), actual, expected, tol);
    }
}

using Excitation = std::function<std::pair<double, double>(long long, double)>;

struct RenderResult
{
    std::vector<double> ch0;
    std::vector<double> ch1;
    double peak = 0.0;
    bool finite = true;
    double sr = 44100.0;
    int channels = 2;

    double windowRms(double t0, double t1) const
    {
        const long long a = static_cast<long long>(t0 * sr);
        const long long b = static_cast<long long>(t1 * sr);
        double sum = 0.0;
        long long count = 0;
        for (long long i = a; i < b && i < static_cast<long long>(ch0.size()); ++i)
        {
            const double x = ch0[static_cast<size_t>(i)];
            sum += x * x;
            ++count;
            if (channels > 1 && i < static_cast<long long>(ch1.size()))
            {
                const double y = ch1[static_cast<size_t>(i)];
                sum += y * y;
                ++count;
            }
        }
        return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
    }

    double windowMean(double t0, double t1) const
    {
        const long long a = static_cast<long long>(t0 * sr);
        const long long b = static_cast<long long>(t1 * sr);
        double sum = 0.0;
        long long count = 0;
        for (long long i = a; i < b && i < static_cast<long long>(ch0.size()); ++i)
        {
            sum += ch0[static_cast<size_t>(i)];
            ++count;
        }
        return count > 0 ? sum / static_cast<double>(count) : 0.0;
    }

    double windowPeak(double t0, double t1) const
    {
        const long long a = static_cast<long long>(t0 * sr);
        const long long b = static_cast<long long>(t1 * sr);
        double pk = 0.0;
        for (long long i = a; i < b && i < static_cast<long long>(ch0.size()); ++i)
        {
            pk = std::max(pk, std::abs(ch0[static_cast<size_t>(i)]));
            if (channels > 1 && i < static_cast<long long>(ch1.size()))
                pk = std::max(pk, std::abs(ch1[static_cast<size_t>(i)]));
        }
        return pk;
    }

    long long firstAbove(double threshold) const
    {
        for (size_t i = 0; i < ch0.size(); ++i)
        {
            if (std::abs(ch0[i]) > threshold)
                return static_cast<long long>(i);
            if (channels > 1 && i < ch1.size() && std::abs(ch1[i]) > threshold)
                return static_cast<long long>(i);
        }
        return -1;
    }
};

juce::AudioProcessorParameter* findParam(PluginProcessor& proc, const std::string& id)
{
    for (auto* p : proc.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (withId->paramID.toStdString() == id)
                return p;
        }
    }
    return nullptr;
}

void setPhysical(PluginProcessor& proc, const std::string& id, double value)
{
    auto* p = findParam(proc, id);
    if (p == nullptr)
    {
        check(false, "unknown parameter id " + id);
        return;
    }
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p))
    {
        const int idx = juce::jlimit(0, choice->choices.size() - 1, juce::roundToInt(static_cast<float>(value)));
        p->setValueNotifyingHost(static_cast<float>(idx) / static_cast<float>(choice->choices.size() - 1));
        return;
    }
    if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(p))
    {
        const float norm = f->range.convertTo0to1(static_cast<float>(value));
        p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, norm));
        return;
    }
    p->setValueNotifyingHost(static_cast<float>(value));
}

double getPhysical(PluginProcessor& proc, const std::string& id)
{
    auto* p = findParam(proc, id);
    if (p == nullptr)
        return std::numeric_limits<double>::quiet_NaN();
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p))
        return static_cast<double>(choice->getIndex());
    if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(p))
        return static_cast<double>(f->range.convertFrom0to1(p->getValue()));
    return p->getValue();
}

void setAllDefaults(PluginProcessor& proc)
{
    for (auto* p : proc.getParameters())
        p->setValueNotifyingHost(p->getDefaultValue());
}

std::unique_ptr<PluginProcessor> makePreparedProc(double sr, int block, int channels,
                                                  const std::map<std::string, double>& params)
{
    auto proc = std::make_unique<PluginProcessor>();
    auto layout = proc->getBusesLayout();
    const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    layout.getChannelSet(true, 0) = set;
    layout.getChannelSet(false, 0) = set;
    proc->setBusesLayout(layout);
    proc->setRateAndBufferSizeDetails(sr, block);
    for (const auto& kv : params)
        setPhysical(*proc, kv.first, kv.second);
    proc->prepareToPlay(sr, block);
    return proc;
}

template <typename T>
RenderResult renderOnProc(PluginProcessor& proc, double sr, double seconds, int block,
                          int channels, const Excitation& excite)
{
    RenderResult result;
    result.sr = sr;
    result.channels = channels;
    const long long total = static_cast<long long>(std::llround(seconds * sr));
    result.ch0.reserve(static_cast<size_t>(total));
    if (channels > 1)
        result.ch1.reserve(static_cast<size_t>(total));
    juce::MidiBuffer midi;
    for (long long pos = 0; pos < total; pos += block)
    {
        const int n = static_cast<int>(std::min<long long>(block, total - pos));
        juce::AudioBuffer<T> buf(channels, n);
        buf.clear();
        for (int i = 0; i < n; ++i)
        {
            const auto s = excite(pos + i, sr);
            buf.setSample(0, i, static_cast<T>(s.first));
            if (channels > 1)
                buf.setSample(1, i, static_cast<T>(s.second));
        }
        proc.processBlock(buf, midi);
        for (int i = 0; i < n; ++i)
        {
            const double x = static_cast<double>(buf.getSample(0, i));
            if (! std::isfinite(x))
                result.finite = false;
            result.peak = std::max(result.peak, std::abs(x));
            result.ch0.push_back(x);
            if (channels > 1)
            {
                const double y = static_cast<double>(buf.getSample(1, i));
                if (! std::isfinite(y))
                    result.finite = false;
                result.peak = std::max(result.peak, std::abs(y));
                result.ch1.push_back(y);
            }
        }
    }
    return result;
}

template <typename T = float>
RenderResult render(double sr, double seconds, int block, int channels,
                    const std::map<std::string, double>& params, const Excitation& excite)
{
    auto proc = makePreparedProc(sr, block, channels, params);
    return renderOnProc<T>(*proc, sr, seconds, block, channels, excite);
}

// Deterministic stateless noise (same sample sequence at any block size).
double noiseAt(long long index, std::uint64_t seed)
{
    std::uint64_t x = static_cast<std::uint64_t>(index + 1) * 0x9e3779b97f4a7c15ULL + seed;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (static_cast<double>(x >> 11) / 9007199254740992.0) * 2.0 - 1.0;
}

Excitation impulseExc(double amp = 0.9)
{
    return [amp](long long idx, double)
    {
        return idx == 0 ? std::pair<double, double> { amp, amp * 0.9 } : std::pair<double, double> { 0.0, 0.0 };
    };
}

Excitation noiseBurstExc(double seconds, double amp, std::uint64_t seed = 12345)
{
    return [seconds, amp, seed](long long idx, double sr)
    {
        if (idx >= static_cast<long long>(seconds * sr))
            return std::pair<double, double> { 0.0, 0.0 };
        return std::pair<double, double> { amp * noiseAt(idx, seed),
                                           amp * noiseAt(idx, seed + 777) };
    };
}

Excitation sineExc(double freq, double amp)
{
    return [freq, amp](long long idx, double sr)
    {
        const double ph = 2.0 * 3.141592653589793 * freq * static_cast<double>(idx) / sr;
        return std::pair<double, double> { amp * std::sin(ph), amp * std::sin(ph * 1.003 + 0.7) };
    };
}

Excitation dcStepExc(double amp, double seconds)
{
    return [amp, seconds](long long idx, double sr)
    {
        const double v = idx < static_cast<long long>(seconds * sr) ? amp : 0.0;
        return std::pair<double, double> { v, v };
    };
}

double diffRms(const RenderResult& a, const RenderResult& b, double t0, double t1)
{
    const long long s0 = static_cast<long long>(t0 * a.sr);
    const long long s1 = static_cast<long long>(t1 * a.sr);
    double sum = 0.0;
    long long count = 0;
    for (long long i = s0; i < s1 && i < static_cast<long long>(a.ch0.size())
         && i < static_cast<long long>(b.ch0.size()); ++i)
    {
        const double d = a.ch0[static_cast<size_t>(i)] - b.ch0[static_cast<size_t>(i)];
        sum += d * d;
        ++count;
    }
    return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

double hfProxy(const RenderResult& r, double t0, double t1)
{
    const long long s0 = static_cast<long long>(t0 * r.sr) + 1;
    const long long s1 = std::min<long long>(static_cast<long long>(t1 * r.sr),
                                             static_cast<long long>(r.ch0.size()));
    double sum = 0.0;
    long long count = 0;
    for (long long i = s0; i < s1; ++i)
    {
        const double d = r.ch0[static_cast<size_t>(i)] - r.ch0[static_cast<size_t>(i - 1)];
        sum += d * d;
        ++count;
    }
    return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

// Normalised single-frequency power (sine amplitude^2 / 2) via Goertzel.
double goertzelPower(const RenderResult& r, double t0, double t1, double freq)
{
    const long long s0 = static_cast<long long>(t0 * r.sr);
    const long long s1 = std::min<long long>(static_cast<long long>(t1 * r.sr),
                                             static_cast<long long>(r.ch0.size()));
    const double w = 2.0 * 3.141592653589793 * freq / r.sr;
    const double cw = std::cos(w);
    double sPrev = 0.0, sPrev2 = 0.0;
    for (long long i = s0; i < s1; ++i)
    {
        const double s = r.ch0[static_cast<size_t>(i)] + 2.0 * cw * sPrev - sPrev2;
        sPrev2 = sPrev;
        sPrev = s;
    }
    const long long n = std::max<long long>(1, s1 - s0);
    const double mag2 = sPrev * sPrev + sPrev2 * sPrev2 - 2.0 * cw * sPrev * sPrev2;
    const double amp = 2.0 * std::sqrt(std::max(0.0, mag2)) / static_cast<double>(n);
    return 0.5 * amp * amp;
}

void checkBasicSafety(const RenderResult& r, const std::string& what)
{
    check(r.finite, what + ": finite output");
    check(r.peak <= 2.0, what + ": peak <= 2.0 (actual " + std::to_string(r.peak) + ")");
}

// ---------------------------------------------------------------------------
void inventoryTest()
{
    std::printf("inventory\n");
    PluginProcessor proc;
    check(proc.getNumPrograms() == 1, "getNumPrograms == 1");
    check(proc.getProgramName(0) == "Default", "getProgramName == \"Default\"");
    check(proc.supportsDoublePrecisionProcessing(), "supportsDoublePrecisionProcessing");

    struct Expected
    {
        const char* id;
        const char* name;
        double lo, hi, def, centre; // centre < 0 = linear
    };
    const Expected expected[] = {
        { "predelay", "Pre-Delay", 0.0, 200.0, 12.0, 40.0 },
        { "earlylevel", "Early Level", 0.0, 1.0, 0.35, -1.0 },
        { "edge", "Edge", 0.0, 1.0, 0.5, -1.0 },
        { "wash", "Wash", 0.0, 1.0, 0.65, -1.0 },
        { "decay", "Decay", 0.3, 10.0, 2.8, 2.0 },
        { "size", "Size", 50.0, 200.0, 100.0, -1.0 },
        { "damphigh", "Damp High", 0.0, 1.0, 0.45, -1.0 },
        { "dampmid", "Damp Mid", 0.0, 1.0, 0.20, -1.0 },
        { "damplow", "Damp Low", 0.0, 1.0, 0.15, -1.0 },
        { "harmonics", "Harmonics", 0.0, 1.0, 0.15, -1.0 },
        { "moddepth", "Mod Depth", 0.0, 1.0, 0.25, -1.0 },
        { "modrate", "Mod Rate", 0.05, 5.0, 0.35, 0.5 },
        { "dry", "Dry", 0.0, 1.0, 1.0, -1.0 },
        { "wet", "Wet", 0.0, 1.0, 0.80, -1.0 },
    };
    check(proc.getParameters().size() == 15, "exactly 15 parameters");

    int cursor = 0;
    for (auto* p : proc.getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        check(withId != nullptr, "parameter has ID");
        if (withId == nullptr || cursor >= 15)
            continue;
        const std::string id = withId->paramID.toStdString();
        if (cursor < 14)
        {
            const auto& e = expected[cursor];
            check(id == e.id, "parameter order/id at " + std::to_string(cursor) + ": " + id);
            const std::string gotName = p->getName(64).toStdString();
            check(gotName == e.name, "name for " + id + " (got '" + gotName + "')");
            auto* f = dynamic_cast<juce::AudioParameterFloat*>(p);
            check(f != nullptr, "float type for " + id);
            if (f != nullptr)
            {
                checkNear(f->range.start, e.lo, 1e-6, "range start " + id);
                checkNear(f->range.end, e.hi, 1e-6, "range end " + id);
                checkNear(f->range.convertFrom0to1(p->getDefaultValue()), e.def, 0.011, "default " + id);
                if (e.centre > 0.0)
                    checkNear(f->range.convertFrom0to1(0.5f), e.centre, 0.011, "skew centre " + id);
                else
                    checkNear(f->range.convertFrom0to1(0.5f), 0.5 * (e.lo + e.hi), 0.011, "linear midpoint " + id);
                checkNear(f->range.convertFrom0to1(0.0f), e.lo, 1e-6, "endpoint lo " + id);
                checkNear(f->range.convertFrom0to1(1.0f), e.hi, 1e-6, "endpoint hi " + id);
            }
        }
        else
        {
            check(id == "card", "last parameter is card choice");
            auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p);
            check(choice != nullptr, "card is a choice parameter");
            if (choice != nullptr)
            {
                check(choice->choices.size() == 12, "card has 12 choices");
                check(choice->choices[0] == "01 Matsu", "card 0 = 01 Matsu");
                check(choice->choices[7] == "08 Susuki", "card 7 = 08 Susuki");
                check(choice->choices[11] == "12 Kiri", "card 11 = 12 Kiri");
                check(choice->getIndex() == 0, "card default index 0");
            }
        }
        ++cursor;
    }

    // Host text conversion (AGENTS.md §6 units).
    setPhysical(proc, "predelay", 12.0);
    check(findParam(proc, "predelay")->getCurrentValueAsText() == "12.0 ms", "predelay text ms");
    setPhysical(proc, "decay", 2.8);
    check(findParam(proc, "decay")->getCurrentValueAsText() == "2.8 s", "decay text s");
    setPhysical(proc, "wash", 0.65);
    check(findParam(proc, "wash")->getCurrentValueAsText() == "65%", "wash text %");
    setPhysical(proc, "edge", 0.0);
    check(findParam(proc, "edge")->getCurrentValueAsText() == "Edge", "edge text Edge");
    setPhysical(proc, "edge", 1.0);
    check(findParam(proc, "edge")->getCurrentValueAsText() == "Soft", "edge text Soft");
    setPhysical(proc, "size", 100.0);
    check(findParam(proc, "size")->getCurrentValueAsText() == "100%", "size text %");
    setPhysical(proc, "modrate", 0.35);
    check(findParam(proc, "modrate")->getCurrentValueAsText() == "0.35 Hz", "modrate text Hz");
}

// ---------------------------------------------------------------------------
void neutralTests()
{
    std::printf("neutral points\n");
    // Dry=100 %, Wet=0 % must be bit-exact dry passthrough.
    {
        const auto r = render(44100.0, 0.25, 512, 2,
                              { { "dry", 1.0 }, { "wet", 0.0 } }, sineExc(440.0, 0.5));
        double maxDiff = 0.0;
        const double sr = 44100.0;
        for (size_t i = 0; i < r.ch0.size(); ++i)
        {
            const double ph = 2.0 * 3.141592653589793 * 440.0 * static_cast<double>(i) / sr;
            const double expected = static_cast<double>(static_cast<float>(0.5 * std::sin(ph)));
            maxDiff = std::max(maxDiff, std::abs(r.ch0[i] - expected));
        }
        check(maxDiff == 0.0, "dry bit-exact at Wet=0 (maxDiff " + std::to_string(maxDiff) + ")");
    }
    // Dry=0, Wet=0 exact silence.
    {
        const auto r = render(44100.0, 0.25, 512, 2,
                              { { "dry", 0.0 }, { "wet", 0.0 } }, sineExc(440.0, 0.5));
        check(r.peak == 0.0, "exact silence at Dry=0 Wet=0");
    }
    // Early path: with Early=0 the wet output is exactly silent before the
    // shortest FDN line returns (~28 ms); with Early=100 it is alive early.
    const std::map<std::string, double> earlyBase {
        { "dry", 0.0 }, { "wet", 1.0 }, { "predelay", 0.0 }, { "wash", 0.0 },
        { "size", 100.0 }, { "edge", 0.0 }, { "card", 3.0 }
    };
    {
        auto params = earlyBase;
        params["earlylevel"] = 0.0;
        const auto r = render(44100.0, 0.5, 512, 2, params, impulseExc());
        checkBasicSafety(r, "early-off impulse");
        check(r.windowRms(0.0, 0.025) == 0.0, "no wet output before first FDN return at Early=0");
    }
    {
        auto params = earlyBase;
        params["earlylevel"] = 1.0;
        const auto r = render(44100.0, 0.5, 512, 2, params, impulseExc());
        checkBasicSafety(r, "early-on impulse");
        check(r.windowPeak(0.002, 0.025) > 0.05, "early reflections alive in 2–25 ms window");
    }
}

// ---------------------------------------------------------------------------
void effectTests()
{
    std::printf("functional effects\n");
    const double sr = 44100.0;

    // Pre-delay shifts wet onset by the requested amount.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 0.0 }, { "wash", 0.0 },
            { "size", 100.0 }, { "card", 2.0 }
        };
        auto p0 = base; p0["predelay"] = 0.0;
        auto p50 = base; p50["predelay"] = 50.0;
        const auto r0 = render(sr, 0.5, 512, 2, p0, impulseExc());
        const auto r50 = render(sr, 0.5, 512, 2, p50, impulseExc());
        const long long a = r0.firstAbove(0.005);
        const long long b = r50.firstAbove(0.005);
        check(a > 0 && b > a, "predelay onset found");
        const double shiftMs = static_cast<double>(b - a) / sr * 1000.0;
        checkNear(shiftMs, 50.0, 4.0, "predelay onset shift ~50 ms");
    }

    // Decay: long RT sustains the tail, short RT does not.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 0.0 }, { "wash", 0.5 }, { "card", 2.0 }
        };
        auto fast = base; fast["decay"] = 0.5;
        auto slow = base; slow["decay"] = 8.0;
        const auto rf = render(sr, 3.5, 512, 2, fast, impulseExc());
        const auto rs = render(sr, 3.5, 512, 2, slow, impulseExc());
        checkBasicSafety(rf, "decay fast");
        checkBasicSafety(rs, "decay slow");
        check(rs.windowRms(2.5, 3.0) > 10.0 * rf.windowRms(2.5, 3.0),
              "slow decay tail >> fast decay tail at 2.5–3 s");
        check(rf.windowRms(2.5, 3.0) < 0.003, "fast decay tail below -50 dBFS at 2.5–3 s");
    }

    // Wash changes the tail (diffusion is really in the path). Dense noise
    // excitation is used for RMS criteria: a single impulse stays sparse in
    // a 16-line tank, so window RMS would understate real wet energy.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 0.3 }, { "card", 2.0 }
        };
        auto w0 = base; w0["wash"] = 0.0;
        auto w100 = base; w100["wash"] = 1.0;
        const auto r0 = render(sr, 2.0, 512, 2, w0, noiseBurstExc(0.5, 0.8));
        const auto r100 = render(sr, 2.0, 512, 2, w100, noiseBurstExc(0.5, 0.8));
        checkBasicSafety(r0, "wash 0");
        checkBasicSafety(r100, "wash 100");
        const double ref = r0.windowRms(0.1, 2.0);
        const double d = diffRms(r0, r100, 0.1, 2.0);
        std::printf("  [info] wash tails rms %.5f diff %.5f wet-steady check\n", ref, d);
        check(d > 0.1 * ref, "wash 0 vs 100 tails differ audibly");
        check(ref > 0.01, "dense wet tail level healthy (rms > 0.01)");
    }

    // Size scales early onset time.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 1.0 }, { "predelay", 0.0 },
            { "wash", 0.0 }, { "edge", 0.0 }, { "card", 2.0 }
        };
        auto small = base; small["size"] = 50.0;
        auto large = base; large["size"] = 200.0;
        const auto rs = render(sr, 0.5, 512, 2, small, impulseExc());
        const auto rl = render(sr, 0.5, 512, 2, large, impulseExc());
        const long long a = rs.firstAbove(0.005);
        const long long b = rl.firstAbove(0.005);
        check(a > 0 && b > a, "size onset found");
        const double ratio = static_cast<double>(b) / static_cast<double>(a);
        check(ratio > 2.5 && ratio < 5.5, "size 50->200 onset ratio ~4 (actual " + std::to_string(ratio) + ")");
    }

    // Edge darkens early reflections (HF proxy of the early window drops).
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 1.0 }, { "predelay", 0.0 },
            { "wash", 0.0 }, { "card", 2.0 }
        };
        auto hard = base; hard["edge"] = 0.0;
        auto soft = base; soft["edge"] = 1.0;
        const auto rh = render(sr, 0.6, 512, 2, hard, impulseExc());
        const auto rsoft = render(sr, 0.6, 512, 2, soft, impulseExc());
        check(hfProxy(rsoft, 0.003, 0.05) < 0.7 * hfProxy(rh, 0.003, 0.05),
              "edge Soft reduces early HF vs Edge hard");
    }

    // Damping High: HF content of the tail drops.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "card", 2.0 }
        };
        auto open = base; open["damphigh"] = 0.0;
        auto damped = base; damped["damphigh"] = 1.0;
        const auto ro = render(sr, 1.5, 512, 2, open, noiseBurstExc(0.3, 0.8));
        const auto rd = render(sr, 1.5, 512, 2, damped, noiseBurstExc(0.3, 0.8));
        checkBasicSafety(ro, "damp high open");
        checkBasicSafety(rd, "damp high max");
        check(hfProxy(rd, 0.7, 1.2) < 0.6 * hfProxy(ro, 0.7, 1.2),
              "damp high 100 reduces tail HF");
    }

    // Damping Low: 55 Hz tail level drops.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "card", 2.0 }
        };
        auto open = base; open["damplow"] = 0.0;
        auto damped = base; damped["damplow"] = 1.0;
        auto exc = [](long long idx, double srate)
        {
            const double v = idx < static_cast<long long>(0.5 * srate)
                ? 0.8 * std::sin(2.0 * 3.141592653589793 * 55.0 * static_cast<double>(idx) / srate)
                : 0.0;
            return std::pair<double, double> { v, v };
        };
        const auto ro = render(sr, 1.6, 512, 2, open, exc);
        const auto rd = render(sr, 1.6, 512, 2, damped, exc);
        check(rd.windowRms(0.9, 1.4) < 0.75 * ro.windowRms(0.9, 1.4),
              "damp low 100 trims LF tail");
    }

    // Damping Mid: 400 Hz tail level drops.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "card", 2.0 }
        };
        auto open = base; open["dampmid"] = 0.0;
        auto damped = base; damped["dampmid"] = 1.0;
        auto exc = [](long long idx, double srate)
        {
            const double v = idx < static_cast<long long>(0.5 * srate)
                ? 0.8 * std::sin(2.0 * 3.141592653589793 * 400.0 * static_cast<double>(idx) / srate)
                : 0.0;
            return std::pair<double, double> { v, v };
        };
        const auto ro = render(sr, 1.6, 512, 2, open, exc);
        const auto rd = render(sr, 1.6, 512, 2, damped, exc);
        check(rd.windowRms(0.9, 1.4) < 0.8 * ro.windowRms(0.9, 1.4),
              "damp mid 100 cuts 400 Hz tail");
    }

    // Harmonics: driven soft-clip compresses a loud dense tail and
    // generates harmonics (3rd-harmonic probe asserted below).
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "card", 2.0 }, { "decay", 3.0 }
        };
        auto clean = base; clean["harmonics"] = 0.0;
        auto driven = base; driven["harmonics"] = 1.0;
        const auto rc = render(sr, 2.0, 512, 2, clean, noiseBurstExc(0.5, 0.95));
        const auto rk = render(sr, 2.0, 512, 2, driven, noiseBurstExc(0.5, 0.95));
        auto crest = [](const RenderResult& r, double t0, double t1)
        {
            const double rms = r.windowRms(t0, t1);
            return rms > 0.0 ? r.windowPeak(t0, t1) / rms : 0.0;
        };
        const double crestClean = crest(rc, 0.6, 1.8);
        const double crestDriven = crest(rk, 0.6, 1.8);
        std::printf("  [info] harmonics crest clean %.3f driven %.3f tail rms %.5f/%.5f\n",
                    crestClean, crestDriven, rc.windowRms(0.6, 1.8), rk.windowRms(0.6, 1.8));
        // The gain-normalised loop saturator compresses loud circulating
        // energy: driven tail level must drop vs clean at equal drive.
        // (Window crest of the summed modal field is not asserted: sparse
        // modal peaks dominate it regardless of loop saturation.)
        check(rk.windowRms(0.6, 1.8) < 0.85 * rc.windowRms(0.6, 1.8),
              "harmonics 100 compresses loud tail level vs 0");
        const double ref = rc.windowRms(0.6, 1.8);
        check(diffRms(rc, rk, 0.6, 1.8) > 0.1 * ref, "harmonics changes the tail");

        const auto sc = render(sr, 1.0, 512, 2, clean, sineExc(200.0, 0.9));
        const auto sk = render(sr, 1.0, 512, 2, driven, sineExc(200.0, 0.9));
        const double ratioClean = goertzelPower(sc, 0.5, 1.0, 600.0)
            / std::max(1e-30, goertzelPower(sc, 0.5, 1.0, 200.0));
        const double ratioDriven = goertzelPower(sk, 0.5, 1.0, 600.0)
            / std::max(1e-30, goertzelPower(sk, 0.5, 1.0, 200.0));
        std::printf("  [info] 600/200 Hz power ratio clean %.6f driven %.6f\n",
                    ratioClean, ratioDriven);
        check(ratioDriven > 2.0 * ratioClean, "harmonics 100 raises 3rd harmonic ratio");
    }

    // Modulation depth and rate both change the tail.
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "card", 2.0 }, { "decay", 3.0 }
        };
        auto still = base; still["moddepth"] = 0.0;
        auto moving = base; moving["moddepth"] = 1.0;
        moving["modrate"] = 2.0;
        const auto r0 = render(sr, 2.0, 512, 2, still, noiseBurstExc(0.5, 0.8));
        const auto r1 = render(sr, 2.0, 512, 2, moving, noiseBurstExc(0.5, 0.8));
        check(diffRms(r0, r1, 0.6, 2.0) > 0.1 * r0.windowRms(0.6, 2.0),
              "mod depth 0 vs 100 tails differ");

        auto slow = base; slow["modrate"] = 0.05; slow["moddepth"] = 1.0;
        auto fast = base; fast["modrate"] = 5.0; fast["moddepth"] = 1.0;
        const auto rs = render(sr, 2.0, 512, 2, slow, noiseBurstExc(0.5, 0.8));
        const auto rf = render(sr, 2.0, 512, 2, fast, noiseBurstExc(0.5, 0.8));
        check(diffRms(rs, rf, 0.6, 2.0) > 0.1 * rs.windowRms(0.6, 2.0),
              "mod rate slow vs fast tails differ");
    }

    // Cards: every card alive, bounded, and pairwise distinct; January vs
    // November differ in HF tail character per the brief. Dense noise
    // excitation makes window RMS meaningful (see wash note above).
    {
        const std::map<std::string, double> base {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 0.5 }, { "wash", 0.5 },
            { "decay", 2.8 }, { "size", 100.0 }
        };
        std::vector<RenderResult> renders;
        for (int card = 0; card < 12; ++card)
        {
            auto params = base;
            params["card"] = static_cast<double>(card);
            auto r = render(sr, 2.0, 512, 2, params, noiseBurstExc(0.5, 0.8));
            checkBasicSafety(r, "card " + std::to_string(card));
            const double rms = r.windowRms(0.6, 1.9);
            std::printf("  [info] card %d tail rms %.5f peak %.4f\n", card, rms, r.peak);
            check(rms > 0.005, "card " + std::to_string(card) + " alive");
            renders.push_back(std::move(r));
        }
        for (int card = 0; card < 11; ++card)
        {
            const double d = diffRms(renders[static_cast<size_t>(card)],
                                     renders[static_cast<size_t>(card + 1)], 0.6, 1.9);
            const double ref = 0.5 * (renders[static_cast<size_t>(card)].windowRms(0.6, 1.9)
                + renders[static_cast<size_t>(card + 1)].windowRms(0.6, 1.9));
            check(d > 0.05 * ref, "adjacent cards " + std::to_string(card) + "/" +
                  std::to_string(card + 1) + " differ (rel diff " +
                  std::to_string(ref > 0.0 ? d / ref : 0.0) + ")");
        }
        check(hfProxy(renders[10], 0.6, 1.5) < hfProxy(renders[0], 0.6, 1.5),
              "Yanagi tail darker than Matsu tail");
    }

    // Dry/Wet levels: Wet=0 silent wet path already covered; Dry scales dry.
    {
        const auto silent = render(sr, 0.5, 512, 2, { { "dry", 0.0 }, { "wet", 0.0 } },
                                   sineExc(220.0, 0.8));
        check(silent.peak == 0.0, "dry 0 wet 0 silence (effect test)");
        const auto halfDry = render(sr, 0.5, 512, 2, { { "dry", 0.5 }, { "wet", 0.0 } },
                                    sineExc(220.0, 0.8));
        checkNear(halfDry.ch0[1000], 0.4 * std::sin(2.0 * 3.141592653589793 * 220.0 * 1000.0 / sr),
                  1e-6, "dry 50% scales sample");
    }
}

// ---------------------------------------------------------------------------
void safetyMatrix()
{
    std::printf("safety matrix\n");
    const double sr = 44100.0;

    const std::map<std::string, double> defaults;
    const std::map<std::string, double> maxWet {
        { "predelay", 200.0 }, { "earlylevel", 1.0 }, { "edge", 0.0 }, { "wash", 1.0 },
        { "decay", 10.0 }, { "size", 200.0 }, { "damphigh", 0.0 }, { "dampmid", 0.0 },
        { "damplow", 0.0 }, { "harmonics", 1.0 }, { "moddepth", 1.0 }, { "modrate", 5.0 },
        { "dry", 1.0 }, { "wet", 1.0 }, { "card", 11.0 }
    };
    const std::map<std::string, double> maxDamped {
        { "predelay", 0.0 }, { "earlylevel", 1.0 }, { "edge", 1.0 }, { "wash", 1.0 },
        { "decay", 10.0 }, { "size", 200.0 }, { "damphigh", 1.0 }, { "dampmid", 1.0 },
        { "damplow", 1.0 }, { "harmonics", 1.0 }, { "moddepth", 1.0 }, { "modrate", 5.0 },
        { "dry", 1.0 }, { "wet", 1.0 }, { "card", 10.0 }
    };
    const std::map<std::string, double> minAll {
        { "predelay", 0.0 }, { "earlylevel", 0.0 }, { "edge", 0.0 }, { "wash", 0.0 },
        { "decay", 0.3 }, { "size", 50.0 }, { "damphigh", 0.0 }, { "dampmid", 0.0 },
        { "damplow", 0.0 }, { "harmonics", 0.0 }, { "moddepth", 0.0 }, { "modrate", 0.05 },
        { "dry", 0.0 }, { "wet", 1.0 }, { "card", 0.0 }
    };

    const std::vector<std::pair<std::string, std::map<std::string, double>>> combos {
        { "defaults", defaults }, { "maxWet", maxWet },
        { "maxDamped", maxDamped }, { "minAll", minAll }
    };

    for (const auto& combo : combos)
    {
        const std::string name = combo.first;
        {
            const auto r = render(sr, 2.0, 512, 2, combo.second, impulseExc());
            checkBasicSafety(r, name + " impulse");
            check(r.windowRms(1.2, 1.8) <= r.windowRms(0.4, 1.0) * 1.05 + 1e-9,
                  name + " impulse tail not growing");
        }
        {
            const auto r = render(sr, 2.5, 512, 2, combo.second, noiseBurstExc(0.5, 0.9));
            checkBasicSafety(r, name + " noise");
            check(r.windowRms(1.8, 2.4) <= r.windowRms(0.8, 1.4) * 1.05 + 1e-9,
                  name + " noise tail not growing");
            check(std::abs(r.windowMean(1.8, 2.4)) < 1e-3, name + " noise tail DC ~ 0");
        }
        {
            const auto r = render(sr, 2.0, 512, 2, combo.second, dcStepExc(0.5, 0.1));
            checkBasicSafety(r, name + " dcstep");
            check(std::abs(r.windowMean(1.2, 2.0)) < 1e-3, name + " dcstep tail DC ~ 0");
        }
    }

    // Long decay gate at maximum settings (pre-registered in DESIGN.md §3.4):
    // a 14 s render must decay to silence, never sustain or grow.
    {
        const auto r = render(sr, 14.0, 512, 2, maxWet, impulseExc());
        checkBasicSafety(r, "long decay maxWet");
        check(r.windowRms(13.0, 14.0) < 0.001,
              "long decay final window < -60 dBFS (actual " +
              std::to_string(r.windowRms(13.0, 14.0)) + ")");
        check(r.windowRms(12.0, 13.0) < r.windowRms(6.0, 7.0), "long decay still falling late");
        check(r.windowRms(6.0, 7.0) < r.windowRms(1.0, 2.0), "long decay falling mid");
        check(std::abs(r.windowMean(10.0, 14.0)) < 1e-3, "long decay DC ~ 0");
        // No autonomous narrowband sustain: subsonic/ultrasonic probes in the
        // tail must be negligible relative to total tail power.
        const double total = r.windowRms(8.0, 12.0);
        const double sub = goertzelPower(r, 8.0, 12.0, 10.0);
        const double ultra = goertzelPower(r, 8.0, 12.0, 19000.0);
        const double totalPower = std::max(1e-30, total * total);
        check(sub / totalPower < 1e-3, "no subsonic emphasis in tail");
        check(ultra / totalPower < 1e-2, "no ultrasonic emphasis in tail");
    }

    // Hostile inputs: +/-10 FS sine, NaN/Inf samples, huge finite values.
    {
        Excitation hostile = [](long long idx, double srate)
        {
            if (idx % 997 == 0)
                return std::pair<double, double> { std::numeric_limits<double>::quiet_NaN(),
                                                   std::numeric_limits<double>::infinity() };
            const double ph = 2.0 * 3.141592653589793 * 330.0 * static_cast<double>(idx) / srate;
            return std::pair<double, double> { 10.0 * std::sin(ph), -10.0 * std::sin(ph) };
        };
        const auto r = render(sr, 1.5, 512, 2, maxWet, hostile);
        checkBasicSafety(r, "hostile maxWet");
        const auto r2 = render(sr, 1.5, 512, 2, defaults, hostile);
        checkBasicSafety(r2, "hostile defaults");
    }

    // Sine concentrations across the band at maximum settings.
    for (double freq : { 30.0, 100.0, 400.0, 1000.0, 6000.0, 15000.0 })
    {
        auto exc = [freq](long long idx, double srate)
        {
            const double v = idx < static_cast<long long>(0.5 * srate)
                ? 0.9 * std::sin(2.0 * 3.141592653589793 * freq * static_cast<double>(idx) / srate)
                : 0.0;
            return std::pair<double, double> { v, v };
        };
        const auto r = render(sr, 2.0, 512, 2, maxWet, exc);
        checkBasicSafety(r, "sine " + std::to_string(freq) + " maxWet");
        check(r.windowRms(1.5, 2.0) <= r.windowRms(0.7, 1.2) * 1.05 + 1e-9,
              "sine tail not growing at " + std::to_string(freq));
    }
}

// ---------------------------------------------------------------------------
void invarianceTests()
{
    std::printf("invariance (B1/B2/B4, reset, mono, double, allocation)\n");
    const double sr = 44100.0;
    const std::map<std::string, double> params {
        { "dry", 0.5 }, { "wet", 1.0 }, { "wash", 0.8 }, { "card", 5.0 },
        { "moddepth", 0.7 }, { "modrate", 0.9 }, { "decay", 3.5 }
    };

    // B1 partition invariance vs the 512 render.
    {
        const auto ref = render(sr, 1.0, 512, 2, params, noiseBurstExc(0.4, 0.8, 999));
        checkBasicSafety(ref, "partition ref");
        for (int block : { 32, 64, 1024, 4096 })
        {
            const auto r = render(sr, 1.0, block, 2, params, noiseBurstExc(0.4, 0.8, 999));
            double maxDiff = 0.0;
            for (size_t i = 0; i < r.ch0.size() && i < ref.ch0.size(); ++i)
                maxDiff = std::max(maxDiff, std::abs(r.ch0[i] - ref.ch0[i]));
            check(maxDiff < 1e-5, "B1 block " + std::to_string(block) +
                  " nulls vs 512 (maxDiff " + std::to_string(maxDiff) + ")");
        }
    }

    // B2/B3 rate behaviour: physical onset time and tail energy agree.
    {
        double refOnsetMs = -1.0;
        const std::map<std::string, double> rateParams {
            { "dry", 0.0 }, { "wet", 1.0 }, { "earlylevel", 1.0 }, { "wash", 0.8 },
            { "predelay", 0.0 }, { "edge", 0.0 }, { "card", 2.0 }, { "decay", 2.8 }
        };
        for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            const auto r = render(rate, 1.5, 512, 2, rateParams, noiseBurstExc(0.3, 0.85));
            checkBasicSafety(r, "rate " + std::to_string(rate));
            const auto onsetRender = render(rate, 0.5, 512, 2, rateParams, impulseExc());
            const long long onset = onsetRender.firstAbove(0.005);
            check(onset > 0, "rate onset found at " + std::to_string(rate));
            const double onsetMs = static_cast<double>(onset) / rate * 1000.0;
            if (refOnsetMs < 0.0)
                refOnsetMs = onsetMs;
            check(std::abs(onsetMs - refOnsetMs) < 0.25 * refOnsetMs + 1.0,
                  "B2 onset time agrees at " + std::to_string(rate));
            check(r.windowRms(0.5, 1.0) > 0.001, "B2 tail alive at " + std::to_string(rate));
        }
    }

    // B4: zero-length and oversized blocks.
    {
        auto proc = makePreparedProc(sr, 512, 2, params);
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> empty(2, 0);
        proc->processBlock(empty, midi);
        check(true, "zero-length block processed without crash");

        juce::AudioBuffer<float> big(2, 8192);
        big.clear();
        for (int i = 0; i < 8192; ++i)
        {
            big.setSample(0, i, 0.5f * std::sin(0.05f * static_cast<float>(i)));
            big.setSample(1, i, 0.5f * std::cos(0.04f * static_cast<float>(i)));
        }
        proc->processBlock(big, midi);
        double pk = 0.0;
        bool finite = true;
        for (int i = 0; i < 8192; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                const float v = big.getSample(ch, i);
                finite = finite && std::isfinite(v);
                pk = std::max(pk, static_cast<double>(std::abs(v)));
            }
        }
        check(finite && pk <= 2.0, "oversized block bounded and finite");
    }

    // Mono support.
    {
        const auto r = render(sr, 1.5, 512, 1, params, noiseBurstExc(0.5, 0.8));
        checkBasicSafety(r, "mono noise");
        check(r.windowRms(0.6, 1.4) > 0.005, "mono wet alive");
    }

    // Float vs double agreement.
    {
        const auto rf = render<float>(sr, 1.0, 512, 2, params, impulseExc());
        const auto rd = render<double>(sr, 1.0, 512, 2, params, impulseExc());
        double maxDiff = 0.0;
        for (size_t i = 0; i < rf.ch0.size(); ++i)
            maxDiff = std::max(maxDiff, std::abs(rf.ch0[i] - rd.ch0[i]));
        check(rd.finite && rd.peak <= 2.0, "double path bounded");
        check(maxDiff < 0.01, "float/double renders agree (maxDiff " + std::to_string(maxDiff) + ")");
    }

    // Reset-equals-fresh: re-prepare returns the engine to fresh state.
    {
        auto procA = makePreparedProc(sr, 512, 2, params);
        (void) renderOnProc<float>(*procA, sr, 0.3, 512, 2, noiseBurstExc(0.3, 0.9, 42));
        procA->setRateAndBufferSizeDetails(sr, 512);
        procA->prepareToPlay(sr, 512);
        const auto a = renderOnProc<float>(*procA, sr, 1.0, 512, 2, impulseExc());

        auto procB = makePreparedProc(sr, 512, 2, params);
        const auto b = renderOnProc<float>(*procB, sr, 1.0, 512, 2, impulseExc());
        double maxDiff = 0.0;
        for (size_t i = 0; i < a.ch0.size(); ++i)
            maxDiff = std::max(maxDiff, std::abs(a.ch0[i] - b.ch0[i]));
        check(maxDiff == 0.0, "reset-equals-fresh bit-exact (maxDiff " + std::to_string(maxDiff) + ")");
    }

    // Allocation trap around processBlock (after one warm-up block).
    {
        auto proc = makePreparedProc(sr, 512, 2, params);
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> warm(2, 512);
        warm.clear();
        proc->processBlock(warm, midi);

        // Preallocated buffer; armed only around the calls themselves.
        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        trapCount.store(0, std::memory_order_relaxed);
        trapArmed.store(true, std::memory_order_relaxed);
        for (int blk = 0; blk < 20; ++blk)
            proc->processBlock(buf, midi);
        trapArmed.store(false, std::memory_order_relaxed);
        check(trapCount.load(std::memory_order_relaxed) == 0,
              "no allocations inside processBlock (count " +
              std::to_string(trapCount.load(std::memory_order_relaxed)) + ")");
    }
}

// ---------------------------------------------------------------------------
void stateTests()
{
    std::printf("state\n");
    const double sr = 44100.0;
    auto proc = makePreparedProc(sr, 512, 2, {});

    const std::map<std::string, double> custom {
        { "predelay", 37.5 }, { "earlylevel", 0.61 }, { "edge", 0.23 }, { "wash", 0.44 },
        { "decay", 4.2 }, { "size", 137.0 }, { "damphigh", 0.71 }, { "dampmid", 0.33 },
        { "damplow", 0.52 }, { "harmonics", 0.66 }, { "moddepth", 0.48 }, { "modrate", 1.7 },
        { "dry", 0.72 }, { "wet", 0.91 }, { "card", 9.0 }
    };
    for (const auto& kv : custom)
        setPhysical(*proc, kv.first, kv.second);
    juce::MemoryBlock saved;
    proc->getStateInformation(saved);

    proc->setRateAndBufferSizeDetails(sr, 512);
    proc->prepareToPlay(sr, 512);
    const auto before = renderOnProc<float>(*proc, sr, 1.0, 512, 2, impulseExc());

    setAllDefaults(*proc);
    proc->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    for (const auto& kv : custom)
    {
        const double got = getPhysical(*proc, kv.first);
        const double tol = kv.first == "decay" ? 0.02 : (kv.first == "predelay" ? 0.2 : 0.01);
        checkNear(got, kv.second, tol, "state round-trip " + kv.first);
    }

    proc->setRateAndBufferSizeDetails(sr, 512);
    proc->prepareToPlay(sr, 512);
    const auto after = renderOnProc<float>(*proc, sr, 1.0, 512, 2, impulseExc());
    double maxDiff = 0.0;
    for (size_t i = 0; i < before.ch0.size(); ++i)
        maxDiff = std::max(maxDiff, std::abs(before.ch0[i] - after.ch0[i]));
    check(maxDiff == 0.0, "state round-trip re-render bit-exact");

    // Corrupt state: garbage bytes, wrong root tag, out-of-range values.
    const char garbage[] = "not xml at all \x01\x02\x03";
    proc->setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
    const char wrongTag[] = "<othertag predelay=\"0.5\"/>";
    proc->setStateInformation(wrongTag, static_cast<int>(sizeof(wrongTag) - 1));
    const char outOfRange[] = "<yoinreverb predelay=\"9999\" decay=\"-42\" wash=\"57\" card=\"3\"/>";
    proc->setStateInformation(outOfRange, static_cast<int>(sizeof(outOfRange) - 1));
    check(getPhysical(*proc, "predelay") <= 200.0, "corrupt predelay clamped to range");
    check(getPhysical(*proc, "decay") >= 0.3, "corrupt decay clamped to range");

    proc->setRateAndBufferSizeDetails(sr, 512);
    proc->prepareToPlay(sr, 512);
    const auto afterCorrupt = renderOnProc<float>(*proc, sr, 0.5, 512, 2, impulseExc());
    checkBasicSafety(afterCorrupt, "render after corrupt state");
}

// ---------------------------------------------------------------------------
void fuzzTest(int rounds)
{
    std::printf("automation fuzz x%d\n", rounds);
    const double sr = 44100.0;
    auto proc = makePreparedProc(sr, 64, 2, { { "wet", 1.0 } });
    juce::MidiBuffer midi;
    std::mt19937 rng { 0xC0FFEEu };

    for (int round = 0; round < rounds; ++round)
    {
        for (int blk = 0; blk < 300; ++blk)
        {
            for (auto* p : proc->getParameters())
            {
                const float v = std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
                p->setValueNotifyingHost(v);
            }
            juce::AudioBuffer<float> buf(2, 64);
            for (int i = 0; i < 64; ++i)
            {
                const long long idx = static_cast<long long>(blk * 64 + i);
                buf.setSample(0, i, static_cast<float>(0.8 * noiseAt(idx, 555)));
                buf.setSample(1, i, static_cast<float>(0.8 * noiseAt(idx, 556)));
            }
            proc->processBlock(buf, midi);
            double pk = 0.0;
            bool finite = true;
            for (int i = 0; i < 64; ++i)
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float v = buf.getSample(ch, i);
                    finite = finite && std::isfinite(v);
                    pk = std::max(pk, static_cast<double>(std::abs(v)));
                }
            if (! finite || pk > 2.0)
            {
                check(false, "fuzz round produced unbounded/non-finite output");
                return;
            }
        }
        // Silence must decay (no autonomous sustain after random automation).
        const auto tail = renderOnProc<float>(*proc, sr, 7.0, 512, 2,
                                              [](long long, double) { return std::pair<double, double> { 0.0, 0.0 }; });
        checkBasicSafety(tail, "fuzz silence tail");
        check(tail.windowRms(6.0, 7.0) < tail.windowRms(1.0, 2.0),
              "fuzz tail decays in silence");
        check(tail.windowRms(6.0, 7.0) < 0.01, "fuzz tail near silence after 7 s");
    }
}

} // namespace

int main(int argc, char* argv[])
{
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;

    inventoryTest();
    neutralTests();
    effectTests();
    safetyMatrix();
    invarianceTests();
    stateTests();
    fuzzTest(rounds);

    std::printf("checks: %d, failures: %d -> %s\n", checks, failures,
                failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
