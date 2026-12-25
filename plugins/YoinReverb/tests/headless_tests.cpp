// Headless test harness for the YoinReverb plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, sample
// rate / block size churn, double precision, hostile input. Every phase
// asserts finite, bounded output (AGENTS.md §7: never above the ±2.0
// guard), plus the specific behaviours and the pre-registered thresholds
// recorded in DESIGN.md (parameter record, decay gate, DC, partition
// invariance, reset-equals-fresh).

#include "PluginProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <set>
#include <string>
#include <vector>

// Allocation trap (docs/realtime-safety-rules.md): counts heap allocations
// while armed; the processBlock test arms it around the callback only.
namespace
{
std::atomic<bool> trapArmed { false };
std::atomic<long> trapCount { 0 };
}

void* operator new(std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size))
        return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size))
        return p;
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace
{
int failures = 0;
int checks = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void check(bool condition, const std::string& message)
{
    ++checks;
    if (!condition)
        fail(message);
}

bool near(double a, double b, double tolerance)
{
    return std::abs(a - b) <= tolerance;
}

enum class InputMode { Sine, Silence, Impulse, Dc, Noise, Hostile };

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int preparedBlock = 512;
    double phaseL = 0.0;
    double phaseR = 0.0;
    std::uint64_t sampleIndex = 0;
    std::mt19937 rng { 0x5EEDu };
    juce::MidiBuffer midi;

    int impulseAt = -1;
    double dcValue = 0.5;
    double peak = 0.0;
    bool finite = true;

    std::map<std::string, juce::AudioParameterFloat*> byId;

    void indexParams()
    {
        byId.clear();
        for (auto* p : proc.getParameters())
        {
            if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(p))
                byId[floatParam->paramID.toStdString()] = floatParam;
        }
    }

    void setRaw(const char* id, double rawValue)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown param id ") + id);
            return;
        }
        it->second->setValueNotifyingHost(
            it->second->convertTo0to1(static_cast<float>(rawValue)));
    }

    float raw(const char* id) const
    {
        const auto it = byId.find(id);
        return it == byId.end() ? std::numeric_limits<float>::quiet_NaN() : it->second->get();
    }

    void setAllDefaults()
    {
        for (auto* p : proc.getParameters())
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        preparedBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono()
                                       : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, preparedBlock);
        proc.prepareToPlay(sr, preparedBlock);
        peak = 0.0;
        finite = true;
        return ok;
    }

    double fillSample(InputMode mode, int channel)
    {
        const double freq = channel == 0 ? 440.0 : 660.0;
        double& phase = channel == 0 ? phaseL : phaseR;
        phase += freq / sr;
        if (phase >= 1.0)
            phase -= 1.0;

        switch (mode)
        {
            case InputMode::Sine:
                return 0.5 * std::sin(6.283185307179586 * phase);
            case InputMode::Silence:
                return 0.0;
            case InputMode::Impulse:
                return (channel == 0 && impulseAt >= 0
                        && static_cast<std::uint64_t>(impulseAt) == sampleIndex) ? 1.0 : 0.0;
            case InputMode::Dc:
                return dcValue;
            case InputMode::Noise:
            {
                std::uniform_real_distribution<double> dist(-1.0, 1.0);
                return dist(rng);
            }
            case InputMode::Hostile:
            {
                if (sampleIndex % 997 == 0)
                {
                    static constexpr double poisons[] = {
                        std::numeric_limits<double>::quiet_NaN(),
                        std::numeric_limits<double>::infinity(),
                        -std::numeric_limits<double>::infinity(),
                        1.0e6, -1.0e6, 1.0e-30, 2.5, -2.5
                    };
                    const auto poison = poisons[(sampleIndex / 997) % 8];
                    return channel == 0 ? poison : -poison;
                }
                return 0.5 * std::sin(6.283185307179586 * phase);
            }
        }
        return 0.0;
    }

    template <typename T>
    double runT(int n, InputMode mode, std::vector<T>* capture = nullptr)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh = proc.getChannelCountOfBus(true, 0);
        const int bufCh = std::max(std::max(inCh, outCh), 1);
        juce::AudioBuffer<T> buf(bufCh, juce::jmax(0, n));
        buf.clear();

        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < inCh; ++c)
                buf.setSample(c, i, static_cast<T>(fillSample(mode, c)));
            ++sampleIndex;
        }

        proc.processBlock(buf, midi);

        double blockPeak = 0.0;
        double sum = 0.0;
        long double count = 0;
        for (int c = 0; c < outCh; ++c)
        {
            const auto* data = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(data[i]);
                if (!std::isfinite(x))
                    finite = false;
                else
                {
                    blockPeak = std::max(blockPeak, std::abs(x));
                    sum += x * x;
                    ++count;
                }
            }
        }
        if (capture != nullptr)
        {
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < outCh; ++c)
                    capture->push_back(buf.getSample(c, i));
        }
        peak = std::max(peak, blockPeak);
        if (peak > 2.0)
            fail("output exceeded the [-2, 2] safety guard");
        return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
    }

    double run(int n, InputMode mode, std::vector<float>* capture = nullptr)
    {
        return runT<float>(n, mode, capture);
    }

    double runDouble(int n, InputMode mode, std::vector<double>* capture = nullptr)
    {
        return runT<double>(n, mode, capture);
    }

    void settleSeconds(double seconds)
    {
        const int blocks = std::max(1, static_cast<int>(std::ceil(seconds * sr / 512.0)));
        for (int i = 0; i < blocks; ++i)
            run(512, InputMode::Silence);
    }

    void resetInputState()
    {
        phaseL = 0.0;
        phaseR = 0.0;
        sampleIndex = 0;
        rng.seed(0x5EEDu);
    }
};

