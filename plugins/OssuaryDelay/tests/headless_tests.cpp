// Headless test harness for the OssuaryDelay plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, sample
// rate / block size churn, double precision, hostile input. Every phase
// asserts finite, bounded output (AGENTS.md §7: never above the ±2.0
// guard), plus the specific behaviours recorded in DESIGN.md: parameter
// record, canonical-loop echo timing, bit-exact mix-0 dry, silent
// textures at zero input, partition invariance, reset-equals-fresh.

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
    std::map<std::string, juce::AudioParameterBool*> boolById;
    std::map<std::string, juce::AudioParameterChoice*> choiceById;

    void indexParams()
    {
        byId.clear();
        boolById.clear();
        choiceById.clear();
        for (auto* p : proc.getParameters())
        {
            if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(p))
                byId[floatParam->paramID.toStdString()] = floatParam;
            else if (auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(p))
                boolById[boolParam->paramID.toStdString()] = boolParam;
            else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(p))
                choiceById[choiceParam->paramID.toStdString()] = choiceParam;
        }
    }

    void setSync(bool on) { boolById["sync"]->setValueNotifyingHost(on); }
    void setDivisionIndex(int index)
    {
        auto* choice = choiceById["division"];
        choice->setValueNotifyingHost(choice->convertTo0to1(static_cast<float>(index)));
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
            // Channels share one absolute sample position (impulse/hostile modes).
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
            // Sample-major capture: the layout must not depend on block size.
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < outCh; ++c)
                    capture->push_back(buf.getSample(c, i));
        }
        peak = std::max(peak, blockPeak);
        if (peak > 2.0)
            fail("output exceeded the [-2, 2] safety guard");
        return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
    }

    // sampleIndex must equal the absolute sample position inside fillSample;
    // runT's loop above keeps it exact by advancing after each sample's fill
    // across channels (channels share one sample position).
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

    check(h.proc.getParameters().size() == 11, "expected exactly 11 parameters");
    check(h.byId.size() == 9, "expected 9 float parameters with IDs");

    const ParamExpectation expectations[] = {
        { "time",     1.0f,   2000.0f, 0.1f,  375.0f, true,  300.0f, 0.06f },
        { "feedback", 0.0f,   100.0f,  0.1f,  35.0f,  false, 0.0f,   0.0f },
        { "mix",      0.0f,   100.0f,  0.1f,  100.0f, false, 0.0f,   0.0f },
        { "lpf",      200.0f, 18000.0f, 1.0f, 6500.0f, true, 2000.0f, 0.6f },
        { "warp",     0.0f,   25.0f,   0.1f,  0.0f,   false, 0.0f,   0.0f },
        { "rate",     0.05f,  8.0f,    0.01f, 0.45f,  true,  0.8f,   0.006f },
        { "grind",    0.0f,   100.0f,  0.1f,  0.0f,   false, 0.0f,   0.0f },
        { "slice",    0.0f,   100.0f,  0.1f,  0.0f,   false, 0.0f,   0.0f },
        { "output",  -12.0f,  12.0f,   0.1f,  0.0f,   false, 0.0f,   0.0f },
    };

    for (const auto& e : expectations)
    {
        auto* p = h.byId[e.id];
        check(p != nullptr, std::string("missing parameter ") + e.id);
        if (p == nullptr)
            continue;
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
    check(near(h.byId["time"]->getNormalisableRange().convertFrom0to1(0.25f), 45.723, 0.5),
          "time: quarter-knob curve value");
    check(near(h.byId["time"]->getNormalisableRange().convertFrom0to1(0.75f), 909.548, 2.0),
          "time: three-quarter-knob curve value");
    check(near(h.byId["lpf"]->getNormalisableRange().convertFrom0to1(0.25f), 382.022, 1.0),
          "lpf: quarter-knob curve value");
    check(near(h.byId["lpf"]->getNormalisableRange().convertFrom0to1(0.75f), 7076.96, 10.0),
          "lpf: three-quarter-knob curve value");
    check(near(h.byId["rate"]->getNormalisableRange().convertFrom0to1(0.25f), 0.121, 0.002),
          "rate: quarter-knob curve value");
    check(near(h.byId["rate"]->getNormalisableRange().convertFrom0to1(0.75f), 3.034, 0.01),
          "rate: three-quarter-knob curve value");

    // Sync latch + division choice record (DESIGN.md).
    check(h.boolById.size() == 1 && h.boolById.count("sync") == 1, "sync: bool parameter missing");
    check(h.boolById["sync"] != nullptr && ! h.boolById["sync"]->get(), "sync: default must be off");
    auto* division = h.choiceById.count("division") == 1 ? h.choiceById["division"] : nullptr;
    check(division != nullptr, "division: choice parameter missing");
    if (division != nullptr)
    {
        check(division->choices.size() == 21, "division: expected 21 choices");
        check(division->getIndex() == 3, "division: default index must be 3 (1/4)");
        check(division->getCurrentChoiceName() == "1/4", "division: default choice must be 1/4");
        check(division->choices[0] == "1/2", "division: first choice");
        check(division->choices[4] == "1/4T", "division: triplet choice");
        check(division->choices[5] == "1/4.", "division: dotted choice");
        check(division->choices[20] == "1/128.", "division: last choice");
    }

    // Feedback-delay rule: the feedback parameter stops at unity (DSP_RULES.md §7).
    check(near(h.byId["feedback"]->getNormalisableRange().end, 100.0, 1e-6),
          "feedback: maximum is 100 %");

    // String round-trips: host text must parse back to (nearly) the same value.
    struct RoundTrip { const char* id; float value; float tolerance; };
    const RoundTrip roundTrips[] = {
        { "time", 1.0f, 0.06f }, { "time", 375.0f, 0.06f }, { "time", 1500.0f, 6.0f }, { "time", 2000.0f, 6.0f },
        { "feedback", 0.0f, 0.6f }, { "feedback", 35.0f, 0.6f }, { "feedback", 100.0f, 0.6f },
        { "mix", 40.0f, 0.6f },
        { "lpf", 200.0f, 0.6f }, { "lpf", 6500.0f, 6.0f }, { "lpf", 18000.0f, 6.0f },
        { "warp", 0.0f, 0.06f }, { "warp", 12.5f, 0.06f }, { "warp", 25.0f, 0.06f },
        { "rate", 0.05f, 0.006f }, { "rate", 0.45f, 0.006f }, { "rate", 8.0f, 0.006f },
        { "grind", 100.0f, 0.6f }, { "slice", 100.0f, 0.6f },
        { "output", -12.0f, 0.06f }, { "output", 0.0f, 0.06f }, { "output", 12.0f, 0.06f },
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

void testImpulseEcho()
{
    std::printf("[test] impulse echo timing/amplitude\n");
    Host h;
    h.indexParams();
    check(h.configure(44100.0, 512), "configure failed");
    h.setAllDefaults();
    h.setRaw("time", 100.0);
    h.setRaw("feedback", 0.0);
    h.setRaw("mix", 100.0);
    h.setRaw("lpf", 18000.0);
    h.settleSeconds(0.5); // let the 20 Hz delay glide and ramps converge

    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(44100, InputMode::Impulse, &out);
    h.impulseAt = -1;
    check(h.finite, "impulse: non-finite output");

    // Capture is sample-major: left channel sample i is out[2*i].
    const int numLeft = static_cast<int>(out.size()) / 2;
    auto windowPeak = [&](int from, int to, int& argmax)
    {
        double peak = 0.0;
        argmax = -1;
        for (int i = from; i < to && i < numLeft; ++i)
        {
            const double a = std::abs(static_cast<double>(out[static_cast<size_t>(2 * i)]));
            if (a > peak) { peak = a; argmax = i; }
        }
        return peak;
    };

    // Pure wet at Mix 100 %: the dry impulse itself must not pass at t=0.
    check(!out.empty() && out[0] == 0.0f, "impulse: dry signal leaked at Mix 100 %");

    int echoAt = -1;
    const double echoPeak = windowPeak(4000, 5000, echoAt);
    check(echoPeak > 0.5, "impulse: no echo near 100 ms (peak " + std::to_string(echoPeak) + ")");
    check(echoAt >= 4404 && echoAt <= 4416,
          "impulse: echo at wrong sample " + std::to_string(echoAt) + " (expected ~4410)");

    int strayAt = -1;
    const double strayPeak = windowPeak(16, 4000, strayAt);
    check(strayPeak < 1e-4, "impulse: output before the echo is not clean");
    // The 15 Hz DC blocker rings after the echo blip (decaying over ~50 ms);
    // well past that decay, a 0 %-feedback tail must be digital silence.
    const double tailPeak = windowPeak(20000, numLeft, strayAt);
    check(tailPeak < 1e-4, "impulse: feedback is 0 %, settled tail must be silent");

    // With feedback the first repeat must be quieter than the first echo.
    h.setRaw("feedback", 50.0);
    h.settleSeconds(0.2);
    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out2;
    h.run(16384, InputMode::Impulse, &out2);
    h.impulseAt = -1;
    const int half2 = static_cast<int>(out2.size()) / 2;
    double firstPeak = 0.0, secondPeak = 0.0;
    for (int i = 4000; i < 5000 && i < half2; ++i)
        firstPeak = std::max(firstPeak, std::abs(static_cast<double>(out2[static_cast<size_t>(2 * i)])));
    for (int i = 8400; i < 9400 && i < half2; ++i)
        secondPeak = std::max(secondPeak, std::abs(static_cast<double>(out2[static_cast<size_t>(2 * i)])));
    check(secondPeak > 0.05 && secondPeak < firstPeak,
          "impulse: feedback repeat missing or louder than first echo");
}

void testMixZeroExact()
{
    std::printf("[test] mix 0 %% is bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 0.0);
    h.setRaw("feedback", 100.0);
    h.setRaw("warp", 25.0);
    h.setRaw("grind", 100.0);
    h.setRaw("slice", 100.0);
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

void testTexturesSilentAtZero()
{
    std::printf("[test] textures inject nothing at silence / zero feedback\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("warp", 25.0);
    h.setRaw("rate", 8.0);
    h.setRaw("grind", 100.0);
    h.setRaw("slice", 100.0);

    h.setRaw("feedback", 100.0);
    h.settleSeconds(0.3);
    std::vector<float> out;
    h.run(44100, InputMode::Silence, &out);
    bool allZero = true;
    for (float v : out)
        if (v != 0.0f)
            allZero = false;
    check(allZero, "silence in at 100 % feedback: textures self-sustained");
    check(h.finite, "silence test: non-finite");

    h.setRaw("feedback", 0.0);
    h.settleSeconds(0.3);
    out.clear();
    h.run(22050, InputMode::Silence, &out);
    allZero = true;
    for (float v : out)
        if (v != 0.0f)
            allZero = false;
    check(allZero, "silence in at 0 % feedback: textures self-sustained");
}

void testDcBehaviour()
{
    std::printf("[test] DC behaviour at 1 ms / 100 %% feedback\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("time", 1.0);
    h.setRaw("feedback", 100.0);
    h.setRaw("mix", 100.0);
    h.setRaw("warp", 25.0);
    h.setRaw("rate", 8.0);
    h.setRaw("grind", 100.0);
    h.setRaw("slice", 100.0);
    h.dcValue = 0.5;
    h.settleSeconds(0.2);

    std::vector<float> tail;
    for (int i = 0; i < 4; ++i)
    {
        std::vector<float> block;
        h.run(22050, InputMode::Dc, &block);
        if (i == 3)
            tail = block;
    }
    check(h.finite, "DC: non-finite output");
    check(h.peak <= 2.0, "DC: output above guard");

    double mean = 0.0;
    for (float v : tail)
        mean += v;
    mean /= static_cast<double>(tail.empty() ? 1 : tail.size());
    // Mix is 100 % (pure wet here): the in-loop DC blocker removes the DC,
    // so the settled wet mean must be ~0, not the dry 0.5.
    check(near(mean, 0.0, 0.05), "DC: settled wet mean is " + std::to_string(mean));
}

void testWorstCaseBounded(double sampleRate)
{
    std::printf("[test] worst-case bounded at %.0f Hz\n", sampleRate);
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setRaw("time", 1.0);
    h.setRaw("feedback", 100.0);
    h.setRaw("mix", 100.0);
    h.setRaw("lpf", 18000.0);
    h.setRaw("warp", 25.0);
    h.setRaw("rate", 8.0);
    h.setRaw("grind", 100.0);
    h.setRaw("slice", 100.0);
    h.settleSeconds(0.1);

    const int blocks = static_cast<int>(sampleRate / 512);
    for (int i = 0; i < blocks; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite, "worst case: non-finite output");
    std::printf("  [note] worst-case peak at %.0f Hz = %.4f\n", sampleRate, h.peak);
    check(h.peak <= 2.0, "worst case: peak above guard");

    // 2 s delay at 100 % feedback must also stay bounded (shorter run).
    h.setRaw("time", 2000.0);
    h.settleSeconds(0.05);
    for (int i = 0; i < blocks / 2; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite && h.peak <= 2.0, "worst case (2 s): unbounded");
}

void testHostileInput()
{
    std::printf("[test] hostile input and recovery\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("feedback", 80.0);
    h.setRaw("mix", 100.0);
    h.setRaw("grind", 100.0);
    h.setRaw("slice", 100.0);
    h.setRaw("warp", 25.0);
    h.settleSeconds(0.2);

    for (int i = 0; i < 40; ++i)
        h.run(512, InputMode::Hostile);
    check(h.finite, "hostile: non-finite output escaped");
    check(h.peak <= 2.0, "hostile: output above guard");

    // Recovery probe: neutral textures and a short delay, so the check
    // measures the wet loop itself. (At Mix 100 % there is no dry path
    // under the crossfade law; the previous probe only ever measured the
    // dry bypass sailing past the maxed textures.)
    h.setRaw("grind", 0.0);
    h.setRaw("slice", 0.0);
    h.setRaw("warp", 0.0);
    h.setRaw("time", 50.0);
    h.setRaw("feedback", 35.0);
    h.settleSeconds(0.1);

    const double rms = h.run(22050, InputMode::Sine);
    check(rms > 0.05, "hostile: engine did not recover (rms " + std::to_string(rms) + ")");

    // Double-precision path under the same abuse.
    Host hd;
    hd.indexParams();
    hd.configure(48000.0, 512);
    hd.setAllDefaults();
    hd.setRaw("feedback", 100.0);
    hd.setRaw("mix", 100.0);
    hd.setRaw("time", 1.0);
    hd.settleSeconds(0.1);
    for (int i = 0; i < 20; ++i)
        hd.runDouble(512, InputMode::Hostile);
    check(hd.finite && hd.peak <= 2.0, "hostile (double): unbounded/non-finite");
    const double rmsd = hd.runDouble(22050, InputMode::Sine);
    check(rmsd > 0.05, "hostile (double): engine did not recover");
}

std::vector<float> renderWithBlockSize(int blockSize, double sampleRate, double seconds, bool interleaveEmpty)
{
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setRaw("time", 123.0);
    h.setRaw("feedback", 60.0);
    h.setRaw("mix", 80.0);
    h.setRaw("warp", 10.0);
    h.setRaw("rate", 0.45);
    h.setRaw("grind", 60.0);
    h.setRaw("slice", 40.0);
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
        check(out == reference,
              "partition: block size " + std::to_string(blockSize) + " does not null against 512");
    }
    const auto withEmpty = renderWithBlockSize(512, 44100.0, 1.0, true);
    check(withEmpty == reference, "partition: interleaved zero-length blocks changed the render");

    // Double precision partitions identically too.
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("warp", 10.0);
    h.setRaw("grind", 50.0);
    h.settleSeconds(0.3);
    h.resetInputState();
    std::vector<double> refD;
    h.runDouble(22050, InputMode::Sine, &refD);

    Host h2;
    h2.indexParams();
    h2.configure(44100.0, 512);
    h2.setAllDefaults();
    h2.setRaw("warp", 10.0);
    h2.setRaw("grind", 50.0);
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
    check(outD == refD, "partition (double): block size 7 does not match block 22050 render");
}

void testOversizedAndZeroBlocks()
{
    std::printf("[test] oversized and zero-length blocks (B4)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("time", 50.0); // shorter than the render window below (Mix 100 % = pure wet)
    h.settleSeconds(0.1);

    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer midi;
    h.proc.processBlock(empty, midi); // must be a harmless no-op

    const double rms = h.run(16384, InputMode::Sine); // >> prepared block size
    check(h.finite && rms > 0.05, "oversized block: died or went silent");

    juce::AudioBuffer<double> emptyD(2, 0);
    h.proc.processBlock(emptyD, midi);
    const double rmsd = h.runDouble(8192, InputMode::Sine);
    check(h.finite && rmsd > 0.05, "oversized double block: died or went silent");
}

void testResetEqualsFresh()
{
    std::printf("[test] prepare/reset equals fresh instance\n");
    auto setupParams = [](Host& h)
    {
        h.setAllDefaults();
        h.setRaw("time", 250.0);
        h.setRaw("feedback", 70.0);
        h.setRaw("mix", 90.0);
        h.setRaw("warp", 8.0);
        h.setRaw("grind", 40.0);
        h.setRaw("slice", 30.0);
        h.setRaw("rate", 1.7);
    };

    Host used;
    used.indexParams();
    used.configure(44100.0, 512);
    setupParams(used);
    used.settleSeconds(0.2);
    used.run(22050, InputMode::Noise);
    used.configure(44100.0, 512); // re-prepare: must reset to fresh state
    used.resetInputState();
    std::vector<float> afterReprepare;
    used.run(11025, InputMode::Sine, &afterReprepare);

    Host fresh;
    fresh.indexParams();
    setupParams(fresh);
    fresh.configure(44100.0, 512); // params set before prepare: smoothers init from them
    fresh.resetInputState();
    std::vector<float> freshRender;
    fresh.run(11025, InputMode::Sine, &freshRender);

    check(afterReprepare == freshRender, "reset-equals-fresh: renders differ");
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    const std::map<const char*, double> values = {
        { "time", 321.0 }, { "feedback", 77.0 }, { "mix", 63.0 }, { "lpf", 3200.0 },
        { "warp", 9.0 }, { "rate", 2.25 }, { "grind", 55.0 }, { "slice", 44.0 }, { "output", -3.0 },
    };
    for (const auto& [id, v] : values)
        h.setRaw(id, v);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);

    // Scramble to the opposite end of every range, then restore.
    for (const auto& [id, p] : h.byId)
    {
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

    // Foreign / corrupt state must be ignored without crashing or moving params.
    const float before = h.raw("time");
    juce::MemoryBlock truncated(state.getData(), 8);
    h.proc.setStateInformation(truncated.getData(), static_cast<int>(truncated.getSize()));
    check(h.raw("time") == before, "state: truncated state changed a parameter");

    // Sync latch + division ride along in the same state.
    h.setSync(true);
    h.setDivisionIndex(7);
    juce::MemoryBlock syncState;
    h.proc.getStateInformation(syncState);
    h.setSync(false);
    h.setDivisionIndex(0);
    h.proc.setStateInformation(syncState.getData(), static_cast<int>(syncState.getSize()));
    check(h.boolById["sync"]->get(), "state: sync did not round-trip");
    check(h.choiceById["division"]->getIndex() == 7, "state: division did not round-trip");

    const char junk[] = "not xml at all";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    check(h.raw("time") == before, "state: corrupt bytes changed a parameter");
}

void testNoAllocationInProcessBlock()
{
    std::printf("[test] no heap allocation inside processBlock\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("grind", 80.0);
    h.settleSeconds(0.2); // warm-up: any lazy one-time allocation happens here

    // The trap spans only the processBlock call itself: the buffer is
    // preallocated and filled before arming.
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
    h.setRaw("feedback", 50.0);
    h.setRaw("time", 50.0);
    h.settleSeconds(0.2);
    const double rms = h.run(8192, InputMode::Sine);
    check(h.finite && rms > 0.05 && h.peak <= 2.0, "mono: died or unbounded");
}

void testDefaultRenderAlive()
{
    std::printf("[test] default render is alive and bounded\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (int i = 0; i < 60; ++i)
        h.run(512, InputMode::Sine); // warm-up: the default 375 ms wet path fills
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
    h.proc.processBlock(buf, midi); // must not crash or write garbage
}

void testRateSwitchSameInstance()
{
    std::printf("[test] sample-rate / layout switch on one instance\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("feedback", 60.0);
    h.setRaw("time", 50.0);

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
    h.setRaw("time", 90.0);
    h.setRaw("feedback", 65.0);
    h.setRaw("mix", 100.0);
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


class FakePlayHead final : public juce::AudioPlayHead
{
public:
    double bpmValue = 120.0;
    bool bpmEngaged = true;

    juce::Optional<juce::AudioPlayHead::PositionInfo> getPosition() const override
    {
        juce::AudioPlayHead::PositionInfo info;
        if (bpmEngaged)
            info.setBpm(bpmValue);
        return info;
    }
};

int impulseEchoArgmax(Host& h, int from, int to)
{
    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(to + 4096, InputMode::Impulse, &out);
    h.impulseAt = -1;
    double peak = 0.0;
    int argmax = -1;
    const int numLeft = static_cast<int>(out.size()) / 2;
    for (int i = from; i < to && i < numLeft; ++i)
    {
        const double a = std::abs(static_cast<double>(out[static_cast<size_t>(2 * i)]));
        if (a > peak) { peak = a; argmax = i; }
    }
    return peak > 0.3 ? argmax : -1;
}

void testTempoSync()
{
    std::printf("[test] tempo sync divisions + fallback\n");
    FakePlayHead playHead;
    Host h;
    h.indexParams();
    h.proc.setPlayHead(&playHead);
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("feedback", 0.0);
    h.setRaw("time", 100.0); // must be ignored while sync is on

    // 1/4 at 120 BPM = 0.5 s = 22050 samples.
    h.setSync(true);
    h.setDivisionIndex(3);
    h.settleSeconds(0.5);
    int at = impulseEchoArgmax(h, 20000, 24500);
    check(at >= 22042 && at <= 22058,
          "sync 1/4 @120: echo at " + std::to_string(at) + " (expected ~22050)");

    // 1/8T at 120 BPM = 1/6 s = 7350 samples.
    h.setDivisionIndex(7);
    h.settleSeconds(0.5);
    at = impulseEchoArgmax(h, 6500, 8200);
    check(at >= 7342 && at <= 7358,
          "sync 1/8T @120: echo at " + std::to_string(at) + " (expected ~7350)");

    // Sync on but no tempo information: fall back to the free Time knob.
    playHead.bpmEngaged = false;
    h.settleSeconds(0.5);
    at = impulseEchoArgmax(h, 4000, 5000);
    check(at >= 4404 && at <= 4416,
          "sync fallback (no bpm): echo at " + std::to_string(at) + " (expected ~4410)");

    // Sync off: playhead tempo is ignored, Time knob rules.
    playHead.bpmEngaged = true;
    h.setSync(false);
    h.settleSeconds(0.5);
    at = impulseEchoArgmax(h, 4000, 5000);
    check(at >= 4404 && at <= 4416,
          "sync off: echo at " + std::to_string(at) + " (expected ~4410)");

    h.proc.setPlayHead(nullptr);
}

void testGrindAudible()
{
    std::printf("[test] grind audibly changes the loop\n");
    auto render = [](double grindPct)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("time", 50.0);
        h.setRaw("feedback", 70.0);
        h.setRaw("mix", 50.0);
        h.setRaw("lpf", 18000.0);
        h.setRaw("grind", grindPct);
        h.settleSeconds(0.3);
        std::vector<float> out;
        h.run(22050, InputMode::Sine, &out);
        return out;
    };

    const auto clean = render(0.0);
    const auto ground = render(100.0);
    check(clean.size() == ground.size() && !clean.empty(), "grind: render size mismatch");

    double cleanEnergy = 0.0, diffEnergy = 0.0;
    double cleanPeak = 0.0, groundPeak = 0.0;
    for (size_t i = 0; i < clean.size(); ++i)
    {
        cleanEnergy += static_cast<double>(clean[i]) * clean[i];
        const double d = static_cast<double>(ground[i]) - static_cast<double>(clean[i]);
        diffEnergy += d * d;
        cleanPeak = std::max(cleanPeak, std::abs(static_cast<double>(clean[i])));
        groundPeak = std::max(groundPeak, std::abs(static_cast<double>(ground[i])));
    }
    const double relativeDiff = cleanEnergy > 0.0 ? std::sqrt(diffEnergy / cleanEnergy) : 0.0;
    std::printf("  [note] grind relative difference = %.3f, peaks clean %.3f / ground %.3f\n",
                relativeDiff, cleanPeak, groundPeak);
    check(relativeDiff > 0.10, "grind: 0 % and 100 % renders are barely different");
    check(groundPeak < cleanPeak, "grind: saturated loop peaks not below clean peaks");
}

} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;

    testParameterRecord();
    testImpulseEcho();
    testMixZeroExact();
    testTexturesSilentAtZero();
    testDcBehaviour();
    testWorstCaseBounded(44100.0);
    testWorstCaseBounded(96000.0);
    testWorstCaseBounded(192000.0);
    testHostileInput();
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
    testTempoSync();
    testGrindAudible();

    std::printf("%s (%d failure(s), %d checks)\n",
                failures == 0 ? "PASS" : "FAIL", failures, checks);
    return failures == 0 ? 0 : 1;
}
