// Headless test harness for the YoinReverb plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, sample
// rate / block size churn, double precision, hostile input. Every phase
// asserts finite, bounded output (AGENTS.md §7: never above the ±2.0
// guard), plus the specific behaviours recorded in DESIGN.md: parameter
// record, bit-exact wet-0 dry, silent textures at zero input, DC
// behaviour, the decay gate, partition invariance, reset-equals-fresh,
// every parameter (and every card) audibly changing the render.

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
#include <new>
#include <random>
#include <string>
#include <utility>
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

    check(h.proc.getParameters().size() == 15, "expected exactly 15 parameters");
    check(h.byId.size() == 14, "expected 14 float parameters with IDs");

    const ParamExpectation expectations[] = {
        { "predelay",    0.0f,  100.0f, 0.1f,  10.0f, true,  20.0f, 0.06f },
        { "earlylevel",  0.0f,  100.0f, 0.1f,  50.0f, false, 0.0f,  0.0f },
        { "edge",        0.0f,  100.0f, 0.1f,  50.0f, false, 0.0f,  0.0f },
        { "wash",        0.0f,  100.0f, 0.1f,  50.0f, false, 0.0f,  0.0f },
        { "decay",       0.3f,    8.0f, 0.01f,  2.5f, true,   2.0f, 0.006f },
        { "size",       20.0f,  200.0f, 0.1f, 100.0f, false, 0.0f,  0.0f },
        { "damphigh",    0.0f,  100.0f, 0.1f,  50.0f, false, 0.0f,  0.0f },
        { "dampmid",     0.0f,  100.0f, 0.1f,  30.0f, false, 0.0f,  0.0f },
        { "damplow",     0.0f,  100.0f, 0.1f,  20.0f, false, 0.0f,  0.0f },
        { "harmonics",   0.0f,  100.0f, 0.1f,   0.0f, false, 0.0f,  0.0f },
        { "moddepth",    0.0f,  100.0f, 0.1f,  20.0f, false, 0.0f,  0.0f },
        { "modrate",     0.05f,   8.0f, 0.01f,  0.4f, true,   0.8f, 0.006f },
        { "dry",         0.0f,  100.0f, 0.1f, 100.0f, false, 0.0f,  0.0f },
        { "wet",         0.0f,  100.0f, 0.1f, 100.0f, false, 0.0f,  0.0f },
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
    check(near(h.byId["predelay"]->getNormalisableRange().convertFrom0to1(0.25f), 4.0, 0.06),
          "predelay: quarter-knob curve value");
    check(near(h.byId["predelay"]->getNormalisableRange().convertFrom0to1(0.75f), 51.3, 0.2),
          "predelay: three-quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.25f), 0.67, 0.02),
          "decay: quarter-knob curve value");
    check(near(h.byId["decay"]->getNormalisableRange().convertFrom0to1(0.75f), 4.41, 0.03),
          "decay: three-quarter-knob curve value");
    check(near(h.byId["modrate"]->getNormalisableRange().convertFrom0to1(0.25f), 0.12, 0.004),
          "modrate: quarter-knob curve value");
    check(near(h.byId["modrate"]->getNormalisableRange().convertFrom0to1(0.75f), 3.03, 0.02),
          "modrate: three-quarter-knob curve value");

    // Card choice record (DESIGN.md): 12 frozen entries in supplied-strip order.
    check(h.choiceById.size() == 1 && h.choiceById.count("card") == 1, "card: choice parameter missing");
    auto* card = h.choiceById.count("card") == 1 ? h.choiceById["card"] : nullptr;
    check(card != nullptr, "card: choice parameter missing");
    if (card != nullptr)
    {
        check(card->choices.size() == 12, "card: expected 12 choices");
        check(card->getIndex() == 0, "card: default index must be 0 (Matsu)");
        check(card->getCurrentChoiceName() == "Matsu", "card: default choice must be Matsu");
        check(card->choices[0] == "Matsu", "card: first choice");
        check(card->choices[2] == "Sakura", "card: third choice");
        check(card->choices[10] == "Yanagi", "card: eleventh choice");
        check(card->choices[11] == "Kiri", "card: last choice");
    }

    // String round-trips: host text must parse back to (nearly) the same value.
    struct RoundTrip { const char* id; float value; float tolerance; };
    const RoundTrip roundTrips[] = {
        { "predelay", 0.0f, 0.06f }, { "predelay", 10.0f, 0.06f }, { "predelay", 100.0f, 0.06f },
        { "earlylevel", 50.0f, 0.6f }, { "edge", 0.0f, 0.6f }, { "edge", 100.0f, 0.6f },
        { "wash", 50.0f, 0.6f }, { "decay", 0.3f, 0.006f }, { "decay", 2.5f, 0.006f },
        { "decay", 8.0f, 0.006f }, { "size", 20.0f, 0.6f }, { "size", 100.0f, 0.6f },
        { "damphigh", 50.0f, 0.6f }, { "dampmid", 30.0f, 0.6f }, { "damplow", 20.0f, 0.6f },
        { "harmonics", 0.0f, 0.6f }, { "harmonics", 100.0f, 0.6f },
        { "moddepth", 20.0f, 0.6f }, { "modrate", 0.05f, 0.006f }, { "modrate", 0.4f, 0.006f },
        { "modrate", 8.0f, 0.006f }, { "dry", 100.0f, 0.6f }, { "wet", 0.0f, 0.6f },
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

double windowEnergy(const std::vector<float>& out, int fromSample, int toSample)
{
    double energy = 0.0;
    const int numLeft = static_cast<int>(out.size()) / 2;
    for (int i = fromSample; i < toSample && i < numLeft; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const double v = static_cast<double>(out[static_cast<size_t>(2 * i + c)]);
            energy += v * v;
        }
    return energy;
}

double windowPeakOf(const std::vector<float>& out, int fromSample, int toSample)
{
    double peak = 0.0;
    const int numLeft = static_cast<int>(out.size()) / 2;
    for (int i = fromSample; i < toSample && i < numLeft; ++i)
        for (int c = 0; c < 2; ++c)
            peak = std::max(peak, std::abs(static_cast<double>(out[static_cast<size_t>(2 * i + c)])));
    return peak;
}

void testImpulseAlive()
{
    std::printf("[test] impulse: ER + FDN tail alive, no dry leak\n");
    Host h;
    h.indexParams();
    check(h.configure(44100.0, 512), "configure failed");
    h.setAllDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.setRaw("predelay", 0.0);
    h.setRaw("earlylevel", 100.0);
    h.setRaw("wash", 0.0);
    h.settleSeconds(0.5);

    h.resetInputState();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(44100, InputMode::Impulse, &out);
    h.impulseAt = -1;
    check(h.finite, "impulse: non-finite output");
    check(!out.empty() && out.size() >= 128, "impulse: capture too short");

    // Pure wet with 0 ms pre-delay: the first ER tap is at 2 ms (~88 samples),
    // so the opening samples must be digital silence (no dry leak at t=0).
    bool headSilent = true;
    for (int i = 0; i < 64 && static_cast<size_t>(2 * i + 1) < out.size(); ++i)
        if (out[static_cast<size_t>(2 * i)] != 0.0f || out[static_cast<size_t>(2 * i + 1)] != 0.0f)
            headSilent = false;
    check(headSilent, "impulse: dry signal leaked at Dry 0 % / t=0");

    const double erEnergy = windowEnergy(out, 80, 4000);
    check(erEnergy > 1e-6, "impulse: no early-reflection energy before 90 ms");

    const double tailEnergy = windowEnergy(out, 4410, 22050); // 100 ms .. 500 ms
    check(tailEnergy > 1e-8, "impulse: no FDN tail after 100 ms");

    const double peak = windowPeakOf(out, 0, 44100);
    check(peak > 0.01, "impulse: reverb never sounded (peak " + std::to_string(peak) + ")");
    check(peak <= 2.0, "impulse: peak above guard");
    std::printf("  [note] impulse wet peak = %.4f\n", peak);
}

void testPureWetDelayedHead()
{
    std::printf("[test] pure wet: default pre-delay head is silent\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0); // predelay stays at the 10 ms default
    h.settleSeconds(0.3);

    h.resetInputState();
    std::vector<float> out;
    h.run(8192, InputMode::Sine, &out);
    check(h.finite, "pure wet: non-finite");
    bool headSilent = true;
    for (int i = 0; i < 200 && static_cast<size_t>(2 * i + 1) < out.size(); ++i)
        if (out[static_cast<size_t>(2 * i)] != 0.0f || out[static_cast<size_t>(2 * i + 1)] != 0.0f)
            headSilent = false;
    check(headSilent, "pure wet: signal present before the 10 ms pre-delay elapsed");
}

void testWetZeroExactDry()
{
    std::printf("[test] wet 0 %% + dry 100 %% is bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("wet", 0.0);
    h.setRaw("predelay", 80.0);
    h.setRaw("wash", 100.0);
    h.setRaw("harmonics", 100.0);
    h.setRaw("moddepth", 100.0);
    h.setCardIndex(10);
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
    check(exact, "wet 0 %: output differs from dry input");
}

void testTexturesSilentAtZero()
{
    std::printf("[test] textures inject nothing at silence (max everything)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (auto* p : h.proc.getParameters())
        p->setValueNotifyingHost(1.0f); // every parameter at maximum, incl. card
    h.settleSeconds(0.3);

    std::vector<float> out;
    h.run(22050, InputMode::Silence, &out);
    bool allZero = true;
    for (float v : out)
        if (v != 0.0f)
            allZero = false;
    check(allZero, "silence in at maximum everything: textures self-sustained");
    check(h.finite, "silence test: non-finite");
}

void testDcBehaviour()
{
    std::printf("[test] DC behaviour (bounded in, zero-mean wet tail out)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.dcValue = 0.5;
    h.settleSeconds(0.2);

    for (int i = 0; i < 4; ++i)
        h.run(22050, InputMode::Dc);
    check(h.finite, "DC: non-finite output");
    check(h.peak <= 2.0, "DC: output above guard");

    // Feedforward ER passes input DC while present (bounded, sane mean);
    // once the DC stops, the in-loop blocker must leave a ~zero-mean tail.
    std::vector<float> tail;
    h.run(44100, InputMode::Silence, &tail);
    check(h.finite, "DC tail: non-finite");
    const int numLeft = static_cast<int>(tail.size()) / 2;
    const int from = std::max(0, numLeft - 22050);
    double mean = 0.0;
    long double count = 0;
    for (int i = from; i < numLeft; ++i)
        for (int c = 0; c < 2; ++c)
        {
            mean += static_cast<double>(tail[static_cast<size_t>(2 * i + c)]);
            ++count;
        }
    mean /= static_cast<double>(count > 0 ? count : 1);
    check(near(mean, 0.0, 0.05), "DC: settled wet tail mean is " + std::to_string(mean));
}

void testDecayGate()
{
    std::printf("[test] decay gate: 8 s silence after excitation dies away\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.settleSeconds(0.2);

    for (int i = 0; i < 86; ++i) // ~1 s of noise excitation
        h.run(512, InputMode::Noise);
    check(h.finite && h.peak > 0.05, "decay gate: excitation never got loud");

    std::vector<float> tail;
    const int total = 8 * 44100;
    int done = 0;
    while (done < total)
    {
        const int n = std::min(4096, total - done);
        h.run(n, InputMode::Silence, &tail);
        done += n;
    }
    check(h.finite, "decay gate: non-finite tail");
    const int numLeft = static_cast<int>(tail.size()) / 2;
    const double lastPeak = windowPeakOf(tail, numLeft - 22050, numLeft);
    std::printf("  [note] decay gate last-0.5s peak = %.6f\n", lastPeak);
    check(lastPeak < 0.01, "decay gate: tail plateaued above -40 dBFS");
}

void setWorstCaseParams(Host& h, int cardIndex)
{
    h.setAllDefaults();
    h.setRaw("predelay", 100.0);
    h.setRaw("earlylevel", 100.0);
    h.setRaw("edge", 0.0);
    h.setRaw("wash", 100.0);
    h.setRaw("decay", 8.0);
    h.setRaw("size", 200.0);
    h.setRaw("damphigh", 0.0);
    h.setRaw("dampmid", 0.0);
    h.setRaw("damplow", 0.0);
    h.setRaw("harmonics", 100.0);
    h.setRaw("moddepth", 100.0);
    h.setRaw("modrate", 8.0);
    h.setRaw("dry", 100.0);
    h.setRaw("wet", 100.0);
    h.setCardIndex(cardIndex);
}

void testWorstCaseBounded(double sampleRate)
{
    std::printf("[test] worst-case bounded at %.0f Hz\n", sampleRate);
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    setWorstCaseParams(h, 7); // Susuki: longest/highest-gain card row
    h.settleSeconds(0.1);

    const int blocks = static_cast<int>(sampleRate / 512);
    for (int i = 0; i < blocks; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite, "worst case: non-finite output");
    std::printf("  [note] worst-case peak at %.0f Hz = %.4f\n", sampleRate, h.peak);
    check(h.peak <= 2.0, "worst case: peak above guard");
}

void testWorstCaseYanagi()
{
    std::printf("[test] worst-case bounded, Yanagi card at 44100 Hz\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    setWorstCaseParams(h, 10);
    h.setRaw("harmonics", 0.0);
    h.setRaw("wash", 100.0);
    h.settleSeconds(0.1);
    for (int i = 0; i < 43; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite && h.peak <= 2.0, "worst case (Yanagi): unbounded/non-finite");
    std::printf("  [note] Yanagi worst-case peak = %.4f\n", h.peak);
}

void testHostileInput()
{
    std::printf("[test] hostile input and recovery\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setRaw("wash", 100.0);
    h.setRaw("harmonics", 100.0);
    h.setRaw("decay", 8.0);
    h.settleSeconds(0.2);

    for (int i = 0; i < 40; ++i)
        h.run(512, InputMode::Hostile);
    check(h.finite, "hostile: non-finite output escaped");
    check(h.peak <= 2.0, "hostile: output above guard");

    // Recovery probe on the wet path only (Dry 0 %), so it measures the
    // engine itself rather than the dry bypass.
    h.setAllDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.setRaw("predelay", 0.0);
    h.settleSeconds(0.3);
    const double rms = h.run(22050, InputMode::Sine);
    check(rms > 0.02, "hostile: engine did not recover (rms " + std::to_string(rms) + ")");

    // Double-precision path under the same abuse.
    Host hd;
    hd.indexParams();
    hd.configure(48000.0, 512);
    hd.setAllDefaults();
    hd.setRaw("decay", 8.0);
    hd.setRaw("wash", 100.0);
    hd.settleSeconds(0.1);
    for (int i = 0; i < 20; ++i)
        hd.runDouble(512, InputMode::Hostile);
    check(hd.finite && hd.peak <= 2.0, "hostile (double): unbounded/non-finite");
    hd.setAllDefaults();
    hd.setRaw("dry", 0.0);
    hd.setRaw("predelay", 0.0);
    hd.settleSeconds(0.2);
    const double rmsd = hd.runDouble(22050, InputMode::Sine);
    check(rmsd > 0.02, "hostile (double): engine did not recover");
}

std::vector<float> renderWithBlockSize(int blockSize, double sampleRate, double seconds, bool interleaveEmpty)
{
    Host h;
    h.indexParams();
    h.configure(sampleRate, 512);
    h.setAllDefaults();
    h.setRaw("predelay", 37.0);
    h.setRaw("earlylevel", 80.0);
    h.setRaw("edge", 30.0);
    h.setRaw("wash", 65.0);
    h.setRaw("decay", 1.7);
    h.setRaw("size", 130.0);
    h.setRaw("damphigh", 40.0);
    h.setRaw("dampmid", 55.0);
    h.setRaw("damplow", 35.0);
    h.setRaw("harmonics", 45.0);
    h.setRaw("moddepth", 60.0);
    h.setRaw("modrate", 1.3);
    h.setRaw("dry", 70.0);
    h.setRaw("wet", 85.0);
    h.setCardIndex(3); // Fuji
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
    h.setRaw("wash", 70.0);
    h.setRaw("harmonics", 50.0);
    h.setRaw("moddepth", 80.0);
    h.settleSeconds(0.3);
    h.resetInputState();
    std::vector<double> refD;
    h.runDouble(22050, InputMode::Sine, &refD);

    Host h2;
    h2.indexParams();
    h2.configure(44100.0, 512);
    h2.setAllDefaults();
    h2.setRaw("wash", 70.0);
    h2.setRaw("harmonics", 50.0);
    h2.setRaw("moddepth", 80.0);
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
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.setRaw("predelay", 0.0);
    h.settleSeconds(0.1);

    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer midi;
    h.proc.processBlock(empty, midi); // must be a harmless no-op

    const double rms = h.run(16384, InputMode::Sine); // >> prepared block size
    check(h.finite && rms > 0.02, "oversized block: died or went silent");

    juce::AudioBuffer<double> emptyD(2, 0);
    h.proc.processBlock(emptyD, midi);
    const double rmsd = h.runDouble(8192, InputMode::Sine);
    check(h.finite && rmsd > 0.02, "oversized double block: died or went silent");
}

void setupDistinctParams(Host& h)
{
    h.setAllDefaults();
    h.setRaw("predelay", 55.0);
    h.setRaw("earlylevel", 75.0);
    h.setRaw("edge", 20.0);
    h.setRaw("wash", 75.0);
    h.setRaw("decay", 3.1);
    h.setRaw("size", 140.0);
    h.setRaw("damphigh", 70.0);
    h.setRaw("dampmid", 45.0);
    h.setRaw("damplow", 30.0);
    h.setRaw("harmonics", 30.0);
    h.setRaw("moddepth", 45.0);
    h.setRaw("modrate", 1.9);
    h.setRaw("dry", 60.0);
    h.setRaw("wet", 90.0);
    h.setCardIndex(5); // Botan
}

void testResetEqualsFresh()
{
    std::printf("[test] prepare/reset equals fresh instance\n");
    Host used;
    used.indexParams();
    used.configure(44100.0, 512);
    setupDistinctParams(used);
    used.settleSeconds(0.2);
    used.run(22050, InputMode::Noise);
    used.configure(44100.0, 512); // re-prepare: must reset to fresh state
    used.resetInputState();
    std::vector<float> afterReprepare;
    used.run(11025, InputMode::Sine, &afterReprepare);

    Host fresh;
    fresh.indexParams();
    setupDistinctParams(fresh);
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
        { "predelay", 42.0 }, { "earlylevel", 66.0 }, { "edge", 25.0 }, { "wash", 81.0 },
        { "decay", 3.4 }, { "size", 150.0 }, { "damphigh", 62.0 }, { "dampmid", 44.0 },
        { "damplow", 33.0 }, { "harmonics", 55.0 }, { "moddepth", 48.0 }, { "modrate", 2.25 },
        { "dry", 77.0 }, { "wet", 88.0 },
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

    // Card rides along in the same state.
    h.setCardIndex(7);
    juce::MemoryBlock cardState;
    h.proc.getStateInformation(cardState);
    h.setCardIndex(0);
    h.proc.setStateInformation(cardState.getData(), static_cast<int>(cardState.getSize()));
    check(h.choiceById["card"]->getIndex() == 7, "state: card did not round-trip");

    // Foreign / corrupt state must be ignored without crashing or moving params.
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
    h.setRaw("wash", 80.0);
    h.setRaw("harmonics", 60.0);
    h.setRaw("moddepth", 80.0);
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

        // Recovery probe on the wet path only, so a dead tank cannot hide
        // behind the dry bypass.
        h.setAllDefaults();
        h.setRaw("dry", 0.0);
        h.setRaw("wet", 100.0);
        h.setRaw("predelay", 0.0);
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
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.setRaw("predelay", 0.0);
    h.settleSeconds(0.2);
    const double rms = h.run(8192, InputMode::Sine);
    check(h.finite && rms > 0.02 && h.peak <= 2.0, "mono: died or unbounded");
}

void testDefaultRenderAlive()
{
    std::printf("[test] default render is alive and bounded\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (int i = 0; i < 60; ++i)
        h.run(512, InputMode::Sine); // warm-up: the wet path fills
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
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.setRaw("predelay", 0.0);
    h.setRaw("decay", 2.0);

    const double rates[] = { 44100.0, 48000.0, 192000.0, 8000.0, 44100.0 };
    for (double rate : rates)
    {
        check(h.configure(rate, 512), "rate switch: configure failed");
        h.settleSeconds(0.05);
        const double rms = h.run(static_cast<int>(rate * 0.1), InputMode::Sine);
        check(h.finite && rms > 0.005 && h.peak <= 2.0,
              "rate switch: died/unbounded at " + std::to_string(rate));
    }

    check(h.configure(44100.0, 512, 1), "rate switch: mono configure failed");
    check(h.run(4096, InputMode::Sine) > 0.005, "rate switch: mono dead after switch");
    check(h.configure(44100.0, 512, 2), "rate switch: stereo configure failed");
    check(h.run(4096, InputMode::Sine) > 0.005, "rate switch: stereo dead after switch");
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
    h.setRaw("predelay", 25.0);
    h.setRaw("wash", 65.0);
    h.setRaw("decay", 3.0);
    h.setRaw("dry", 40.0);
    h.setRaw("wet", 90.0);
    h.setCardIndex(9);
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


void testHostileParameters()
{
    std::printf("[test] hostile parameter values (NaN/Inf automation)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();

    // A hostile/broken host can push non-finite normalised values. NaN
    // passes std::clamp untouched, so the DSP must range-check every
    // parameter read (sanitizeParam) before it reaches a smoother or an
    // index computation.
    const float poisons[] = { std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity(),
                              -std::numeric_limits<float>::infinity() };
    int poisonIndex = 0;
    for (auto* param : h.proc.getParameters())
    {
        param->setValueNotifyingHost(poisons[poisonIndex % 3]);
        ++poisonIndex;
    }
    for (int i = 0; i < 20; ++i)
        h.run(512, InputMode::Noise);
    check(h.finite, "hostile params: non-finite output escaped");
    check(h.peak <= 2.0, "hostile params: output above guard");

    h.setAllDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
    h.setRaw("predelay", 0.0);
    h.settleSeconds(0.3);
    const double rms = h.run(22050, InputMode::Sine);
    check(h.finite && rms > 0.02, "hostile params: engine did not recover");
}

void testProcessBeforePrepare()
{
    std::printf("[test] processBlock before prepareToPlay is a safe no-op\n");
    PluginProcessor proc; // never prepared: capacities are zero
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    for (int i = 0; i < 256; ++i)
    {
        buf.setSample(0, i, 0.25f);
        buf.setSample(1, i, -0.25f);
    }
    juce::MidiBuffer midi;
    proc.processBlock(buf, midi); // must not crash; buffer untouched
    bool untouched = true;
    for (int i = 0; i < 256; ++i)
        if (buf.getSample(0, i) != 0.25f || buf.getSample(1, i) != -0.25f)
            untouched = false;
    check(untouched, "before prepare: buffer was modified");
}

double rmsDifference(const std::vector<float>& a, const std::vector<float>& b)
{
    const size_t n = std::min(a.size(), b.size());
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        sum += d * d;
    }
    return n > 0 ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
}

std::vector<float> renderAudibleProbe(const std::function<void(Host&)>& apply,
                                      const std::map<const char*, double>& baseOverrides)
{
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (const auto& [id, v] : baseOverrides)
        h.setRaw(id, v);
    apply(h);
    h.settleSeconds(0.3);
    h.resetInputState();
    std::vector<float> out;
    h.run(22050, InputMode::Noise, &out);
    check(h.finite && h.peak <= 2.0, "audible probe: unbounded/non-finite");
    return out;
}

void testEveryParameterAudible()
{
    std::printf("[test] every parameter audibly changes the render\n");
    struct FlipCase { const char* id; double lo; double hi; };
    const FlipCase cases[] = {
        { "predelay", 0.0, 100.0 },
        { "earlylevel", 0.0, 100.0 },
        { "edge", 0.0, 100.0 },
        { "wash", 0.0, 100.0 },
        { "decay", 0.3, 8.0 },
        { "size", 20.0, 200.0 },
        { "damphigh", 0.0, 100.0 },
        { "dampmid", 0.0, 100.0 },
        { "damplow", 0.0, 100.0 },
        { "harmonics", 0.0, 100.0 },
        { "moddepth", 0.0, 100.0 },
        { "modrate", 0.05, 8.0 },
        { "dry", 0.0, 100.0 },
        { "wet", 0.0, 100.0 },
    };

    for (const auto& c : cases)
    {
        // Base probe: pure wet, so flips measure the wet engine. Two cases
        // need a companion setting to be audible at all (Edge needs ER on;
        // Mod Rate needs depth on).
        std::map<const char*, double> base { { "dry", 0.0 }, { "wet", 100.0 } };
        if (std::string(c.id) == "edge")
            base["earlylevel"] = 100.0;
        if (std::string(c.id) == "modrate")
            base["moddepth"] = 100.0;
        if (std::string(c.id) == "harmonics")
        {
            // Saturation only bites at level: run the loop hotter
            // (long decay, large size) so the probe measures the effect
            // where it actually lives.
            base["decay"] = 8.0;
            base["size"] = 200.0;
        }
        if (std::string(c.id) == "dry")
            base["dry"] = 100.0; // flipped below anyway; keeps wet audible in both renders' base

        const char* id = c.id;
        const double lo = c.lo;
        const double hi = c.hi;
        const auto atLo = renderAudibleProbe([id, lo](Host& h) { h.setRaw(id, lo); }, base);
        const auto atHi = renderAudibleProbe([id, hi](Host& h) { h.setRaw(id, hi); }, base);
        const double diff = rmsDifference(atLo, atHi);
        std::printf("  [note] %-12s rms difference = %.5f\n", c.id, diff);
        check(atLo.size() == atHi.size() && !atLo.empty(), std::string(c.id) + ": probe size mismatch");
        check(diff > 0.001, std::string(c.id) + ": min/max renders barely differ");
    }
}

void testEveryCardAudible()
{
    std::printf("[test] every card morphs the render vs Matsu\n");
    const std::map<const char*, double> base { { "dry", 0.0 }, { "wet", 100.0 } };
    const auto matsu = renderAudibleProbe([](Host& h) { h.setCardIndex(0); }, base);
    for (int index = 1; index < 12; ++index)
    {
        const auto other = renderAudibleProbe(
            [index](Host& h) { h.setCardIndex(index); }, base);
        const double diff = rmsDifference(matsu, other);
        std::printf("  [note] card %2d rms difference vs Matsu = %.5f\n", index, diff);
        check(other.size() == matsu.size() && !matsu.empty(), "card: probe size mismatch");
        check(diff > 0.001, "card " + std::to_string(index) + ": render barely differs from Matsu");
    }
}

} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;

    testParameterRecord();
    testImpulseAlive();
    testPureWetDelayedHead();
    testWetZeroExactDry();
    testTexturesSilentAtZero();
    testDcBehaviour();
    testDecayGate();
    testWorstCaseBounded(44100.0);
    testWorstCaseBounded(96000.0);
    testWorstCaseBounded(192000.0);
    testWorstCaseYanagi();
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
    testHostileParameters();
    testProcessBeforePrepare();
    testEveryParameterAudible();
    testEveryCardAudible();

    std::printf("%s (%d failure(s), %d checks)\n",
                failures == 0 ? "PASS" : "FAIL", failures, checks);
    return failures == 0 ? 0 : 1;
}