// Capture layout is sample-major stereo: sample i channel c is out[2*i+c].
double windowRms(const std::vector<float>& out, int numChannels, int fromSample, int toSample)
{
    double sum = 0.0;
    long long count = 0;
    const int available = static_cast<int>(out.size()) / numChannels;
    const int lo = std::max(0, fromSample);
    const int hi = std::min(available, toSample);
    for (int i = lo; i < hi; ++i)
        for (int c = 0; c < numChannels; ++c)
        {
            const double v = static_cast<double>(out[static_cast<size_t>(i * numChannels + c)]);
            sum += v * v;
            ++count;
        }
    return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

double windowPeakOf(const std::vector<float>& out, int numChannels, int fromSample, int toSample)
{
    double peak = 0.0;
    const int available = static_cast<int>(out.size()) / numChannels;
    const int lo = std::max(0, fromSample);
    const int hi = std::min(available, toSample);
    for (int i = lo; i < hi; ++i)
        for (int c = 0; c < numChannels; ++c)
            peak = std::max(peak, std::abs(static_cast<double>(out[static_cast<size_t>(i * numChannels + c)])));
    return peak;
}

double windowMean(const std::vector<float>& out, int numChannels, int fromSample, int toSample)
{
    double sum = 0.0;
    long long count = 0;
    const int available = static_cast<int>(out.size()) / numChannels;
    const int lo = std::max(0, fromSample);
    const int hi = std::min(available, toSample);
    for (int i = lo; i < hi; ++i)
        for (int c = 0; c < numChannels; ++c)
        {
            sum += static_cast<double>(out[static_cast<size_t>(i * numChannels + c)]);
            ++count;
        }
    return count > 0 ? sum / static_cast<double>(count) : 0.0;
}

double relativeDiff(const std::vector<float>& a, const std::vector<float>& b)
{
    double energyA = 0.0;
    double energyDiff = 0.0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
    {
        const double av = static_cast<double>(a[i]);
        const double dv = static_cast<double>(b[i]) - av;
        energyA += av * av;
        energyDiff += dv * dv;
    }
    return energyA > 0.0 ? std::sqrt(energyDiff / energyA) : 0.0;
}

bool isPrime(int value)
{
    if (value < 2)
        return false;
    for (int d = 2; d * d <= value; ++d)
        if (value % d == 0)
            return false;
    return true;
}

// ---------------------------------------------------------------------------

struct ParamExpectation
{
    const char* id;
    float start;
    float end;
    float step;
    float defaultValue;
    bool skewed;
    float centre;
    float centreTolerance;
};

void testParameterRecord()
{
    std::printf("[test] parameter record (DESIGN.md)\n");
    Host h;
    h.indexParams();

    check(h.proc.getParameters().size() == 14, "expected exactly 14 parameters");
    check(h.byId.size() == 14, "expected 14 float parameters with IDs");

    const ParamExpectation expectations[] = {
        { "pre_delay",   0.0f,   200.0f, 0.1f,  32.0f,  true,  40.0f, 0.1 },
        { "early_level", -24.0f, 0.0f,   0.1f, -6.0f,  false, 0.0f,  0.0f },
        { "edge",        0.0f,   100.0f, 0.1f,  35.0f,  false, 0.0f,  0.0f },
        { "wash",        0.0f,   100.0f, 0.1f,  64.0f,  false, 0.0f,  0.0f },
        { "decay",       0.4f,   8.0f,   0.01f, 3.8f,   true,  2.5f,  0.01 },
        { "size",        0.0f,   100.0f, 0.1f,  55.0f,  false, 0.0f,  0.0f },
        { "damp_high",   -18.0f, 0.0f,   0.1f, -3.2f,  false, 0.0f,  0.0f },
        { "damp_mid",    -18.0f, 0.0f,   0.1f, -1.0f,  false, 0.0f,  0.0f },
        { "damp_low",    -18.0f, 0.0f,   0.1f, -0.5f,  false, 0.0f,  0.0f },
        { "mineral",     0.0f,   100.0f, 0.1f,  28.0f,  false, 0.0f,  0.0f },
        { "mod_depth",   0.0f,   100.0f, 0.1f,  22.0f,  false, 0.0f,  0.0f },
        { "mod_rate",    0.05f,  5.0f,   0.01f, 0.42f,  true,  0.5f,  0.002 },
        { "mix",         0.0f,   100.0f, 0.1f,  62.0f,  false, 0.0f,  0.0f },
        { "card",        0.0f,   11.0f,  0.01f, 10.0f,  false, 0.0f,  0.0f },
    };

    for (const auto& e : expectations)
    {
        auto it = h.byId.find(e.id);
        check(it != h.byId.end(), std::string("missing parameter ") + e.id);
        if (it == h.byId.end())
            continue;
        auto* p = it->second;
        const auto& range = p->getNormalisableRange();
        check(near(range.start, e.start, 1e-6), std::string(e.id) + ": range start");
        check(near(range.end, e.end, 1e-6), std::string(e.id) + ": range end");
        check(near(range.interval, e.step, 1e-6), std::string(e.id) + ": interval");
        const juce::AudioProcessorParameter* baseParam = p;
        check(near(range.convertTo0to1(e.defaultValue), baseParam->getDefaultValue(), 1e-6),
              std::string(e.id) + ": default value");
        check(near(range.convertFrom0to1(0.0f), e.start, 1e-4), std::string(e.id) + ": low endpoint");
        check(near(range.convertFrom0to1(1.0f), e.end, 1e-4), std::string(e.id) + ": high endpoint");
        if (e.skewed)
        {
            check(e.centre > e.start && e.centre < e.end,
                  std::string(e.id) + ": skew centre strictly interior");
            check(near(range.convertFrom0to1(0.5f), e.centre, e.centreTolerance),
                  std::string(e.id) + ": skew centre maps knob centre to centre");
        }
    }

    // Skew curves tabled in DESIGN.md (verified against juce_NormalisableRange).
    check(near(h.byId["pre_delay"]->getNormalisableRange().convertFrom0to1(0.25f), 8.0, 0.5),
          "pre_delay: quarter-knob curve value");
    check(near(h.byId["pre_delay"]->getNormalisableRange().convertFrom0to1(0.75f), 102.549, 2.0),
          "pre_delay: three-quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.25f), 0.9803, 0.01),
          "decay: quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.75f), 4.8563, 0.02),
          "decay: three-quarter-knob curve value");
    check(near(h.byId["mod_rate"]->getNormalisableRange().convertFrom0to1(0.25f), 0.0909, 0.002),
          "mod_rate: quarter-knob curve value");
    check(near(h.byId["mod_rate"]->getNormalisableRange().convertFrom0to1(0.75f), 1.8797, 0.01),
          "mod_rate: three-quarter-knob curve value");

    // Prime tables and tap table (DESIGN.md): primality is re-verified here,
    // not trusted from the header comment.
    {
        std::set<int> seen;
        for (int length : PluginProcessor::kBaseLengthsPrime)
        {
            check(isPrime(length), "fdn: base length is not prime");
            check(seen.insert(length).second, "fdn: duplicate base length");
        }
        check(PluginProcessor::kBaseLengthsPrime.size() == 16, "fdn: expected 16 lines");
        for (int d : PluginProcessor::kDiffuserDelaysPrime)
            check(isPrime(d), "diffuser: stage delay is not prime");

        float prevTime = 0.0f;
        float prevGain = std::numeric_limits<float>::infinity();
        for (const auto& tap : PluginProcessor::kEarlyTaps)
        {
            check(tap.timeMs > prevTime, "taps: times must strictly increase");
            check(tap.pan >= -1.0f && tap.pan <= 1.0f, "taps: pan out of range");
            check(tap.rawGain > 0.0f && tap.rawGain <= prevGain, "taps: gains must decrease from > 0");
            prevTime = tap.timeMs;
            prevGain = tap.rawGain;
        }
        check(PluginProcessor::kEarlyTaps.size() == 24, "taps: expected 24");

        for (int i = 0; i < PluginProcessor::kNumCards; ++i)
            check(PluginProcessor::kCardNames[i] != nullptr
                      && PluginProcessor::kCardNames[i][0] != '\0',
                  "cards: empty card name");
        const auto& november = PluginProcessor::kCards[10];
        check(near(november.sizeMul, 1.0, 1e-12) && near(november.decayMul, 1.0, 1e-12)
                  && near(november.washAdd, 0.0, 1e-12)
                  && near(november.dampHighOffsetDb, 0.0, 1e-12)
                  && near(november.modMul, 1.0, 1e-12) && near(november.earlyMul, 1.0, 1e-12),
              "cards: November must be the neutral reference");
    }

    // String round-trips: host text must parse back to (nearly) the same value.
    struct RoundTrip { const char* id; float value; float tolerance; };
    const RoundTrip roundTrips[] = {
        { "pre_delay", 0.0f, 0.06f }, { "pre_delay", 32.0f, 0.06f }, { "pre_delay", 200.0f, 0.06f },
        { "early_level", -24.0f, 0.06f }, { "early_level", -6.0f, 0.06f }, { "early_level", 0.0f, 0.06f },
        { "edge", 0.0f, 0.06f }, { "edge", 35.0f, 0.06f }, { "edge", 100.0f, 0.06f },
        { "wash", 64.0f, 0.06f }, { "wash", 100.0f, 0.06f },
        { "decay", 0.4f, 0.006f }, { "decay", 3.8f, 0.006f }, { "decay", 8.0f, 0.006f },
        { "size", 55.0f, 0.06f },
        { "damp_high", -3.2f, 0.06f }, { "damp_high", -18.0f, 0.06f }, { "damp_high", 0.0f, 0.06f },
        { "damp_mid", -1.0f, 0.06f }, { "damp_low", -0.5f, 0.06f },
        { "mineral", 28.0f, 0.06f }, { "mod_depth", 22.0f, 0.06f },
        { "mod_rate", 0.05f, 0.006f }, { "mod_rate", 0.42f, 0.006f }, { "mod_rate", 5.0f, 0.006f },
        { "mix", 0.0f, 0.06f }, { "mix", 62.0f, 0.06f }, { "mix", 100.0f, 0.06f },
        { "card", 0.0f, 0.06f }, { "card", 10.0f, 0.06f }, { "card", 11.0f, 0.06f },
    };
    for (const auto& rt : roundTrips)
    {
        auto* p = h.byId[rt.id];
        const juce::AudioProcessorParameter* baseParam = p;
        const float normalised = p->convertTo0to1(rt.value);
        const juce::String text = baseParam->getText(normalised, 32);
        check(text.isNotEmpty(), std::string(rt.id) + ": empty value text");
        const float parsedBack = p->getNormalisableRange().convertFrom0to1(baseParam->getValueForText(text));
        check(near(parsedBack, rt.value, rt.tolerance),
              std::string(rt.id) + ": text round-trip for " + text.toStdString());
    }
}

void testMixZeroExact()
{
    std::printf("[test] mix 0 %% is bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 0.0);
    h.setRaw("wash", 100.0);
    h.setRaw("mineral", 100.0);
    h.setRaw("mod_depth", 100.0);
    h.setRaw("card", 0.0);
    h.setRaw("pre_delay", 200.0);
    h.setRaw("decay", 8.0);
    h.settleSeconds(0.3);

    h.resetInputState();
    const int n = 8192;
    juce::AudioBuffer<float> buf(2, n);
    buf.clear();
    std::vector<float> expected(static_cast<size_t>(n * 2));
    for (int i = 0; i < n; ++i)
    {
        const double l = 0.5 * std::sin(6.283185307179586 * 440.0 * static_cast<double>(i) / 44100.0);
        const double r = 0.25 * std::sin(6.283185307179586 * 660.0 * static_cast<double>(i) / 44100.0);
        buf.setSample(0, i, static_cast<float>(l));
        buf.setSample(1, i, static_cast<float>(r));
        expected[static_cast<size_t>(i)] = static_cast<float>(l);
        expected[static_cast<size_t>(n + i)] = static_cast<float>(r);
    }
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);

    bool exact = true;
    for (int c = 0; c < 2; ++c)
    {
        const auto* data = buf.getReadPointer(c);
        for (int i = 0; i < n; ++i)
            if (data[i] != expected[static_cast<size_t>(c * n + i)])
                exact = false;
    }
    check(exact, "mix 0 %: output differs from dry input");
}

void testSilenceUnderAutomation()
{
    std::printf("[test] silence in stays bit-exact silent under automation\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("mineral", 100.0);
    h.setRaw("mod_depth", 100.0);
    h.setRaw("mod_rate", 5.0);
    h.setRaw("decay", 8.0);
    h.settleSeconds(0.3);

    std::mt19937 rng(777u);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    std::vector<float> out;
    for (int b = 0; b < 120; ++b)
    {
        for (auto* p : h.proc.getParameters())
            if (unit(rng) < 0.4)
                p->setValueNotifyingHost(static_cast<float>(unit(rng)));
        h.run(512, InputMode::Silence, &out);
    }
    bool allZero = true;
    for (float v : out)
        if (v != 0.0f)
            allZero = false;
    check(allZero, "silence: automation excited the wet path from silence");
    check(h.finite, "silence automation: non-finite output");
}

std::vector<float> renderImpulse(double seconds, int sampleRate = 44100)
{
    Host h;
    h.indexParams();
    h.configure(static_cast<double>(sampleRate), 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("pre_delay", 0.0);
    h.setRaw("decay", 0.4);
    h.setRaw("early_level", 0.0);
    h.setRaw("edge", 0.0);
    h.setRaw("wash", 0.0);
    h.setRaw("size", 0.0);
    h.setRaw("mineral", 0.0);
    h.setRaw("mod_depth", 0.0);
    h.setRaw("damp_high", 0.0);
    h.setRaw("damp_mid", 0.0);
    h.setRaw("damp_low", 0.0);
    h.setRaw("card", 10.0);
    h.settleSeconds(0.5);
    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    const int total = static_cast<int>(seconds * static_cast<double>(sampleRate));
    int done = 0;
    while (done < total)
    {
        const int n = std::min(512, total - done);
        h.run(n, InputMode::Impulse, &out);
        done += n;
    }
    h.impulseAt = -1;
    check(h.finite, "impulse render: non-finite output");
    return out;
}

void testPreDelayAndEarly()
{
    std::printf("[test] pre-delay silence + early taps + wash smearing\n");
    const int sr = 44100;

    // Pre-delay 50 ms: nothing may emerge before 40 ms (first early tap
    // would be at 56 ms, first FDN return later still).
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("mix", 100.0);
        h.setRaw("pre_delay", 50.0);
        h.setRaw("decay", 0.4);
        h.setRaw("early_level", -24.0);
        h.setRaw("wash", 0.0);
        h.setRaw("size", 0.0);
        h.setRaw("mineral", 0.0);
        h.setRaw("mod_depth", 0.0);
        h.setRaw("card", 10.0);
        h.settleSeconds(0.5);
        h.resetInputState();
        h.impulseAt = 0;
        std::vector<float> out;
        h.run(static_cast<int>(0.12 * sr), InputMode::Impulse, &out);
        h.impulseAt = -1;
        const double before = windowPeakOf(out, 2, 0, static_cast<int>(0.040 * sr));
        check(before < 1e-12, "pre-delay: signal leaked before 40 ms (peak " + std::to_string(before) + ")");
        const double after = windowPeakOf(out, 2, static_cast<int>(0.045 * sr), static_cast<int>(0.12 * sr));
        check(after > 0.001, "pre-delay: no wet signal after the delay");
    }

    // Early-only window 4-18 ms (before the 19.4 ms shortest FDN return
    // at size 0 %): first four taps present, Early Level acts by > 8x.
    const auto earlyHot = renderImpulse(0.16, sr);
    {
        const int w0 = static_cast<int>(0.004 * sr);
        const int w1 = static_cast<int>(0.018 * sr);
        const double rmsHot = windowRms(earlyHot, 2, w0, w1);
        check(rmsHot > 0.001, "early: no early-reflection energy in 4-18 ms window");
        std::printf("  [note] early 4-18 ms rms at 0 dB = %.5f\n", rmsHot);

        // Count distinct peaks in L+R with a minimum separation.
        std::vector<double> mono(earlyHot.size() / 2);
        for (size_t i = 0; i < mono.size(); ++i)
            mono[i] = static_cast<double>(earlyHot[2 * i]) + static_cast<double>(earlyHot[2 * i + 1]);
        double windowMax = 0.0;
        for (int i = w0; i < w1 && i < static_cast<int>(mono.size()); ++i)
            windowMax = std::max(windowMax, std::abs(mono[static_cast<size_t>(i)]));
        int peaks = 0;
        int lastPeak = -1000;
        for (int i = w0 + 1; i < w1 - 1 && i < static_cast<int>(mono.size()); ++i)
        {
            const double v = mono[static_cast<size_t>(i)];
            if (v >= mono[static_cast<size_t>(i - 1)] && v > mono[static_cast<size_t>(i + 1)]
                && v > 0.05 * windowMax && i - lastPeak >= 20)
            {
                ++peaks;
                lastPeak = i;
            }
        }
        check(peaks >= 3, "early: expected at least the first 3 tap peaks, got " + std::to_string(peaks));

        // Full-span peak count (FDN returns included): at least 20.
        const int f1 = static_cast<int>(0.140 * sr);
        double spanMax = 0.0;
        for (int i = w0; i < f1 && i < static_cast<int>(mono.size()); ++i)
            spanMax = std::max(spanMax, std::abs(mono[static_cast<size_t>(i)]));
        int spanPeaks = 0;
        lastPeak = -1000;
        for (int i = w0 + 1; i < f1 - 1 && i < static_cast<int>(mono.size()); ++i)
        {
            const double v = mono[static_cast<size_t>(i)];
            if (v >= mono[static_cast<size_t>(i - 1)] && v > mono[static_cast<size_t>(i + 1)]
                && v > 0.02 * spanMax && i - lastPeak >= 20)
            {
                ++spanPeaks;
                lastPeak = i;
            }
        }
        check(spanPeaks >= 20, "early: expected >= 20 peaks over 4-140 ms, got " + std::to_string(spanPeaks));
        std::printf("  [note] early peaks 4-18 ms = %d, 4-140 ms = %d\n", peaks, spanPeaks);
    }

    // Early Level -24 dB must quiet the isolated window by > 8x.
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("mix", 100.0);
        h.setRaw("pre_delay", 0.0);
        h.setRaw("decay", 0.4);
        h.setRaw("early_level", -24.0);
        h.setRaw("edge", 0.0);
        h.setRaw("wash", 0.0);
        h.setRaw("size", 0.0);
        h.setRaw("mineral", 0.0);
        h.setRaw("mod_depth", 0.0);
        h.setRaw("card", 10.0);
        h.settleSeconds(0.5);
        h.resetInputState();
        h.impulseAt = 0;
        std::vector<float> out;
        h.run(static_cast<int>(0.16 * sr), InputMode::Impulse, &out);
        h.impulseAt = -1;
        const double rmsQuiet = windowRms(out, 2, static_cast<int>(0.004 * sr),
                                          static_cast<int>(0.018 * sr));
        const double rmsHot = windowRms(earlyHot, 2, static_cast<int>(0.004 * sr),
                                        static_cast<int>(0.018 * sr));
        check(rmsQuiet > 0.0 && rmsHot > 8.0 * rmsQuiet,
              "early level: -24 dB did not quiet the early window (hot "
                  + std::to_string(rmsHot) + ", quiet " + std::to_string(rmsQuiet) + ")");
    }
}

void testWashSmearing()
{
    std::printf("[test] wash smears the transient\n");
    const int sr = 44100;
    const auto render = [&](double washPct)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("mix", 100.0);
        h.setRaw("pre_delay", 0.0);
        h.setRaw("decay", 0.4);
        h.setRaw("early_level", -24.0);
        h.setRaw("wash", washPct);
        h.setRaw("size", 0.0);
        h.setRaw("mineral", 0.0);
        h.setRaw("mod_depth", 0.0);
        h.setRaw("damp_high", 0.0);
        h.setRaw("damp_mid", 0.0);
        h.setRaw("damp_low", 0.0);
        h.setRaw("card", 10.0);
        h.settleSeconds(0.5);
        h.resetInputState();
        h.impulseAt = 0;
        std::vector<float> out;
        h.run(static_cast<int>(0.06 * sr), InputMode::Impulse, &out);
        h.impulseAt = -1;
        return out;
    };

    const auto crisp = render(0.0);
    const auto washed = render(100.0);
    const int w0 = static_cast<int>(0.015 * sr);
    const int w1 = static_cast<int>(0.045 * sr);
    const double peakCrisp = windowPeakOf(crisp, 2, w0, w1);
    const double peakWashed = windowPeakOf(washed, 2, w0, w1);
    std::printf("  [note] onset peaks crisp %.5f washed %.5f\n", peakCrisp, peakWashed);
    check(peakCrisp > 0.001, "wash: crisp onset missing entirely");
    check(peakWashed < 0.8 * peakCrisp, "wash: 100 % did not smear the onset transient");
}

