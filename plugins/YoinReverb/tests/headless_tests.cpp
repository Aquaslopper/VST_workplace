// Headless test harness for the YoinReverb plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, sample
// rate / block size churn, double precision, hostile input. Every phase
// asserts finite, bounded output (AGENTS.md §7: never above the ±2.0
// guard), plus the behaviours recorded in DESIGN.md: parameter record,
// impulse response (early taps, FDN onset, tail energy decay), the
// decay-to-silence gate, bit-exact mix-0 dry, exact digital silence at
// silence-in, settled DC ~ 0, every parameter audibly moving a render,
// card morphing, partition invariance, and reset-equals-fresh.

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

enum class InputMode { Sine, Silence, Impulse, Dc, Noise, NoiseMono, Hostile };

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int preparedBlock = 512;
    double phaseL = 0.0;
    double phaseR = 0.0;
    double monoCache = 0.0;
    std::uint64_t sampleIndex = 0;
    std::mt19937 rng { 0x5EEDu };
    juce::MidiBuffer midi;

    int impulseAt = -1;
    double dcValue = 0.5;
    double peak = 0.0;
    bool finite = true;

    std::map<std::string, juce::AudioParameterFloat*> byId;
    std::map<std::string, juce::AudioParameterChoice*> choiceById;

    void indexParams()
    {
        byId.clear();
        choiceById.clear();
        for (auto* p : proc.getParameters())
        {
            if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(p))
                byId[floatParam->paramID.toStdString()] = floatParam;
            else if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(p))
                choiceById[choiceParam->paramID.toStdString()] = choiceParam;
        }
    }

    void setCardIndex(int index)
    {
        auto* choice = choiceById["card"];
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
            case InputMode::NoiseMono:
            {
                if (channel == 0)
                {
                    std::uniform_real_distribution<double> dist(-1.0, 1.0);
                    monoCache = dist(rng);
                }
                return monoCache;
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
    check(h.byId.size() == 13, "expected 13 float parameters with IDs");

    const ParamExpectation expectations[] = {
        { "predelay",   0.0f,   100.0f, 0.1f,  32.0f, true,  30.0f, 0.06f },
        { "early",     -60.0f,    6.0f, 0.1f,  -6.0f, false,  0.0f, 0.0f },
        { "edge",        0.0f,  100.0f, 0.1f,  40.0f, false,  0.0f, 0.0f },
        { "wash",        0.0f,  100.0f, 0.1f,  64.0f, false,  0.0f, 0.0f },
        { "decay",       0.5f,   12.0f, 0.1f,   3.8f, true,   3.0f, 0.06f },
        { "size",       20.0f,  120.0f, 0.1f,  55.0f, false,  0.0f, 0.0f },
        { "damphigh",  -12.0f,    0.0f, 0.1f,  -3.2f, false,  0.0f, 0.0f },
        { "dampmid",   -12.0f,    0.0f, 0.1f,  -1.0f, false,  0.0f, 0.0f },
        { "damplow",   -12.0f,    0.0f, 0.1f,  -0.5f, false,  0.0f, 0.0f },
        { "pigment",     0.0f,  100.0f, 0.1f,  28.0f, false,  0.0f, 0.0f },
        { "moddepth",    0.0f,  100.0f, 0.1f,  22.0f, false,  0.0f, 0.0f },
        { "modrate",     0.05f,  4.0f, 0.01f,  0.42f, true,   0.5f, 0.006f },
        { "mix",         0.0f,  100.0f, 0.1f,  62.0f, false,  0.0f, 0.0f },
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
    check(near(h.byId["predelay"]->getNormalisableRange().convertFrom0to1(0.25f), 9.0, 0.25),
          "predelay: quarter-knob curve value");
    check(near(h.byId["predelay"]->getNormalisableRange().convertFrom0to1(0.75f), 60.67, 0.3),
          "predelay: three-quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.25f), 1.0435, 0.01),
          "decay: quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.75f), 6.6042, 0.02),
          "decay: three-quarter-knob curve value");
    check(near(h.byId["modrate"]->getNormalisableRange().convertFrom0to1(0.25f), 0.1013, 0.002),
          "modrate: quarter-knob curve value");
    check(near(h.byId["modrate"]->getNormalisableRange().convertFrom0to1(0.75f), 1.6535, 0.005),
          "modrate: three-quarter-knob curve value");

    // Card choice record (DESIGN.md).
    auto* card = h.choiceById.count("card") == 1 ? h.choiceById["card"] : nullptr;
    check(card != nullptr, "card: choice parameter missing");
    if (card != nullptr)
    {
        check(card->choices.size() == 12, "card: expected 12 choices");
        check(card->getIndex() == 10, "card: default index must be 10 (Nov Yanagi)");
        check(card->choices[0] == "Jan - Matsu (Pine & Crane)", "card: first choice");
        check(card->choices[10] == "Nov - Yanagi (Willow in Rain)", "card: default choice");
        check(card->choices[11] == "Dec - Kiri (Paulownia)", "card: last choice");
    }

    // String round-trips: host text must parse back to (nearly) the same value.
    struct RoundTrip { const char* id; float value; float tolerance; };
    const RoundTrip roundTrips[] = {
        { "predelay", 0.0f, 0.06f }, { "predelay", 32.0f, 0.06f }, { "predelay", 100.0f, 0.06f },
        { "early", -60.0f, 0.06f }, { "early", -6.0f, 0.06f }, { "early", 6.0f, 0.06f },
        { "edge", 0.0f, 0.6f }, { "edge", 40.0f, 0.6f }, { "edge", 100.0f, 0.6f },
        { "wash", 64.0f, 0.6f }, { "wash", 100.0f, 0.6f },
        { "decay", 0.5f, 0.06f }, { "decay", 3.8f, 0.06f }, { "decay", 12.0f, 0.06f },
        { "size", 20.0f, 0.6f }, { "size", 55.0f, 0.6f }, { "size", 120.0f, 0.6f },
        { "damphigh", -12.0f, 0.06f }, { "damphigh", -3.2f, 0.06f }, { "damphigh", 0.0f, 0.06f },
        { "dampmid", -1.0f, 0.06f }, { "damplow", -0.5f, 0.06f },
        { "pigment", 28.0f, 0.6f }, { "pigment", 100.0f, 0.6f },
        { "moddepth", 22.0f, 0.6f },
        { "modrate", 0.05f, 0.006f }, { "modrate", 0.42f, 0.006f }, { "modrate", 4.0f, 0.006f },
        { "mix", 0.0f, 0.6f }, { "mix", 62.0f, 0.6f }, { "mix", 100.0f, 0.6f },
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

void testImpulseResponse()
{
    std::printf("[test] impulse response: early taps, FDN onset, decaying tail\n");
    Host h;
    h.indexParams();
    check(h.configure(44100.0, 512), "configure failed");
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.settleSeconds(0.6);

    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(44100, InputMode::Impulse, &out);
    h.impulseAt = -1;
    check(h.finite, "impulse: non-finite output");

    const int numLeft = static_cast<int>(out.size()) / 2;
    auto windowStats = [&](int from, int to, double& peakOut, double& rmsOut)
    {
        double peak = 0.0;
        double sum = 0.0;
        long count = 0;
        for (int i = from; i < to && i < numLeft; ++i)
        {
            const double a = std::abs(static_cast<double>(out[static_cast<size_t>(2 * i)]));
            peak = std::max(peak, a);
            sum += a * a;
            ++count;
        }
        peakOut = peak;
        rmsOut = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
    };

    // Pure wet at Mix 100 %: nothing before pre-delay (32 ms) + first tap.
    double silentPeak = 0.0, silentRms = 0.0;
    windowStats(16, 1300, silentPeak, silentRms);
    check(silentPeak < 1e-4, "impulse: wet signal leaked before the first early tap");

    // First early tap window: 32 ms pre-delay + 2.7 ms tap ≈ sample 1530.
    double earlyPeak = 0.0, earlyRms = 0.0;
    windowStats(1400, 1750, earlyPeak, earlyRms);
    check(earlyPeak > 0.005, "impulse: no early reflection near 35 ms (peak "
          + std::to_string(earlyPeak) + ")");

    // FDN tail present and decaying in energy between 0.1-0.35 s and 0.75-1.0 s.
    double tailPeak1 = 0.0, tailRms1 = 0.0, tailPeak2 = 0.0, tailRms2 = 0.0;
    windowStats(4410, 15435, tailPeak1, tailRms1);
    windowStats(33075, 44100, tailPeak2, tailRms2);
    check(tailPeak1 > 0.01, "impulse: FDN tail missing (peak " + std::to_string(tailPeak1) + ")");
    check(tailRms2 < tailRms1, "impulse: tail energy not decaying (rms "
          + std::to_string(tailRms1) + " -> " + std::to_string(tailRms2) + ")");
}

void testDecayToSilence()
{
    std::printf("[test] decay-to-silence gate (decay 0.5 s, Mar card)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("decay", 0.5);
    h.setRaw("mix", 100.0);
    h.setRaw("early", -60.0);
    h.setRaw("predelay", 0.0);
    h.setCardIndex(2); // Mar Sakura, near-neutral macro
    h.settleSeconds(0.8);

    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(176400, InputMode::Impulse, &out); // 4 s
    h.impulseAt = -1;
    check(h.finite, "decay gate: non-finite");

    const int numLeft = static_cast<int>(out.size()) / 2;
    double tailPeak = 0.0;
    for (int i = numLeft - 22050; i < numLeft; ++i)
        tailPeak = std::max(tailPeak, std::abs(static_cast<double>(out[static_cast<size_t>(2 * i)])));
    std::printf("  [note] last-0.5s peak after impulse = %.3g\n", tailPeak);
    // Pre-registered in DESIGN.md: < 1e-3 required.
    check(tailPeak < 1e-3, "decay gate: tail did not decay to silence");
}

void testMixZeroExact()
{
    std::printf("[test] mix 0 %% is bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 0.0);
    h.setRaw("predelay", 100.0);
    h.setRaw("wash", 100.0);
    h.setRaw("pigment", 100.0);
    h.setCardIndex(7);
    h.settleSeconds(0.8);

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

void testSilenceExactAtMax()
{
    std::printf("[test] silence in => bit-exact silence out at max textures\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("wash", 100.0);
    h.setRaw("pigment", 100.0);
    h.setRaw("moddepth", 100.0);
    h.setRaw("modrate", 4.0);
    h.setRaw("decay", 12.0);
    h.setCardIndex(7);
    h.settleSeconds(0.8);

    std::vector<float> out;
    h.run(44100, InputMode::Silence, &out);
    bool allZero = true;
    for (float v : out)
        if (v != 0.0f)
            allZero = false;
    check(allZero, "silence in at max textures: engine self-sustained");
    check(h.finite, "silence test: non-finite");
}

void testDcBehaviour()
{
    std::printf("[test] DC behaviour at Mix 100 %% (settled wet mean ~ 0)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("decay", 8.0);
    h.dcValue = 0.5;
    h.settleSeconds(0.5);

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
    std::printf("  [note] settled wet DC mean = %.5f\n", mean);
    // Pre-registered in DESIGN.md: |mean| <= 0.05 required.
    check(near(mean, 0.0, 0.05), "DC: settled wet mean is " + std::to_string(mean));
}

std::vector<float> renderWith(const std::map<const char*, double>& overrides, int cardIndex,
                              InputMode mode, int samples, bool impulse = false)
{
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (const auto& [id, v] : overrides)
        h.setRaw(id, v);
    h.setCardIndex(cardIndex);
    h.settleSeconds(0.8);
    h.resetInputState();
    if (impulse)
        h.impulseAt = 0;
    std::vector<float> out;
    h.run(samples, mode, &out);
    h.impulseAt = -1;
    check(h.finite && h.peak <= 2.0, "audible-render: unbounded/non-finite");
    return out;
}

double relativeDiff(const std::vector<float>& a, const std::vector<float>& b, const char* label)
{
    const size_t n = std::min(a.size(), b.size());
    double energy = 0.0;
    double diff = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        energy += static_cast<double>(a[i]) * static_cast<double>(a[i]);
        const double d = static_cast<double>(b[i]) - static_cast<double>(a[i]);
        diff += d * d;
    }
    const double rel = energy > 0.0 ? std::sqrt(diff / energy) : 0.0;
    std::printf("  [note] %-12s relative difference = %.4f\n", label, rel);
    return rel;
}

void testEveryParameterAudible()
{
    std::printf("[test] every parameter audibly moves a render (no dead knobs)\n");
    const int mar = 2;
    const int jan = 0;
    const int aug = 7;

    // Pre-delay: early-path impulse timing moves by the full knob travel.
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "early", 6.0 }, { "decay", 0.5 }, { "predelay", 0.0 } },
                                  mar, InputMode::Impulse, 22050, true);
        const auto b = renderWith({ { "mix", 100.0 }, { "early", 6.0 }, { "decay", 0.5 }, { "predelay", 80.0 } },
                                  mar, InputMode::Impulse, 22050, true);
        check(relativeDiff(a, b, "predelay") > 0.20, "predelay: 0 vs 80 ms barely differs");
    }
    // Early level.
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "early", -60.0 }, { "predelay", 0.0 } },
                                  mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "early", 6.0 }, { "predelay", 0.0 } },
                                  mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "early") > 0.05, "early: -60 vs +6 dB barely differs");
    }
    // Edge (tap shadowing), early path emphasised.
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "early", 6.0 }, { "decay", 0.5 }, { "edge", 0.0 }, { "predelay", 0.0 } },
                                  mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "early", 6.0 }, { "decay", 0.5 }, { "edge", 100.0 }, { "predelay", 0.0 } },
                                  mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "edge") > 0.02, "edge: 0 vs 100 % barely differs");
    }
    // Wash (input diffuser density).
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "wash", 0.0 } }, mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "wash", 100.0 } }, mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "wash") > 0.05, "wash: 0 vs 100 % barely differs");
    }
    // Decay (tail length over 1 s).
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "decay", 0.5 } }, mar, InputMode::Noise, 44100);
        const auto b = renderWith({ { "mix", 100.0 }, { "decay", 8.0 } }, mar, InputMode::Noise, 44100);
        check(relativeDiff(a, b, "decay") > 0.05, "decay: 0.5 vs 8 s barely differs");
    }
    // Size (line lengths).
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "size", 20.0 } }, mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "size", 120.0 } }, mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "size") > 0.05, "size: 20 vs 120 % barely differs");
    }
    // Damping bands.
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "damphigh", 0.0 } }, mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "damphigh", -12.0 } }, mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "damphigh") > 0.05, "damphigh: 0 vs -12 dB barely differs");
    }
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "dampmid", 0.0 } }, mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "dampmid", -12.0 } }, mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "dampmid") > 0.03, "dampmid: 0 vs -12 dB barely differs");
    }
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "damplow", 0.0 } }, mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "damplow", -12.0 } }, mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "damplow") > 0.02, "damplow: 0 vs -12 dB barely differs");
    }
    // Mineral pigment.
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "pigment", 0.0 } }, mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "pigment", 100.0 } }, mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "pigment") > 0.01, "pigment: 0 vs 100 % barely differs");
    }
    // Modulation depth and rate (rate exposed at full depth).
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "moddepth", 0.0 }, { "modrate", 2.0 } },
                                  mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "moddepth", 100.0 }, { "modrate", 2.0 } },
                                  mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "moddepth") > 0.01, "moddepth: 0 vs 100 % barely differs");
    }
    {
        const auto a = renderWith({ { "mix", 100.0 }, { "moddepth", 100.0 }, { "modrate", 0.05 } },
                                  mar, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 }, { "moddepth", 100.0 }, { "modrate", 4.0 } },
                                  mar, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "modrate") > 0.01, "modrate: 0.05 vs 4 Hz barely differs");
    }
    // Mix.
    {
        const auto a = renderWith({ { "mix", 0.0 } }, mar, InputMode::Noise, 8192);
        const auto b = renderWith({ { "mix", 100.0 } }, mar, InputMode::Noise, 8192);
        check(relativeDiff(a, b, "mix") > 0.05, "mix: 0 vs 100 % barely differs");
    }
    // Cards morph the macro topology.
    {
        const auto a = renderWith({ { "mix", 100.0 } }, jan, InputMode::Noise, 22050);
        const auto b = renderWith({ { "mix", 100.0 } }, aug, InputMode::Noise, 22050);
        check(relativeDiff(a, b, "card") > 0.05, "card: Jan vs Aug barely differs");
    }
}

