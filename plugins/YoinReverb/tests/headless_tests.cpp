// Headless test harness for the YoinReverb plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, sample
// rate / block size churn, double precision, hostile input. Every phase
// asserts finite, bounded output (AGENTS.md §7: never above the ±2.0
// guard), plus the specific behaviours recorded in DESIGN.md: parameter
// record, prime FDN table, pre-delay/ER arrival on an impulse, bit-exact
// mix-0 dry, silence-in/silence-out on every card, DC settle, decay to
// silence after excitation, per-card character, partition invariance,
// reset-equals-fresh. Thresholds here mirror DESIGN.md; never loosen a
// threshold to make a failing run pass — fix the DSP.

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
                return (impulseAt >= 0 && static_cast<std::uint64_t>(impulseAt) == sampleIndex) ? 1.0 : 0.0;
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

bool isPrimeInt(int n)
{
    if (n < 2)
        return false;
    for (int d = 2; d * d <= n; ++d)
        if (n % d == 0)
            return false;
    return true;
}

void testParameterRecord()
{
    std::printf("[test] parameter record (DESIGN.md)\n");
    Host h;
    h.indexParams();

    check(h.proc.getParameters().size() == 12, "expected exactly 12 parameters");
    check(h.byId.size() == 11, "expected 11 float parameters with IDs");

    const ParamExpectation expectations[] = {
        { "predelay",   0.0f,   200.0f,  0.1f,  15.0f,  true,  40.0f,   0.06f },
        { "early",     -48.0f,     6.0f,  0.1f,  -5.0f,  false, 0.0f,    0.0f },
        { "size",       25.0f,  200.0f,  0.1f,  100.0f, false, 0.0f,    0.0f },
        { "decay",      0.3f,   12.0f,   0.01f, 3.2f,   true,  2.5f,    0.006f },
        { "wash",       0.0f,   100.0f,  0.1f,  70.0f,  false, 0.0f,    0.0f },
        { "damping",    400.0f, 18000.0f, 1.0f, 6000.0f, true, 4000.0f, 0.6f },
        { "low",        20.0f,  500.0f,  0.1f,  120.0f, true,  100.0f,  0.06f },
        { "modulation", 0.0f,   100.0f,  0.1f,  50.0f,  false, 0.0f,    0.0f },
        { "pigment",    0.0f,   100.0f,  0.1f,  0.0f,   false, 0.0f,    0.0f },
        { "mix",        0.0f,   100.0f,  0.1f,  35.0f,  false, 0.0f,    0.0f },
        { "output",     -12.0f, 12.0f,   0.1f,  0.0f,   false, 0.0f,    0.0f },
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
    check(near(h.byId["predelay"]->getNormalisableRange().convertFrom0to1(0.25f), 8.0, 0.1),
          "predelay: quarter-knob curve value");
    check(near(h.byId["predelay"]->getNormalisableRange().convertFrom0to1(0.75f), 102.549, 0.3),
          "predelay: three-quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.25f), 0.7137, 0.002),
          "decay: quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.75f), 6.1475, 0.02),
          "decay: three-quarter-knob curve value");
    check(near(h.byId["damping"]->getNormalisableRange().convertFrom0to1(0.25f), 1136.364, 2.0),
          "damping: quarter-knob curve value");
    check(near(h.byId["damping"]->getNormalisableRange().convertFrom0to1(0.75f), 9508.872, 15.0),
          "damping: three-quarter-knob curve value");
    check(near(h.byId["low"]->getNormalisableRange().convertFrom0to1(0.25f), 33.3333, 0.1),
          "low: quarter-knob curve value");
    check(near(h.byId["low"]->getNormalisableRange().convertFrom0to1(0.75f), 248.181, 0.5),
          "low: three-quarter-knob curve value");

    // Card choice record (DESIGN.md): 12 frozen choices, Jan default.
    auto* card = h.choiceById.count("card") == 1 ? h.choiceById["card"] : nullptr;
    check(card != nullptr, "card: choice parameter missing");
    if (card != nullptr)
    {
        check(card->choices.size() == 12, "card: expected 12 choices");
        check(card->getIndex() == 0, "card: default index must be 0 (Jan - Matsu)");
        check(card->choices[0] == "Jan - Matsu (Pine & Crane)", "card: first choice");
        check(card->choices[7] == "Aug - Susuki (Pampas & Moon)", "card: August choice");
        check(card->choices[10] == "Nov - Yanagi (Willow & Rain)", "card: November choice");
        check(card->choices[11] == "Dec - Kiri (Paulownia & Phoenix)", "card: last choice");
    }

    // FDN prime table: 16 distinct primes (pairwise coprime).
    {
        bool allPrime = true;
        bool allDistinct = true;
        for (size_t i = 0; i < PluginProcessor::kPrimeLengths44.size(); ++i)
        {
            const double v = PluginProcessor::kPrimeLengths44[i];
            const int iv = static_cast<int>(v);
            if (!near(v, static_cast<double>(iv), 1e-9) || !isPrimeInt(iv))
                allPrime = false;
            for (size_t j = i + 1; j < PluginProcessor::kPrimeLengths44.size(); ++j)
                if (PluginProcessor::kPrimeLengths44[j] == v)
                    allDistinct = false;
        }
        check(PluginProcessor::kPrimeLengths44.size() == 16, "FDN: expected 16 lines");
        check(allPrime, "FDN: every base length must be prime");
        check(allDistinct, "FDN: base lengths must be distinct");
    }

    // Card factor bounds used by the buffer-size and loop-energy arguments.
    {
        double maxLen = 0.0, maxDecay = 0.0, maxDamp = 0.0, maxMod = 0.0;
        for (const auto& c : PluginProcessor::kCards)
        {
            maxLen = std::max(maxLen, c.lengthScale);
            maxDecay = std::max(maxDecay, c.decayScale);
            maxDamp = std::max(maxDamp, c.dampingScale);
            maxMod = std::max(maxMod, c.modulationScale);
            check(c.lengthScale >= 0.8 && c.lengthScale <= 1.25, "card table: lengthScale out of recorded bounds");
            check(c.washAdd >= -0.20 && c.washAdd <= 0.30, "card table: washAdd out of recorded bounds");
            check(c.earlyScale >= 0.65 && c.earlyScale <= 1.15, "card table: earlyScale out of recorded bounds");
        }
        check(near(maxLen, 1.20, 1e-9), "card table: max lengthScale must be 1.20 (Nov)");
        check(near(maxDecay, 1.30, 1e-9), "card table: max decayScale must be 1.30 (Aug)");
        check(maxDamp <= 1.30 && maxMod <= 1.90, "card table: damping/modulation maxima");
    }

    // String round-trips: host text must parse back to (nearly) the same value.
    struct RoundTrip { const char* id; float value; float tolerance; };
    const RoundTrip roundTrips[] = {
        { "predelay", 0.0f, 0.06f }, { "predelay", 15.0f, 0.06f }, { "predelay", 200.0f, 0.06f },
        { "early", -48.0f, 0.06f }, { "early", -5.0f, 0.06f }, { "early", 6.0f, 0.06f },
        { "size", 25.0f, 0.6f }, { "size", 100.0f, 0.6f }, { "size", 200.0f, 0.6f },
        { "decay", 0.3f, 0.002f }, { "decay", 3.2f, 0.002f }, { "decay", 12.0f, 0.002f },
        { "wash", 70.0f, 0.6f },
        { "damping", 400.0f, 0.6f }, { "damping", 6000.0f, 6.0f }, { "damping", 18000.0f, 6.0f },
        { "low", 20.0f, 0.6f }, { "low", 120.0f, 0.6f }, { "low", 500.0f, 0.6f },
        { "modulation", 50.0f, 0.6f }, { "pigment", 100.0f, 0.6f },
        { "mix", 35.0f, 0.6f },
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

std::vector<float> renderImpulse(Host& h, int totalSamples)
{
    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(totalSamples, InputMode::Impulse, &out);
    h.impulseAt = -1;
    return out;
}

double windowPeak(const std::vector<float>& stereo, int from, int to, int& argmax)
{
    double peak = 0.0;
    argmax = -1;
    const int numLeft = static_cast<int>(stereo.size()) / 2;
    for (int i = from; i < to && i < numLeft; ++i)
    {
        const double a = std::abs(static_cast<double>(stereo[static_cast<size_t>(2 * i)]));
        if (a > peak)
        {
            peak = a;
            argmax = i;
        }
    }
    return peak;
}

void testImpulseArrival()
{
    std::printf("[test] pre-delay / early-reflection arrival on impulse\n");
    Host h;
    h.indexParams();
    check(h.configure(44100.0, 512), "configure failed");
    h.setAllDefaults();
    h.setRaw("predelay", 40.0);
    h.setRaw("early", 6.0);
    h.setRaw("size", 100.0);
    h.setRaw("decay", 0.3);
    h.setRaw("wash", 0.0);
    h.setRaw("damping", 18000.0);
    h.setRaw("low", 20.0);
    h.setRaw("modulation", 0.0);
    h.setRaw("pigment", 0.0);
    h.setRaw("mix", 100.0);
    h.settleSeconds(0.3);

    const auto out = renderImpulse(h, 44100);
    check(h.finite, "impulse: non-finite output");

    // Pure wet: nothing may emerge before the pre-delay elapses (40 ms = 1764 samples).
    int argmax = -1;
    const double earlyPeak = windowPeak(out, 1800, 4200, argmax);
    check(earlyPeak > 0.03,
          "impulse: no early-reflection energy after pre-delay (peak " + std::to_string(earlyPeak) + ")");
    bool silentBefore = true;
    for (int i = 0; i < 1760 && i < static_cast<int>(out.size()) / 2; ++i)
        if (out[static_cast<size_t>(2 * i)] != 0.0f || out[static_cast<size_t>(2 * i + 1)] != 0.0f)
            silentBefore = false;
    check(silentBefore, "impulse: wet signal arrived before the pre-delay elapsed");

    // FDN tail beyond the ER lattice still carries energy at short decay.
    const double tailPeak = windowPeak(out, 4200, 12000, argmax);
    check(tailPeak > 0.01, "impulse: no FDN tail after the early reflections");

    // Zero pre-delay: first ER tap (~75 samples) is the first possible wet output.
    // Fresh host: reusing the previous host would measure its still-ringing tail.
    Host h0;
    h0.indexParams();
    check(h0.configure(44100.0, 512), "configure failed (0 ms case)");
    h0.setAllDefaults();
    h0.setRaw("predelay", 0.0);
    h0.setRaw("early", 6.0);
    h0.setRaw("decay", 0.3);
    h0.setRaw("wash", 0.0);
    h0.setRaw("damping", 18000.0);
    h0.setRaw("low", 20.0);
    h0.setRaw("modulation", 0.0);
    h0.setRaw("pigment", 0.0);
    h0.setRaw("mix", 100.0);
    h0.settleSeconds(0.3);
    const auto out0 = renderImpulse(h0, 22050);
    check(h0.finite, "impulse (0 ms): non-finite output");
    int at0 = -1;
    const double peak0 = windowPeak(out0, 40, 600, at0);
    check(peak0 > 0.02, "impulse (0 ms pre-delay): no prompt ER energy");
    bool silentFirst = true;
    for (int i = 0; i < 60 && i < static_cast<int>(out0.size()) / 2; ++i)
        if (out0[static_cast<size_t>(2 * i)] != 0.0f)
            silentFirst = false;
    check(silentFirst, "impulse (0 ms): wet output before the first ER tap");
}

void testMixZeroExact()
{
    std::printf("[test] mix 0 %% is bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 0.0);
    h.setRaw("decay", 12.0);
    h.setRaw("modulation", 100.0);
    h.setRaw("pigment", 100.0);
    h.setRaw("wash", 100.0);
    h.setCardIndex(10);
    h.settleSeconds(0.6);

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

void testSilenceEveryCard()
{
    std::printf("[test] silence in => silence out at maximum, every card\n");
    for (int card = 0; card < 12; ++card)
    {
        Host h;
        h.indexParams();
        h.setCardIndex(card);
        check(h.configure(44100.0, 512), "configure failed");
        h.setAllDefaults();
        h.setCardIndex(card);
        h.setRaw("predelay", 200.0);
        h.setRaw("early", 6.0);
        h.setRaw("size", 200.0);
        h.setRaw("decay", 12.0);
        h.setRaw("wash", 100.0);
        h.setRaw("damping", 400.0);
        h.setRaw("low", 500.0);
        h.setRaw("modulation", 100.0);
        h.setRaw("pigment", 100.0);
        h.setRaw("mix", 100.0);
        h.setRaw("output", 12.0);
        h.settleSeconds(0.6);

        std::vector<float> out;
        h.run(22050, InputMode::Silence, &out);
        bool allZero = true;
        for (float v : out)
            if (v != 0.0f)
                allZero = false;
        check(allZero, "silence: card " + std::to_string(card) + " self-sustained");
        check(h.finite, "silence: non-finite");
    }
}

void testDcBehaviour()
{
    std::printf("[test] DC behaviour at shortest lines / 100 %% pigment\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("predelay", 0.0);
    h.setRaw("size", 25.0);
    h.setRaw("decay", 0.3);
    h.setRaw("wash", 100.0);
    h.setRaw("damping", 18000.0);
    h.setRaw("low", 20.0);
    h.setRaw("pigment", 100.0);
    h.setRaw("mix", 100.0);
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
    check(near(mean, 0.0, 0.05), "DC: settled wet mean is " + std::to_string(mean));
}

void testDecayToSilence(double decaySeconds, int cardIndex, double silenceSeconds, const char* label)
{
    std::printf("[test] decay to silence (%s)\n", label);
    Host h;
    h.indexParams();
    h.setCardIndex(cardIndex);
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setCardIndex(cardIndex);
    h.setRaw("decay", decaySeconds);
    h.setRaw("size", 200.0);
    h.setRaw("mix", 100.0);
    h.setRaw("modulation", 50.0);
    h.setRaw("pigment", 30.0);
    h.settleSeconds(0.6);

    h.run(22050, InputMode::Noise); // 0.5 s excitation

    const int block = 4096;
    std::vector<float> firstSecond;
    std::vector<float> lastSecond;
    const int totalBlocks = static_cast<int>(silenceSeconds * 44100.0) / block;
    for (int b = 0; b < totalBlocks; ++b)
    {
        std::vector<float> capture;
        const bool keep = (b < 44100 / block) || (b >= totalBlocks - 44100 / block);
        h.run(block, InputMode::Silence, keep ? &capture : nullptr);
        if (b < 44100 / block)
            firstSecond.insert(firstSecond.end(), capture.begin(), capture.end());
        if (b >= totalBlocks - 44100 / block)
            lastSecond.insert(lastSecond.end(), capture.begin(), capture.end());
    }
    check(h.finite && h.peak <= 2.0, std::string(label) + ": unbounded during decay");

    auto rmsOf = [](const std::vector<float>& v)
    {
        double s = 0.0;
        for (float x : v)
            s += static_cast<double>(x) * x;
        return v.empty() ? 0.0 : std::sqrt(s / static_cast<double>(v.size()));
    };
    const double firstRms = rmsOf(firstSecond);
    const double lastRms = rmsOf(lastSecond);
    std::printf("  [note] %s: first-second silence rms %.6f, final-second rms %.8f\n",
                label, firstRms, lastRms);
    check(firstRms > 0.005, std::string(label) + ": excitation never reached the tail");
    check(lastRms < 1.0e-3, std::string(label) + ": tail did not decay below 1e-3 rms");
    check(lastRms < firstRms * 0.05, std::string(label) + ": tail plateaued instead of decaying");
}

void testCardCharacter()
{
    std::printf("[test] per-card renders bounded, Jan vs Nov character\n");

    auto renderProbe = [](int cardIndex, std::vector<float>& out, double& peakOut)
    {
        Host h;
        h.indexParams();
        h.setCardIndex(cardIndex);
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setCardIndex(cardIndex);
        h.setRaw("predelay", 10.0);
        h.setRaw("early", 0.0);
        h.setRaw("size", 100.0);
        h.setRaw("decay", 3.0);
        h.setRaw("wash", 80.0);
        h.setRaw("damping", 9000.0);
        h.setRaw("low", 120.0);
        h.setRaw("modulation", 60.0);
        h.setRaw("pigment", 20.0);
        h.setRaw("mix", 100.0);
        h.settleSeconds(0.6);

        h.resetInputState();
        h.run(11025, InputMode::Noise);
        out.clear();
        h.run(66150, InputMode::Silence, &out); // 1.5 s tail
        peakOut = h.peak;
        check(h.finite, "card probe: non-finite");
    };

    auto hfRatio = [](const std::vector<float>& stereo)
    {
        // First-difference energy over total energy in the captured tail (left channel).
        double total = 0.0;
        double diff = 0.0;
        double prev = 0.0;
        bool first = true;
        const int n = static_cast<int>(stereo.size()) / 2;
        for (int i = 0; i < n; ++i)
        {
            const double x = stereo[static_cast<size_t>(2 * i)];
            total += x * x;
            if (!first)
            {
                const double d = x - prev;
                diff += d * d;
            }
            prev = x;
            first = false;
        }
        return total > 0.0 ? diff / total : 0.0;
    };

    std::vector<float> janOut, novOut;
    double janPeak = 0.0, novPeak = 0.0;
    renderProbe(0, janOut, janPeak);
    renderProbe(10, novOut, novPeak);

    check(janPeak <= 2.0 && novPeak <= 2.0, "card probe: peak above guard");
    check(janOut.size() == novOut.size() && !janOut.empty(), "card probe: size mismatch");

    double janEnergy = 0.0, diffEnergy = 0.0;
    for (size_t i = 0; i < janOut.size(); ++i)
    {
        janEnergy += static_cast<double>(janOut[i]) * janOut[i];
        const double d = static_cast<double>(novOut[i]) - static_cast<double>(janOut[i]);
        diffEnergy += d * d;
    }
    const double relativeDiff = janEnergy > 0.0 ? std::sqrt(diffEnergy / janEnergy) : 0.0;
    const double janHf = hfRatio(janOut);
    const double novHf = hfRatio(novOut);
    std::printf("  [note] Jan/Nov relative difference %.3f, HF ratios Jan %.4f Nov %.4f\n",
                relativeDiff, janHf, novHf);
    check(relativeDiff > 0.15, "cards: Jan and Nov renders are barely different");
    check(janHf > novHf, "cards: Jan (bright) tail is not brighter than Nov (dark) tail");

    // Every card renders alive and bounded on a short probe.
    for (int card = 0; card < 12; ++card)
    {
        std::vector<float> out;
        double peak = 0.0;
        renderProbe(card, out, peak);
        double energy = 0.0;
        for (float v : out)
            energy += static_cast<double>(v) * v;
        check(peak <= 2.0 && energy > 0.0,
              "card probe: card " + std::to_string(card) + " dead or unbounded");
    }
}

void testWorstCaseBounded(double sampleRate, double outputDb)
{
    std::printf("[test] worst-case bounded at %.0f Hz, output %+.0f dB\n", sampleRate, outputDb);
    Host h;
    h.indexParams();
    h.setCardIndex(10);
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setCardIndex(10);
    h.setRaw("predelay", 0.0);
    h.setRaw("early", 6.0);
    h.setRaw("size", 200.0);
    h.setRaw("decay", 12.0);
    h.setRaw("wash", 100.0);
    h.setRaw("damping", 18000.0);
    h.setRaw("low", 20.0);
    h.setRaw("modulation", 100.0);
    h.setRaw("pigment", 100.0);
    h.setRaw("mix", 100.0);
    h.setRaw("output", outputDb);
    h.settleSeconds(0.6);

    const int blocks = static_cast<int>(sampleRate / 512);
    double rmsSum = 0.0;
    for (int i = 0; i < blocks; ++i)
        rmsSum += h.run(512, InputMode::Noise);
    const double meanRms = rmsSum / static_cast<double>(std::max(1, blocks));
    check(h.finite, "worst case: non-finite output");
    std::printf("  [note] worst-case peak at %.0f Hz = %.4f, mean block rms = %.4f\n",
                sampleRate, h.peak, meanRms);
    check(h.peak <= 2.0, "worst case: peak above guard");
    if (outputDb == 0.0)
        check(meanRms < 0.9, "worst case: sustained RMS plateau at 0 dB output");
}

void testHostileInput()
{
    std::printf("[test] hostile input and recovery\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("decay", 12.0);
    h.setRaw("mix", 100.0);
    h.setRaw("pigment", 100.0);
    h.setRaw("modulation", 100.0);
    h.setRaw("wash", 100.0);
    h.settleSeconds(0.3);

    for (int i = 0; i < 40; ++i)
        h.run(512, InputMode::Hostile);
    check(h.finite, "hostile: non-finite output escaped");
    check(h.peak <= 2.0, "hostile: output above guard");

    h.setRaw("pigment", 0.0);
    h.setRaw("modulation", 0.0);
    h.setRaw("decay", 3.2);
    h.setRaw("wash", 70.0);
    h.settleSeconds(0.3);

    const double rms = h.run(22050, InputMode::Sine);
    check(rms > 0.05, "hostile: engine did not recover (rms " + std::to_string(rms) + ")");

    Host hd;
    hd.indexParams();
    hd.configure(48000.0, 512);
    hd.setAllDefaults();
    hd.setRaw("decay", 12.0);
    hd.setRaw("mix", 100.0);
    hd.setRaw("size", 25.0);
    hd.settleSeconds(0.2);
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
    h.setCardIndex(9);
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setCardIndex(9);
    h.setRaw("predelay", 23.0);
    h.setRaw("early", -8.0);
    h.setRaw("size", 130.0);
    h.setRaw("decay", 2.4);
    h.setRaw("wash", 85.0);
    h.setRaw("damping", 5200.0);
    h.setRaw("low", 160.0);
    h.setRaw("modulation", 45.0);
    h.setRaw("pigment", 40.0);
    h.setRaw("mix", 80.0);
    h.settleSeconds(0.6);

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
    h.setRaw("modulation", 80.0);
    h.setRaw("pigment", 50.0);
    h.settleSeconds(0.3);
    h.resetInputState();
    std::vector<double> refD;
    h.runDouble(22050, InputMode::Sine, &refD);

    Host h2;
    h2.indexParams();
    h2.configure(44100.0, 512);
    h2.setAllDefaults();
    h2.setRaw("modulation", 80.0);
    h2.setRaw("pigment", 50.0);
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
    h.settleSeconds(0.3);

    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer midi;
    h.proc.processBlock(empty, midi);

    const double rms = h.run(16384, InputMode::Sine);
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
        h.setCardIndex(5);
        h.setRaw("predelay", 31.0);
        h.setRaw("early", 0.0);
        h.setRaw("size", 140.0);
        h.setRaw("decay", 4.0);
        h.setRaw("wash", 90.0);
        h.setRaw("damping", 6500.0);
        h.setRaw("low", 90.0);
        h.setRaw("modulation", 55.0);
        h.setRaw("pigment", 35.0);
        h.setRaw("mix", 90.0);
    };

    Host used;
    used.indexParams();
    used.configure(44100.0, 512);
    setupParams(used);
    used.settleSeconds(0.6);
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
        { "predelay", 77.0 }, { "early", -20.0 }, { "size", 150.0 }, { "decay", 5.5 },
        { "wash", 44.0 }, { "damping", 3100.0 }, { "low", 210.0 }, { "modulation", 63.0 },
        { "pigment", 72.0 }, { "mix", 58.0 }, { "output", -3.0 },
    };
    for (const auto& [id, v] : values)
        h.setRaw(id, v);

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
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    for (const auto& [id, v] : values)
    {
        const double tolerance = h.byId.at(id)->getNormalisableRange().interval;
        check(near(h.raw(id), v, tolerance),
              std::string("state: ") + id + " did not round-trip (got "
                  + std::to_string(h.raw(id)) + ", want " + std::to_string(v) + ")");
    }

    const float before = h.raw("predelay");
    juce::MemoryBlock truncated(state.getData(), 8);
    h.proc.setStateInformation(truncated.getData(), static_cast<int>(truncated.getSize()));
    check(h.raw("predelay") == before, "state: truncated state changed a parameter");

    h.setCardIndex(7);
    juce::MemoryBlock cardState;
    h.proc.getStateInformation(cardState);
    h.setCardIndex(0);
    h.proc.setStateInformation(cardState.getData(), static_cast<int>(cardState.getSize()));
    check(h.choiceById["card"]->getIndex() == 7, "state: card index did not round-trip");

    const char junk[] = "not xml at all";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    check(h.raw("predelay") == before, "state: corrupt bytes changed a parameter");

    // Parseable state with out-of-range values must clamp, never escape the ranges.
    {
        const std::string text = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                                 "<yoinreverb card=\"99\" decay=\"9999\" predelay=\"-500\"/>";
        juce::MemoryBlock corruptState;
        {
            juce::MemoryOutputStream out(corruptState, false);
            out.writeInt(0x21324356); // JUCE binary-XML magic (juce_AudioProcessor.cpp)
            out.writeInt(static_cast<int>(text.size()));
            out.write(text.data(), text.size());
        }
        h.proc.setStateInformation(corruptState.getData(), static_cast<int>(corruptState.getSize()));
        check(h.choiceById["card"]->getIndex() == 11, "state: out-of-range card index not clamped to last choice");
        check(near(h.raw("decay"), 12.0, 0.011), "state: out-of-range decay not clamped to maximum");
        check(near(h.raw("predelay"), 0.0, 0.11), "state: negative pre-delay not clamped to minimum");
    }
    h.settleSeconds(0.6);
    const double rms = h.run(8192, InputMode::Sine);
    check(h.finite && rms > 0.01, "state: engine dead after clamped corrupt state");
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
    h.setRaw("modulation", 80.0);
    h.settleSeconds(0.3);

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
        h.settleSeconds(0.6);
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
    h.setRaw("decay", 3.0);
    h.setRaw("predelay", 20.0);
    h.settleSeconds(0.3);
    h.run(22050, InputMode::Sine); // excitation build-up before measuring
    const double rms = h.run(8192, InputMode::Sine);
    check(h.finite && rms > 0.05 && h.peak <= 2.0,
          "mono: died or unbounded (rms " + std::to_string(rms) + ")");

    // Mono mix-0 must also be bit-exact dry.
    h.setRaw("mix", 0.0);
    h.setRaw("decay", 12.0);
    h.setRaw("pigment", 100.0);
    h.settleSeconds(0.3);
    juce::AudioBuffer<float> buf(1, 4096);
    std::vector<float> expected(4096);
    for (int i = 0; i < 4096; ++i)
    {
        const float v = static_cast<float>(0.5 * std::sin(6.283185307179586 * 330.0 * i / 44100.0));
        buf.setSample(0, i, v);
        expected[static_cast<size_t>(i)] = v;
    }
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
    bool exact = true;
    const auto* data = buf.getReadPointer(0);
    for (int i = 0; i < 4096; ++i)
        if (data[i] != expected[static_cast<size_t>(i)])
            exact = false;
    check(exact, "mono mix 0 %: output differs from dry input");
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
    h.setRaw("decay", 4.0);
    h.setRaw("predelay", 30.0);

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
        h.settleSeconds(0.6);
        const double rms = h.run(22050, InputMode::Noise);
        check(h.finite && h.peak <= 2.0,
              which == 0 ? "min endpoints: unbounded" : "max endpoints: unbounded");
        std::printf("  [note] %s-endpoints peak = %.4f (rms %.4f)\n",
                    which == 0 ? "min" : "max", h.peak, rms);
    }
}

void testCardSwitchTransitions()
{
    std::printf("[test] card-switch transitions stay bounded\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.setRaw("decay", 6.0);
    h.setRaw("pigment", 60.0);
    h.settleSeconds(0.3);

    const int sequence[] = { 0, 10, 7, 3, 11, 0 };
    for (int card : sequence)
    {
        h.setCardIndex(card);
        double worstBlockRms = 0.0;
        for (int b = 0; b < 20; ++b)
        {
            const double rms = h.run(1024, InputMode::Noise);
            worstBlockRms = std::max(worstBlockRms, rms);
            if (!h.finite || h.peak > 2.0)
                break;
        }
        check(h.finite && h.peak <= 2.0,
              "card switch to " + std::to_string(card) + ": unbounded during crossfade");
        check(worstBlockRms > 0.005,
              "card switch to " + std::to_string(card) + ": tail died during crossfade");
    }
}

void testPigmentAndWashAudible()
{
    std::printf("[test] mineral/wash audibly change the tail\n");
    auto render = [](double pigmentPct, double washPct)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("predelay", 10.0);
        h.setRaw("decay", 3.0);
        h.setRaw("mix", 100.0);
        h.setRaw("pigment", pigmentPct);
        h.setRaw("wash", washPct);
        h.settleSeconds(0.3);
        h.resetInputState();
        h.run(11025, InputMode::Noise);
        std::vector<float> out;
        h.run(22050, InputMode::Silence, &out);
        check(h.finite && h.peak <= 2.0, "texture probe: unbounded");
        return out;
    };

    auto relativeDiff = [](const std::vector<float>& a, const std::vector<float>& b)
    {
        double energy = 0.0;
        double diff = 0.0;
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i)
        {
            energy += static_cast<double>(a[i]) * a[i];
            const double d = static_cast<double>(b[i]) - static_cast<double>(a[i]);
            diff += d * d;
        }
        return energy > 0.0 ? std::sqrt(diff / energy) : 0.0;
    };

    const auto clean = render(0.0, 70.0);
    const auto mineral = render(100.0, 70.0);
    const double pigmentDiff = relativeDiff(clean, mineral);
    std::printf("  [note] mineral 0%%/100%% relative difference = %.3f\n", pigmentDiff);
    check(pigmentDiff > 0.05, "mineral: 0 % and 100 % tails are barely different");

    const auto washed = render(0.0, 100.0);
    const auto dry = render(0.0, 0.0);
    const double washDiff = relativeDiff(dry, washed);
    std::printf("  [note] wash 0%%/100%% relative difference = %.3f\n", washDiff);
    check(washDiff > 0.05, "wash: 0 % and 100 % tails are barely different");
}

double channelRms(const std::vector<float>& stereo, int channel)
{
    double sum = 0.0;
    const int n = static_cast<int>(stereo.size()) / 2;
    for (int i = 0; i < n; ++i)
    {
        const double x = stereo[static_cast<size_t>(2 * i + channel)];
        sum += x * x;
    }
    return n > 0 ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
}

double balanceDb(const std::vector<float>& stereo)
{
    const double l = channelRms(stereo, 0);
    const double r = channelRms(stereo, 1);
    if (l <= 0.0 || r <= 0.0)
        return 999.0;
    return std::abs(20.0 * std::log10(l / r));
}

void testStereoBalance()
{
    std::printf("[test] stereo balance (uncorrelated and identical-channel input)\n");
    const int cards[] = { 0, 7, 10 };
    for (int card : cards)
    {
        Host h;
        h.indexParams();
        h.setCardIndex(card);
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setCardIndex(card);
        h.setRaw("predelay", 10.0);
        h.setRaw("early", 0.0);
        h.setRaw("size", 100.0);
        h.setRaw("decay", 3.0);
        h.setRaw("wash", 80.0);
        h.setRaw("damping", 9000.0);
        h.setRaw("low", 120.0);
        h.setRaw("modulation", 50.0);
        h.setRaw("pigment", 0.0);
        h.setRaw("mix", 100.0);
        h.settleSeconds(0.6);

        std::vector<float> out;
        h.run(44100, InputMode::Noise, &out);
        const double imbalance = balanceDb(out);
        std::printf("  [note] card %d uncorrelated balance %.2f dB (L rms %.4f R rms %.4f)\n",
                    card, imbalance, channelRms(out, 0), channelRms(out, 1));
        check(h.finite && h.peak <= 2.0, "stereo: unbounded");
        check(channelRms(out, 0) > 0.03 && channelRms(out, 1) > 0.03,
              "stereo: a side is silent");
        check(imbalance < 3.0, "stereo: L/R imbalance above 3 dB");
    }

    // Identical signal in both channels (a mono source panned centre) must
    // still bloom into a balanced stereo field, not collapse to one side.
    {
        Host h;
        h.indexParams();
        h.setCardIndex(3);
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setCardIndex(3);
        h.setRaw("predelay", 10.0);
        h.setRaw("early", 0.0);
        h.setRaw("decay", 3.0);
        h.setRaw("wash", 80.0);
        h.setRaw("modulation", 50.0);
        h.setRaw("mix", 100.0);
        h.settleSeconds(0.6);

        std::mt19937 rng(777u);
        std::uniform_real_distribution<double> dist(-1.0, 1.0);
        const int numNoiseSamples = 44032; // whole number of 512 blocks
        std::vector<float> noise(static_cast<size_t>(numNoiseSamples));
        for (auto& v : noise)
            v = static_cast<float>(dist(rng));

        std::vector<float> out;
        juce::MidiBuffer midi;
        for (int pos = 0; pos < numNoiseSamples; pos += 512)
        {
            juce::AudioBuffer<float> buf(2, 512);
            buf.clear();
            for (int i = 0; i < 512; ++i)
            {
                const float v = noise[static_cast<size_t>(pos + i)];
                buf.setSample(0, i, v);
                buf.setSample(1, i, v);
            }
            h.proc.processBlock(buf, midi);
            for (int i = 0; i < 512; ++i)
            {
                out.push_back(buf.getSample(0, i));
                out.push_back(buf.getSample(1, i));
            }
        }
        const double imbalance = balanceDb(out);
        std::printf("  [note] identical-channel balance %.2f dB (L rms %.4f R rms %.4f)\n",
                    imbalance, channelRms(out, 0), channelRms(out, 1));
        check(channelRms(out, 0) > 0.03 && channelRms(out, 1) > 0.03,
              "stereo (identical channels): a side is silent");
        check(imbalance < 3.0, "stereo (identical channels): L/R imbalance above 3 dB");
    }
}

void testModulationAudible()
{
    std::printf("[test] modulation audibly moves the tail\n");
    auto render = [](double modulationPct)
    {
        Host h;
        h.indexParams();
        h.setCardIndex(3); // Apr: neutral card factors
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setCardIndex(3);
        h.setRaw("predelay", 10.0);
        h.setRaw("early", 0.0);
        h.setRaw("decay", 4.0);
        h.setRaw("wash", 70.0);
        h.setRaw("damping", 6000.0);
        h.setRaw("pigment", 0.0);
        h.setRaw("modulation", modulationPct);
        h.setRaw("mix", 100.0);
        h.settleSeconds(0.6);
        h.resetInputState();
        h.run(11025, InputMode::Noise);
        std::vector<float> out;
        h.run(88200, InputMode::Silence, &out); // 2 s tail
        check(h.finite && h.peak <= 2.0, "modulation probe: unbounded");
        return out;
    };

    const auto still = render(0.0);
    const auto moved = render(100.0);
    double energy = 0.0;
    double diff = 0.0;
    const size_t n = std::min(still.size(), moved.size());
    for (size_t i = 0; i < n; ++i)
    {
        energy += static_cast<double>(still[i]) * still[i];
        const double d = static_cast<double>(moved[i]) - static_cast<double>(still[i]);
        diff += d * d;
    }
    const double relative = energy > 0.0 ? std::sqrt(diff / energy) : 0.0;
    std::printf("  [note] modulation 0%%/100%% relative difference = %.3f\n", relative);
    check(relative > 0.25, "modulation: 0 % and 100 % tails are barely different");
}

void testEarlyDbBehaviour()
{
    std::printf("[test] early reflections level is a true dB control\n");
    struct ErWindow { double rms; double peak; };
    auto windowMeasure = [](double earlyDb)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setRaw("predelay", 40.0);
        h.setRaw("early", earlyDb);
        h.setRaw("decay", 0.3);
        h.setRaw("wash", 0.0);
        h.setRaw("damping", 18000.0);
        h.setRaw("low", 20.0);
        h.setRaw("modulation", 0.0);
        h.setRaw("pigment", 0.0);
        h.setRaw("mix", 100.0);
        h.settleSeconds(0.3);
        const auto out = renderImpulse(h, 22050);
        check(h.finite, "early dB probe: non-finite");
        // ER-only window: after the 40 ms pre-delay, before the first FDN
        // circulation of the January card can arrive (~3089 samples). The
        // taps are sparse blips, so aliveness is judged on the window peak
        // while the dB law is judged on window RMS ratios.
        double sum = 0.0;
        double peak = 0.0;
        int count = 0;
        for (int i = 1800; i < 3000 && i < static_cast<int>(out.size()) / 2; ++i)
        {
            const double x = out[static_cast<size_t>(2 * i)];
            sum += x * x;
            peak = std::max(peak, std::abs(x));
            ++count;
        }
        return ErWindow { count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0, peak };
    };

    const ErWindow atMin = windowMeasure(-48.0);
    const ErWindow atDefault = windowMeasure(-5.0);
    const ErWindow atMax = windowMeasure(6.0);
    const double atMinRms = atMin.rms;
    const double atDefaultRms = atDefault.rms;
    const double atMaxRms = atMax.rms;
    std::printf("  [note] ER window rms: -48 dB %.6f, -5 dB %.6f, +6 dB %.6f (default peak %.4f)\n",
                atMinRms, atDefaultRms, atMaxRms, atDefault.peak);
    check(atDefault.peak > 0.02, "early dB: default level produced no early reflections");
    check(atMinRms < atDefaultRms * 0.45, "early dB: minimum level does not silence the lattice");
    check(atMaxRms > atDefaultRms * 1.15, "early dB: maximum level is not louder than default");
}

void testDampingAudible()
{
    std::printf("[test] damping audibly darkens the tail (harmonic cut)\n");
    auto hfRatio = [](double dampingHz)
    {
        Host h;
        h.indexParams();
        h.setCardIndex(3);
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setCardIndex(3);
        h.setRaw("predelay", 10.0);
        h.setRaw("early", 0.0);
        h.setRaw("decay", 4.0);
        h.setRaw("wash", 70.0);
        h.setRaw("low", 120.0);
        h.setRaw("modulation", 0.0);
        h.setRaw("pigment", 0.0);
        h.setRaw("damping", dampingHz);
        h.setRaw("mix", 100.0);
        h.settleSeconds(0.6);
        h.resetInputState();
        h.run(11025, InputMode::Noise);
        std::vector<float> out;
        h.run(66150, InputMode::Silence, &out);
        check(h.finite && h.peak <= 2.0, "damping probe: unbounded");

        // First-difference energy ratio over the settled tail (0.4 s onward).
        double total = 0.0;
        double diff = 0.0;
        double prev = 0.0;
        bool first = true;
        const int n = static_cast<int>(out.size()) / 2;
        for (int i = 17640; i < n; ++i)
        {
            const double x = out[static_cast<size_t>(2 * i)];
            total += x * x;
            if (!first)
            {
                const double d = x - prev;
                diff += d * d;
            }
            prev = x;
            first = false;
        }
        check(total > 0.0, "damping probe: tail died");
        return total > 0.0 ? diff / total : 0.0;
    };

    const double dark = hfRatio(400.0);
    const double bright = hfRatio(18000.0);
    std::printf("  [note] tail HF ratios: damping 400 Hz %.4f, 18000 Hz %.4f\n", dark, bright);
    check(dark < bright * 0.6, "damping: 400 Hz tail is not clearly darker than 18000 Hz");
}

void testRenderAfterStateLoad()
{
    std::printf("[test] render after state load stays alive\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setRaw("predelay", 45.0);
    h.setRaw("decay", 4.5);
    h.setRaw("mix", 100.0);
    h.setCardIndex(6);
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    h.settleSeconds(0.6);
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
    juce::ignoreUnused(argc, argv);
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;

    testParameterRecord();
    testImpulseArrival();
    testMixZeroExact();
    testSilenceEveryCard();
    testDcBehaviour();
    testDecayToSilence(3.2, 0, 8.0, "defaults (Jan, 3.2 s)");
    testDecayToSilence(12.0, 10, 20.0, "extreme (Nov, 12 s, size 200%)");
    testCardCharacter();
    testWorstCaseBounded(44100.0, 0.0);
    testWorstCaseBounded(96000.0, 12.0);
    testWorstCaseBounded(192000.0, 12.0);
    testWorstCaseBounded(8000.0, 12.0);
    testWorstCaseBounded(8000.0, 0.0);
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
    testCardSwitchTransitions();
    testPigmentAndWashAudible();
    testStereoBalance();
    testModulationAudible();
    testEarlyDbBehaviour();
    testDampingAudible();
    testRenderAfterStateLoad();

    std::printf("%s (%d failure(s), %d checks)\n",
                failures == 0 ? "PASS" : "FAIL", failures, checks);
    return failures == 0 ? 0 : 1;
}