void testDampingHigh()
{
    std::printf("[test] high damping darkens the tail\n");
    const auto render = [](double dampHighDb)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("mix", 100.0);
        h.setRaw("pre_delay", 0.0);
        h.setRaw("early_level", -24.0);
        h.setRaw("wash", 64.0);
        h.setRaw("decay", 3.8);
        h.setRaw("size", 55.0);
        h.setRaw("mineral", 0.0);
        h.setRaw("mod_depth", 0.0);
        h.setRaw("damp_high", dampHighDb);
        h.setRaw("damp_mid", 0.0);
        h.setRaw("damp_low", 0.0);
        h.setRaw("card", 10.0);
        h.settleSeconds(0.3);
        h.resetInputState();
        const int burst = 22050; // 0.5 s noise
        int done = 0;
        while (done < burst)
        {
            const int n = std::min(512, burst - done);
            h.run(n, InputMode::Noise);
            done += n;
        }
        std::vector<float> tail;
        const int tailSamples = 88200; // 2 s, captured
        done = 0;
        while (done < tailSamples)
        {
            const int n = std::min(512, tailSamples - done);
            h.run(n, InputMode::Silence, &tail);
            done += n;
        }
        check(h.finite, "damping: non-finite output");
        return tail;
    };

    const auto bright = render(0.0);
    const auto dark = render(-18.0);
    const auto hfRatio = [](const std::vector<float>& tail)
    {
        const int numChannels = 2;
        const int available = static_cast<int>(tail.size()) / numChannels;
        const int from = 44100;       // 1.0 s after the burst
        const int to = 88200;         // 2.0 s after the burst
        double sum = 0.0;
        double sumDiff = 0.0;
        long long count = 0;
        for (int i = std::max(1, from); i < std::min(available, to); ++i)
            for (int c = 0; c < numChannels; ++c)
            {
                const double v = static_cast<double>(tail[static_cast<size_t>(i * numChannels + c)]);
                const double prev = static_cast<double>(tail[static_cast<size_t>((i - 1) * numChannels + c)]);
                sum += v * v;
                const double d = v - prev;
                sumDiff += d * d;
                ++count;
            }
        const double rms = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
        return rms > 0.0 ? std::sqrt(sumDiff / static_cast<double>(count)) / rms : 0.0;
    };

    const double hfBright = hfRatio(bright);
    const double hfDark = hfRatio(dark);
    const double tailRms = windowRms(dark, 2, 44100, 88200);
    std::printf("  [note] hf ratio bright %.3f dark %.3f, dark tail rms %.4f\n",
                hfBright, hfDark, tailRms);
    check(tailRms > 0.001, "damping: dark tail died");
    check(hfDark < 0.7 * hfBright, "damping: -18 dB high shelf did not darken the tail spectrum");
}