void testStereoDampingModErLogic()
{
    std::printf("[test] round-3 regression: stereo balance, damping/mod at defaults, ER true-off\n");
    const int sr = 44100;
    auto windowRmsCh = [](const std::vector<float>& out, int ch, int from, int to)
    {
        double sum = 0.0;
        int count = 0;
        for (int i = from; i < to && 2 * i + ch < static_cast<int>(out.size()); ++i)
        {
            const double x = static_cast<double>(out[static_cast<size_t>(2 * i + ch)]);
            sum += x * x;
            ++count;
        }
        return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
    };
    auto windowCorr = [](const std::vector<float>& out, int from, int to)
    {
        double sl = 0.0, srr = 0.0, slr = 0.0;
        int count = 0;
        for (int i = from; i < to && 2 * i + 1 < static_cast<int>(out.size()); ++i)
        {
            const double l = static_cast<double>(out[static_cast<size_t>(2 * i)]);
            const double r = static_cast<double>(out[static_cast<size_t>(2 * i + 1)]);
            sl += l * l; srr += r * r; slr += l * r;
            ++count;
        }
        return (count > 0 && sl > 0.0 && srr > 0.0) ? slr / std::sqrt(sl * srr) : 0.0;
    };
    auto dftMag = [](const std::vector<float>& out, int ch, int from, int to, double freq)
    {
        double re = 0.0, im = 0.0;
        for (int i = from; i < to && 2 * i + ch < static_cast<int>(out.size()); ++i)
        {
            const double ph = 6.283185307179586 * freq * static_cast<double>(i - from) / 44100.0;
            const double x = static_cast<double>(out[static_cast<size_t>(2 * i + ch)]);
            re += x * std::cos(ph);
            im -= x * std::sin(ph);
        }
        const double n = static_cast<double>(std::max(1, to - from));
        return 2.0 * std::sqrt(re * re + im * im) / n;
    };

    // Stereo image: mono source must not collapse to one side; stereo
    // source must decorrelate between channels.
    {
        const auto mono = renderWith({ { "mix", 100.0 } }, 2, InputMode::NoiseMono, 2 * sr);
        const double rmsL = windowRmsCh(mono, 0, sr, 2 * sr);
        const double rmsR = windowRmsCh(mono, 1, sr, 2 * sr);
        std::printf("  [note] mono-in wet RMS L=%.5f R=%.5f ratio=%.3f\n",
                    rmsL, rmsR, rmsR > 0.0 ? rmsL / rmsR : 0.0);
        check(rmsL > 0.0 && rmsR > 0.0, "stereo: mono source produced silent side channel");
        const double ratio = rmsR > 0.0 ? rmsL / rmsR : 99.0;
        check(ratio > 0.70 && ratio < 1.43, "stereo: mono source image unbalanced beyond +/-3 dB");

        const auto stereo = renderWith({ { "mix", 100.0 } }, 2, InputMode::Noise, 2 * sr);
        const double corr = windowCorr(stereo, sr, 2 * sr);
        std::printf("  [note] stereo-in wet correlation = %.3f\n", corr);
        check(std::abs(corr) < 0.35, "stereo: wet channels too correlated (collapsed image)");
    }

    // Damping at its DEFAULT settings must already cut audibly per band.
    auto dampRatio = [&](const char* id, double freq)
    {
        std::map<const char*, double> neutralMap { { "mix", 100.0 }, { "decay", 6.0 }, { "predelay", 0.0 },
                                                   { "early", -60.0 }, { "damphigh", 0.0 }, { "dampmid", 0.0 },
                                                   { "damplow", 0.0 } };
        auto dampedMap = neutralMap;
        dampedMap[id] = std::string(id) == "damphigh" ? -3.2 : std::string(id) == "dampmid" ? -1.0 : -0.5;
        const auto neutral = renderWith(neutralMap, 2, InputMode::Impulse, 2 * sr, true);
        const auto damped = renderWith(dampedMap, 2, InputMode::Impulse, 2 * sr, true);
        const double m0 = dftMag(neutral, 0, sr / 3, sr + sr / 3, freq);
        const double m1 = dftMag(damped, 0, sr / 3, sr + sr / 3, freq);
        std::printf("  [note] %s default vs 0 dB @ %.0f Hz: %.6f -> %.6f (ratio %.3f)\n",
                    id, freq, m0, m1, m0 > 0.0 ? m1 / m0 : 0.0);
        return m0 > 0.0 ? m1 / m0 : 1.0;
    };
    check(dampRatio("damphigh", 8000.0) < 0.55, "damping high: default -3.2 dB does not cut 8 kHz tail");
    check(dampRatio("dampmid", 1000.0) < 0.80, "damping mid: default -1.0 dB does not cut 1 kHz tail");
    check(dampRatio("damplow", 60.0) < 0.70, "damping low: default -0.5 dB does not cut 60 Hz tail");

    // Modulation at its DEFAULT depth/rate must already move the render.
    {
        const auto noMod = renderWith({ { "mix", 100.0 }, { "decay", 8.0 }, { "predelay", 0.0 },
                                        { "moddepth", 0.0 } }, 2, InputMode::Sine, 2 * sr);
        const auto defMod = renderWith({ { "mix", 100.0 }, { "decay", 8.0 }, { "predelay", 0.0 },
                                         { "moddepth", 22.0 }, { "modrate", 0.42 } }, 2, InputMode::Sine, 2 * sr);
        check(relativeDiff(noMod, defMod, "mod-def") > 0.20,
              "modulation: default depth 22 % barely differs from depth 0");
    }

    // Early-level floor must be a true off (pre-FDN window), default alive.
    {
        const auto off = renderWith({ { "mix", 100.0 }, { "decay", 0.5 }, { "size", 120.0 },
                                      { "predelay", 0.0 }, { "early", -60.0 } }, 2, InputMode::Impulse, sr / 2, true);
        const auto def = renderWith({ { "mix", 100.0 }, { "decay", 0.5 }, { "size", 120.0 },
                                      { "predelay", 0.0 }, { "early", -6.0 } }, 2, InputMode::Impulse, sr / 2, true);
        const int from = static_cast<int>(0.004 * sr), to = static_cast<int>(0.026 * sr);
        const double rmsOff = windowRmsCh(off, 0, from, to);
        const double rmsDef = windowRmsCh(def, 0, from, to);
        std::printf("  [note] ER pre-FDN window RMS: -60 dB=%.6f  -6 dB=%.6f\n", rmsOff, rmsDef);
        check(rmsDef > 0.0, "early: default level produced no early reflections");
        check(rmsOff < rmsDef * 0.05, "early: -60 dB floor is not effectively off");
    }
}