void testDecayGate(bool worstCase)
{
    std::printf("[test] decay gate (%s)\n", worstCase ? "worst case" : "defaults");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    if (worstCase)
    {
        h.setRaw("card", 7.0); // August: decay x1.5
        h.setRaw("decay", 8.0);
        h.setRaw("wash", 100.0);
        h.setRaw("size", 100.0);
        h.setRaw("mineral", 100.0);
        h.setRaw("mod_depth", 100.0);
        h.setRaw("mod_rate", 5.0);
        h.setRaw("damp_high", 0.0);
        h.setRaw("damp_mid", 0.0);
        h.setRaw("damp_low", 0.0);
        h.setRaw("pre_delay", 0.0);
    }
    h.settleSeconds(0.5);
    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    const int total = static_cast<int>(6.5 * 44100.0);
    int done = 0;
    while (done < total)
    {
        const int n = std::min(512, total - done);
        h.run(n, InputMode::Impulse, &out);
        done += n;
    }
    h.impulseAt = -1;
    check(h.finite, "decay gate: non-finite output");

    const int srInt = 44100;
    const double earlyRms = windowRms(out, 2, static_cast<int>(0.2 * srInt), static_cast<int>(0.7 * srInt));
    const double lateRms = windowRms(out, 2, static_cast<int>(5.5 * srInt), static_cast<int>(6.0 * srInt));
    std::printf("  [note] rms 0.2-0.7 s = %.6f, 5.5-6.0 s = %.6f\n", earlyRms, lateRms);
    const double earlyPeak = windowPeakOf(out, 2, static_cast<int>(0.2 * srInt),
                                          static_cast<int>(0.7 * srInt));
    check(earlyPeak > 0.002 && earlyRms > 0.0, "decay gate: tail never woke up");
    check(lateRms < 0.12 * earlyRms,
          "decay gate: tail did not decay enough by 5.5 s (ratio "
              + std::to_string(earlyRms > 0.0 ? lateRms / earlyRms : 0.0) + ")");

    double previous = windowRms(out, 2, srInt, 2 * srInt);
    for (int s = 2; s <= 6; ++s)
    {
        const double current = windowRms(out, 2, s * srInt, (s + 1) * srInt);
        check(current < 0.85 * previous,
              "decay gate: RMS plateau between " + std::to_string(s - 1) + " s and "
                  + std::to_string(s) + " s windows");
        previous = current;
    }

    if (!worstCase)
    {
        const double dc = windowMean(out, 2, static_cast<int>(6.0 * srInt), total);
        std::printf("  [note] tail DC mean = %.6f\n", dc);
        check(std::abs(dc) < 1e-3, "decay gate: tail DC offset too large");
    }
}

void testCardsMorph()
{
    std::printf("[test] twelve-card morph\n");
    const auto render = [](double cardValue)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("mix", 100.0);
        h.setRaw("card", cardValue);
        h.settleSeconds(0.3);
        h.resetInputState();
        std::vector<float> out;
        const int burst = 22050;
        int done = 0;
        while (done < burst)
        {
            const int n = std::min(512, burst - done);
            h.run(n, InputMode::Noise, &out);
            done += n;
        }
        done = 0;
        while (done < burst)
        {
            const int n = std::min(512, burst - done);
            h.run(n, InputMode::Silence, &out);
            done += n;
        }
        check(h.finite && h.peak <= 2.0, "cards: unbounded/non-finite render");
        return out;
    };

    const auto january = render(0.0);
    const auto november = render(10.0);
    const auto august = render(7.0);
    const auto midpoint = render(5.5);

    const double janVsNov = relativeDiff(january, november);
    const double augVsNov = relativeDiff(august, november);
    const double midVsJan = relativeDiff(midpoint, january);
    const double midVsNov = relativeDiff(midpoint, november);
    std::printf("  [note] card relative diffs jan/nov %.3f aug/nov %.3f mid/jan %.3f mid/nov %.3f\n",
                janVsNov, augVsNov, midVsJan, midVsNov);
    check(janVsNov > 0.01, "cards: January render barely differs from November");
    check(augVsNov > 0.01, "cards: August render barely differs from November");
    check(midVsJan > 0.01, "cards: morph midpoint barely differs from January");
    check(midVsNov > 0.01, "cards: morph midpoint barely differs from November");
}