void testWorstCaseBounded(double sampleRate)
{
    std::printf("[test] worst-case bounded at %.0f Hz\n", sampleRate);
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setRaw("predelay", 100.0);
    h.setRaw("early", 6.0);
    h.setRaw("edge", 0.0);
    h.setRaw("wash", 100.0);
    h.setRaw("decay", 12.0);
    h.setRaw("size", 120.0);
    h.setRaw("damphigh", 0.0);
    h.setRaw("dampmid", 0.0);
    h.setRaw("damplow", 0.0);
    h.setRaw("pigment", 100.0);
    h.setRaw("moddepth", 100.0);
    h.setRaw("modrate", 4.0);
    h.setRaw("mix", 100.0);
    h.setCardIndex(7); // Aug Susuki: longest effective tail/size
    h.settleSeconds(0.8);

    const int blocks = static_cast<int>(sampleRate / 512);
    for (int i = 0; i < blocks; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite, "worst case: non-finite output");
    std::printf("  [note] worst-case peak at %.0f Hz = %.4f\n", sampleRate, h.peak);
    check(h.peak <= 2.0, "worst case: peak above guard");

    // Opposite corner: smallest lines, tightest card, darkest edge.
    h.setRaw("edge", 100.0);
    h.setRaw("size", 20.0);
    h.setRaw("wash", 0.0);
    h.setCardIndex(0);
    h.settleSeconds(0.8);
    for (int i = 0; i < blocks / 2; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite && h.peak <= 2.0, "worst case (opposite corner): unbounded");
}