void testModAndMineralAudible()
{
    std::printf("[test] modulation and mineral audibly change the loop\n");
    const auto render = [](double modDepthPct, double mineralPct)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("mix", 100.0);
        h.setRaw("mod_depth", modDepthPct);
        h.setRaw("mod_rate", 2.0);
        h.setRaw("mineral", mineralPct);
        h.settleSeconds(0.3);
        h.resetInputState();
        std::vector<float> out;
        h.run(22050, InputMode::Sine, &out);
        check(h.finite && h.peak <= 2.0, "mod/mineral: unbounded render");
        return out;
    };

    const auto dry = render(0.0, 0.0);
    const auto modulated = render(100.0, 0.0);
    const auto mineralized = render(0.0, 100.0);
    check(relativeDiff(modulated, dry) > 0.01, "modulation: depth 0 % and 100 % barely differ");
    check(relativeDiff(mineralized, dry) > 0.01, "mineral: 0 % and 100 % barely differ");
}

void testWorstCaseBounded(double sampleRate)
{
    std::printf("[test] worst-case bounded at %.0f Hz\n", sampleRate);
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("card", 7.5);
    h.setRaw("decay", 8.0);
    h.setRaw("wash", 100.0);
    h.setRaw("size", 100.0);
    h.setRaw("mineral", 100.0);
    h.setRaw("mod_depth", 100.0);
    h.setRaw("mod_rate", 5.0);
    h.setRaw("damp_high", 0.0);
    h.setRaw("damp_mid", 0.0);
    h.setRaw("damp_low", 0.0);
    h.setRaw("pre_delay", 200.0);
    h.setRaw("early_level", 0.0);
    h.setRaw("edge", 100.0);
    h.settleSeconds(0.1);

    const int blocks = std::max(4, static_cast<int>(sampleRate / 512));
    for (int i = 0; i < blocks; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite, "worst case: non-finite output");
    std::printf("  [note] worst-case peak at %.0f Hz = %.4f\n", sampleRate, h.peak);
    check(h.peak <= 2.0, "worst case: peak above guard");
}