void testHostileInput()
{
    std::printf("[test] hostile input and recovery\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("pigment", 100.0);
    h.setRaw("wash", 100.0);
    h.settleSeconds(0.3);

    for (int i = 0; i < 40; ++i)
        h.run(512, InputMode::Hostile);
    check(h.finite, "hostile: non-finite output escaped");
    check(h.peak <= 2.0, "hostile: output above guard");

    h.setRaw("pigment", 28.0);
    h.setRaw("wash", 64.0);
    h.settleSeconds(0.3);
    const double rms = h.run(22050, InputMode::Sine);
    check(rms > 0.05, "hostile: engine did not recover (rms " + std::to_string(rms) + ")");

    Host hd;
    hd.indexParams();
    hd.configure(48000.0, 512);
    hd.setAllDefaults();
    hd.setRaw("decay", 12.0);
    hd.setRaw("mix", 100.0);
    hd.settleSeconds(0.3);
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
    h.setRaw("predelay", 17.0);
    h.setRaw("wash", 55.0);
    h.setRaw("decay", 2.2);
    h.setRaw("size", 80.0);
    h.setRaw("damphigh", -2.0);
    h.setRaw("dampmid", -4.0);
    h.setRaw("damplow", -1.0);
    h.setRaw("pigment", 45.0);
    h.setRaw("moddepth", 60.0);
    h.setRaw("modrate", 0.9);
    h.setRaw("mix", 77.0);
    h.setCardIndex(5);
    h.settleSeconds(0.9);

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

    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("moddepth", 80.0);
    h.setRaw("pigment", 70.0);
    h.setCardIndex(10);
    h.settleSeconds(0.9);
    h.resetInputState();
    std::vector<double> refD;
    h.runDouble(22050, InputMode::Sine, &refD);

    Host h2;
    h2.indexParams();
    h2.configure(44100.0, 512);
    h2.setAllDefaults();
    h2.setRaw("moddepth", 80.0);
    h2.setRaw("pigment", 70.0);
    h2.setCardIndex(10);
    h2.settleSeconds(0.9);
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
    h.settleSeconds(0.3);

    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer midi;
    h.proc.processBlock(empty, midi);

    const double rms = h.run(16384, InputMode::Sine);
    check(h.finite && rms > 0.01, "oversized block: died or went silent");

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
        h.setRaw("predelay", 41.0);
        h.setRaw("wash", 80.0);
        h.setRaw("decay", 5.0);
        h.setRaw("size", 90.0);
        h.setRaw("pigment", 50.0);
        h.setRaw("moddepth", 35.0);
        h.setRaw("modrate", 1.3);
        h.setRaw("mix", 85.0);
        h.setCardIndex(5);
    };

    Host used;
    used.indexParams();
    used.configure(44100.0, 512);
    setupParams(used);
    used.settleSeconds(0.8);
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

    check(afterReprepare == freshRender, "reset-equals-fresh: renders differ");
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    const std::map<const char*, double> values = {
        { "predelay", 53.0 }, { "early", -11.0 }, { "edge", 71.0 }, { "wash", 23.0 },
        { "decay", 6.4 }, { "size", 88.0 }, { "damphigh", -7.5 }, { "dampmid", -2.5 },
        { "damplow", -4.0 }, { "pigment", 66.0 }, { "moddepth", 44.0 }, { "modrate", 1.25 },
        { "mix", 37.0 },
    };
    for (const auto& [id, v] : values)
        h.setRaw(id, v);
    h.setCardIndex(6);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);

    for (const auto& [id, p] : h.byId)
    {
        const double mid = 0.5 * (static_cast<double>(p->getNormalisableRange().start)
                                  + static_cast<double>(p->getNormalisableRange().end));
        p->setValueNotifyingHost(p->convertTo0to1(
            static_cast<float>(static_cast<double>(p->get()) > mid
                                   ? p->getNormalisableRange().start
                                   : p->getNormalisableRange().end)));
    }
    h.setCardIndex(0);
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    for (const auto& [id, v] : values)
    {
        const double tolerance = h.byId.at(id)->getNormalisableRange().interval;
        check(near(h.raw(id), v, tolerance),
              std::string("state: ") + id + " did not round-trip (got "
                  + std::to_string(h.raw(id)) + ", want " + std::to_string(v) + ")");
    }
    check(h.choiceById["card"]->getIndex() == 6, "state: card did not round-trip");

    const float before = h.raw("predelay");
    juce::MemoryBlock truncated(state.getData(), 8);
    h.proc.setStateInformation(truncated.getData(), static_cast<int>(truncated.getSize()));
    check(h.raw("predelay") == before, "state: truncated state changed a parameter");

    const char junk[] = "not xml at all";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    check(h.raw("predelay") == before, "state: corrupt bytes changed a parameter");
}

void testNoAllocationInProcessBlock()
{
    std::printf("[test] no heap allocation inside processBlock\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("pigment", 80.0);
    h.settleSeconds(0.8);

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
    const double rates[] = { 8000.0, 44100.0, 96000.0, 192000.0 };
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

        const int totalBlocks = 40 * rounds;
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
    h.settleSeconds(0.5);
    // 0.5 s render: a reverb tank needs time to reach steady state
    // (the 8192-sample onset window is mostly pre-delay + first
    // trips). The RMS threshold itself is unchanged.
    const double rms = h.run(22050, InputMode::Sine);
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
        h.settleSeconds(0.8);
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
    h.setRaw("decay", 2.0);
    h.setRaw("mix", 100.0);
    h.setCardIndex(4);
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    h.settleSeconds(0.8);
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
    testImpulseResponse();
    testDecayToSilence();
    testMixZeroExact();
    testSilenceExactAtMax();
    testDcBehaviour();
    testEveryParameterAudible();
    testStereoDampingModErLogic();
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

    std::printf("%s (%d failure(s), %d checks)\n",
                failures == 0 ? "PASS" : "FAIL", failures, checks);
    return failures == 0 ? 0 : 1;
}