void testHostileInput()
{
    std::printf("[test] hostile input and recovery\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("mineral", 100.0);
    h.setRaw("decay", 8.0);
    h.settleSeconds(0.2);

    for (int i = 0; i < 40; ++i)
        h.run(512, InputMode::Hostile);
    check(h.finite, "hostile: non-finite output escaped");
    check(h.peak <= 2.0, "hostile: output above guard");

    // Silence after the abuse must decay away (no stuck saturated state).
    std::vector<float> tail;
    for (int i = 0; i < 12; ++i)
        h.run(44100 / 2, InputMode::Silence, &tail);
    const int from = static_cast<int>(tail.size() / 2) - 44100;
    const double lateRms = windowRms(tail, 2, from, static_cast<int>(tail.size()) / 2);
    std::printf("  [note] post-hostile silence rms (last 1 s) = %.6f\n", lateRms);
    check(lateRms < 0.01, "hostile: wet loop did not decay back to quiet");

    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.settleSeconds(0.2);
    const double rms = h.run(22050, InputMode::Sine);
    check(rms > 0.05, "hostile: engine did not recover (rms " + std::to_string(rms) + ")");

    Host hd;
    hd.indexParams();
    hd.configure(48000.0, 512);
    hd.setAllDefaults();
    hd.setRaw("mix", 100.0);
    hd.setRaw("mineral", 100.0);
    hd.settleSeconds(0.1);
    for (int i = 0; i < 20; ++i)
        hd.runDouble(512, InputMode::Hostile);
    check(hd.finite && hd.peak <= 2.0, "hostile (double): unbounded/non-finite");
    hd.setAllDefaults();
    hd.setRaw("mix", 100.0);
    hd.settleSeconds(0.2);
    const double rmsd = hd.runDouble(22050, InputMode::Sine);
    check(rmsd > 0.01, "hostile (double): engine did not recover");
}

std::vector<float> renderWithBlockSize(int blockSize, double sampleRate, double seconds, bool interleaveEmpty)
{
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setRaw("pre_delay", 17.0);
    h.setRaw("early_level", -9.0);
    h.setRaw("edge", 40.0);
    h.setRaw("wash", 70.0);
    h.setRaw("decay", 2.2);
    h.setRaw("size", 60.0);
    h.setRaw("damp_high", -5.0);
    h.setRaw("damp_mid", -2.0);
    h.setRaw("damp_low", -1.0);
    h.setRaw("mineral", 35.0);
    h.setRaw("mod_depth", 30.0);
    h.setRaw("mod_rate", 0.7);
    h.setRaw("mix", 75.0);
    h.setRaw("card", 4.3);
    h.settleSeconds(0.3);

    h.resetInputState();
    std::vector<float> out;
    const int total = static_cast<int>(seconds * sampleRate);
    int done = 0;
    while (done < total)
    {
        const int n = std::min(blockSize, total - done);
        h.run(n, InputMode::Sine, &out);
        done += n;
        if (interleaveEmpty)
        {
            juce::AudioBuffer<float> empty(2, 0);
            juce::MidiBuffer midi;
            h.proc.processBlock(empty, midi);
        }
    }
    return out;
}

void testPartitionInvariance()
{
    std::printf("[test] block-size partition invariance (B1)\n");
    const auto reference = renderWithBlockSize(512, 44100.0, 1.0, false);
    const int blockSizes[] = { 1, 7, 64, 1024, 4099 };
    for (int blockSize : blockSizes)
    {
        const auto out = renderWithBlockSize(blockSize, 44100.0, 1.0, false);
        check(out.size() == reference.size(), "partition: size mismatch");
        const double ratio = relativeDiff(out, reference);
        check(ratio < 1e-4, "partition: block size " + std::to_string(blockSize)
                               + " differs by relative RMS " + std::to_string(ratio));
    }
    const auto withEmpty = renderWithBlockSize(512, 44100.0, 1.0, true);
    check(relativeDiff(withEmpty, reference) < 1e-4,
          "partition: interleaved zero-length blocks changed the render");

    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mod_depth", 60.0);
    h.setRaw("mineral", 50.0);
    h.settleSeconds(0.3);
    h.resetInputState();
    std::vector<double> refD;
    h.runDouble(22050, InputMode::Sine, &refD);

    Host h2;
    h2.indexParams();
    h2.configure(44100.0, 512);
    h2.setAllDefaults();
    h2.setRaw("mod_depth", 60.0);
    h2.setRaw("mineral", 50.0);
    h2.settleSeconds(0.3);
    h2.resetInputState();
    std::vector<double> outD;
    int done = 0;
    while (done < 22050)
    {
        const int n = std::min(7, 22050 - done);
        h2.runDouble(n, InputMode::Sine, &outD);
        done += n;
    }
    double diff = 0.0;
    double energy = 0.0;
    const size_t n = std::min(outD.size(), refD.size());
    for (size_t i = 0; i < n; ++i)
    {
        diff += (outD[i] - refD[i]) * (outD[i] - refD[i]);
        energy += refD[i] * refD[i];
    }
    check(energy > 0.0 && std::sqrt(diff / energy) < 1e-4,
          "partition (double): block size 7 render differs");
}

void testOversizedAndZeroBlocks()
{
    std::printf("[test] oversized and zero-length blocks (B4)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.settleSeconds(0.1);

    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer midi;
    h.proc.processBlock(empty, midi);

    const double rms = h.run(16384, InputMode::Sine);
    check(h.finite && rms > 0.01 && h.peak > 0.05, "oversized block: died or went silent");

    juce::AudioBuffer<double> emptyD(2, 0);
    h.proc.processBlock(emptyD, midi);
    const double rmsd = h.runDouble(8192, InputMode::Sine);
    check(h.finite && rmsd > 0.01, "oversized double block: died or went silent");
}

void testResetEqualsFresh()
{
    std::printf("[test] prepare/reset equals fresh instance\n");
    auto setupParams = [](Host& h)
    {
        h.setAllDefaults();
        h.setRaw("pre_delay", 23.0);
        h.setRaw("early_level", -11.0);
        h.setRaw("edge", 60.0);
        h.setRaw("wash", 80.0);
        h.setRaw("decay", 5.5);
        h.setRaw("size", 35.0);
        h.setRaw("damp_high", -9.0);
        h.setRaw("damp_mid", -4.0);
        h.setRaw("damp_low", -2.0);
        h.setRaw("mineral", 70.0);
        h.setRaw("mod_depth", 55.0);
        h.setRaw("mod_rate", 1.7);
        h.setRaw("mix", 88.0);
        h.setRaw("card", 3.25);
    };

    Host used;
    used.indexParams();
    used.configure(44100.0, 512);
    setupParams(used);
    used.settleSeconds(0.2);
    used.run(22050, InputMode::Noise);
    used.configure(44100.0, 512);
    used.resetInputState();
    std::vector<float> afterReprepare;
    used.run(11025, InputMode::Sine, &afterReprepare);

    Host fresh;
    fresh.indexParams();
    setupParams(fresh);
    fresh.configure(44100.0, 512);
    fresh.resetInputState();
    std::vector<float> freshRender;
    fresh.run(11025, InputMode::Sine, &freshRender);

    double maxDiff = 0.0;
    const size_t n = std::min(afterReprepare.size(), freshRender.size());
    for (size_t i = 0; i < n; ++i)
        maxDiff = std::max(maxDiff, std::abs(static_cast<double>(afterReprepare[i])
                                             - static_cast<double>(freshRender[i])));
    check(afterReprepare.size() == freshRender.size() && maxDiff <= 1e-9,
          "reset-equals-fresh: renders differ by " + std::to_string(maxDiff));
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    const std::map<const char*, double> values = {
        { "pre_delay", 87.0 }, { "early_level", -13.0 }, { "edge", 71.0 },
        { "wash", 12.0 }, { "decay", 5.25 }, { "size", 88.0 },
        { "damp_high", -11.5 }, { "damp_mid", -6.0 }, { "damp_low", -3.5 },
        { "mineral", 63.0 }, { "mod_depth", 77.0 }, { "mod_rate", 2.25 },
        { "mix", 31.0 }, { "card", 4.37 },
    };
    for (const auto& [id, v] : values)
        h.setRaw(id, v);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);

    for (const auto& [id, p] : h.byId)
    {
        juce::ignoreUnused(id);
        const double mid = 0.5 * (static_cast<double>(p->getNormalisableRange().start)
                                  + static_cast<double>(p->getNormalisableRange().end));
        p->setValueNotifyingHost(p->convertTo0to1(
            static_cast<float>(static_cast<double>(p->get()) > mid
                                   ? p->getNormalisableRange().start
                                   : p->getNormalisableRange().end)));
    }
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    for (const auto& [id, v] : values)
    {
        const double tolerance = h.byId.at(id)->getNormalisableRange().interval;
        check(near(h.raw(id), v, tolerance),
              std::string("state: ") + id + " did not round-trip (got "
                  + std::to_string(h.raw(id)) + ", want " + std::to_string(v) + ")");
    }

    const float before = h.raw("pre_delay");
    juce::MemoryBlock truncated(state.getData(), 8);
    h.proc.setStateInformation(truncated.getData(), static_cast<int>(truncated.getSize()));
    check(h.raw("pre_delay") == before, "state: truncated state changed a parameter");

    const char junk[] = "not xml at all";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    check(h.raw("pre_delay") == before, "state: corrupt bytes changed a parameter");
}

void testNoAllocationInProcessBlock()
{
    std::printf("[test] no heap allocation inside processBlock\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("mineral", 80.0);
    h.settleSeconds(0.2);

    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 512; ++i)
    {
        buf.setSample(0, i, 0.5f * std::sin(6.283185307179586 * 440.0 * i / 44100.0));
        buf.setSample(1, i, 0.5f * std::sin(6.283185307179586 * 660.0 * i / 44100.0));
    }

    trapCount.store(0, std::memory_order_relaxed);
    trapArmed.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 100; ++i)
        h.proc.processBlock(buf, midi);
    trapArmed.store(false, std::memory_order_relaxed);

    const long count = trapCount.load(std::memory_order_relaxed);
    std::printf("  [note] allocations inside processBlock: %ld\n", count);
    check(count == 0, "processBlock allocated heap memory");
}

void testAutomationFuzz(int rounds)
{
    std::printf("[test] parameter automation fuzz (%d round(s))\n", rounds);
    const double rates[] = { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    const int blockSizes[] = { 1, 13, 64, 512, 1000 };

    for (double rate : rates)
    {
        Host h;
        h.indexParams();
        if (!h.configure(rate, 512))
        {
            fail("fuzz: configure failed at " + std::to_string(rate));
            continue;
        }
        std::mt19937 rng(12345u + static_cast<unsigned>(rate));
        std::uniform_real_distribution<double> unit(0.0, 1.0);

        const int totalBlocks = 60 * rounds;
        for (int b = 0; b < totalBlocks; ++b)
        {
            for (auto* p : h.proc.getParameters())
            {
                if (unit(rng) < 0.4)
                    p->setValueNotifyingHost(static_cast<float>(unit(rng)));
            }
            const int n = blockSizes[rng() % 5];
            h.run(n, rng() % 3 == 0 ? InputMode::Noise : InputMode::Sine);
            if (!h.finite || h.peak > 2.0)
            {
                fail("fuzz: unbounded/non-finite at " + std::to_string(rate) + " Hz");
                break;
            }
        }

        h.setAllDefaults();
        h.settleSeconds(0.2);
        const int recoverSamples = juce::jmax(4096, static_cast<int>(std::ceil(0.6 * rate)));
        const double rms = h.run(recoverSamples, InputMode::Sine);
        check(h.finite && rms > 0.01,
              "fuzz: engine dead after automation at " + std::to_string(rate) + " Hz");
    }
}

void testMonoLayout()
{
    std::printf("[test] mono layout\n");
    Host h;
    h.indexParams();
    check(h.configure(44100.0, 512, 1), "mono configure failed");
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.settleSeconds(0.2);
    const double rms = h.run(8192, InputMode::Sine);
    check(h.finite && rms > 0.05 && h.peak <= 2.0, "mono: died or unbounded");
}

void testDcBehaviour()
{
    std::printf("[test] DC step: bounded, tail DC decays to ~0 after input stops\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("wash", 100.0);
    h.setRaw("mineral", 100.0);
    h.dcValue = 0.5;
    h.settleSeconds(0.2);

    std::vector<float> burstTail;
    for (int i = 0; i < 4; ++i)
    {
        std::vector<float> block;
        h.run(22050, InputMode::Dc, &block);
        if (i == 3)
            burstTail = block;
    }
    check(h.finite, "DC: non-finite output");
    check(h.peak <= 2.0, "DC: output above guard");
    double mean = 0.0;
    for (float v : burstTail)
        mean += v;
    mean /= static_cast<double>(burstTail.empty() ? 1 : burstTail.size());
    // Settled wet DC while the step is present is the early-reflection
    // feedforward term: 0.5 (step) x 10^(-6/20) (Early Level) x 1.0 (tap
    // normalisation) = 0.25 expected. It must be present-but-bounded,
    // not a loop-accumulated plateau.
    std::printf("  [note] settled wet DC mean during step = %.4f\n", mean);
    check(mean > 0.05 && mean < 0.35, "DC: settled wet mean during step is " + std::to_string(mean));

    std::vector<float> silenceTail;
    for (int i = 0; i < 6; ++i)
        h.run(22050, InputMode::Silence, &silenceTail);
    const int numChannels = 2;
    const int total = static_cast<int>(silenceTail.size()) / numChannels;
    const double tailMean = windowMean(silenceTail, numChannels, total - 22050, total);
    const double tailRms = windowRms(silenceTail, numChannels, total - 22050, total);
    std::printf("  [note] post-DC silence tail mean = %.6f rms = %.6f\n", tailMean, tailRms);
    check(std::abs(tailMean) < 0.01, "DC: tail DC offset did not decay to ~0");
}

void testDefaultRenderAlive()
{
    std::printf("[test] default render is alive and bounded\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (int i = 0; i < 60; ++i)
        h.run(512, InputMode::Sine);
    double worst = 1e9;
    for (int i = 0; i < 100; ++i)
        worst = std::min(worst, h.run(512, InputMode::Sine));
    check(h.finite && worst > 0.01, "defaults: output died");
    check(h.peak <= 2.0, "defaults: peak above guard");
    std::printf("  [note] default settings peak = %.4f\n", h.peak);
}

void testBusDisabled()
{
    std::printf("[test] disabled bus is a harmless no-op\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    auto layout = h.proc.getBusesLayout();
    layout.getChannelSet(false, 0) = juce::AudioChannelSet::disabled();
    const bool accepted = h.proc.setBusesLayout(layout);
    juce::ignoreUnused(accepted);

    juce::AudioBuffer<float> buf(2, 512);
    buf.clear();
    buf.setSample(0, 0, 0.5f);
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
}

void testRateSwitchSameInstance()
{
    std::printf("[test] sample-rate / layout switch on one instance\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("decay", 2.0);

    const double rates[] = { 44100.0, 48000.0, 192000.0, 8000.0, 44100.0 };
    for (double rate : rates)
    {
        check(h.configure(rate, 512), "rate switch: configure failed");
        h.settleSeconds(0.05);
        const double rms = h.run(static_cast<int>(rate * 0.1), InputMode::Sine);
        check(h.finite && rms > 0.01 && h.peak <= 2.0,
              "rate switch: died/unbounded at " + std::to_string(rate));
    }

    check(h.configure(44100.0, 512, 1), "rate switch: mono configure failed");
    check(h.run(4096, InputMode::Sine) > 0.01, "rate switch: mono dead after switch");
    check(h.configure(44100.0, 512, 2), "rate switch: stereo configure failed");
    check(h.run(4096, InputMode::Sine) > 0.01, "rate switch: stereo dead after switch");
}

void testEndpointRenders()
{
    std::printf("[test] all-endpoints renders stay bounded\n");
    for (int which = 0; which < 2; ++which)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        for (auto* p : h.proc.getParameters())
            p->setValueNotifyingHost(which == 0 ? 0.0f : 1.0f);
        h.settleSeconds(0.2);
        const double rms = h.run(22050, InputMode::Noise);
        check(h.finite && h.peak <= 2.0,
              which == 0 ? "min endpoints: unbounded" : "max endpoints: unbounded");
        std::printf("  [note] %s-endpoints peak = %.4f (rms %.4f)\n",
                    which == 0 ? "min" : "max", h.peak, rms);
    }
}

void testRenderAfterStateLoad()
{
    std::printf("[test] render after state load stays alive\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setRaw("pre_delay", 41.0);
    h.setRaw("decay", 6.5);
    h.setRaw("mix", 100.0);
    h.setRaw("card", 2.5);
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    h.settleSeconds(0.2);
    const double rms = h.run(8192, InputMode::Sine);
    check(h.finite && rms > 0.01, "state load: engine dead afterwards");
    check(h.proc.hasEditor(), "hasEditor() must be true");
    check(h.proc.getNumPrograms() == 1, "getNumPrograms() must be 1");
    check(h.proc.getProgramName(0) == "Default", "program name must be \"Default\"");
    check(h.proc.supportsDoublePrecisionProcessing(), "double precision must be supported");
}

} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;

    testParameterRecord();
    testMixZeroExact();
    testSilenceUnderAutomation();
    testPreDelayAndEarly();
    testWashSmearing();
    testDampingHigh();
    testDecayGate(false);
    testDecayGate(true);
    testCardsMorph();
    testModAndMineralAudible();
    testWorstCaseBounded(44100.0);
    testWorstCaseBounded(96000.0);
    testWorstCaseBounded(192000.0);
    testWorstCaseBounded(8000.0);
    testHostileInput();
    testDcBehaviour();
    testPartitionInvariance();
    testOversizedAndZeroBlocks();
    testResetEqualsFresh();
    testStateRoundTrip();
    testNoAllocationInProcessBlock();
    testAutomationFuzz(rounds);
    testMonoLayout();
    testDefaultRenderAlive();
    testBusDisabled();
    testRateSwitchSameInstance();
    testEndpointRenders();
    testRenderAfterStateLoad();

    std::printf("%s (%d failure(s), %d checks)\n",
                failures == 0 ? "PASS" : "FAIL", failures, checks);
    return failures == 0 ? 0 : 1;
}
