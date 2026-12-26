// YoinReverb headless suite. Lives in the plugin folder per the task rules
// (not in tools/headless-test/plugins/); build.sh is pointed at it with the
// TESTS environment override. Criteria were fixed in DESIGN.md before runs.
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{
int g_failures = 0;
int g_checks = 0;

void check(bool ok, const char* name)
{
    ++g_checks;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        ++g_failures;
}

juce::AudioParameterFloat* floatParam(PluginProcessor& proc, const char* id)
{
    for (auto* p : proc.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return dynamic_cast<juce::AudioParameterFloat*>(p);
    return nullptr;
}

juce::AudioParameterChoice* choiceParam(PluginProcessor& proc, const char* id)
{
    for (auto* p : proc.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return dynamic_cast<juce::AudioParameterChoice*>(p);
    return nullptr;
}

void setRaw(PluginProcessor& proc, const char* id, double raw)
{
    auto* p = floatParam(proc, id);
    if (p == nullptr)
    {
        std::printf("missing float parameter %s\n", id);
        ++g_failures;
        return;
    }
    const auto range = p->getNormalisableRange();
    const float clamped = juce::jlimit(range.start, range.end, static_cast<float>(raw));
    p->setValueNotifyingHost(range.convertTo0to1(clamped));
}

double getRaw(PluginProcessor& proc, const char* id)
{
    auto* p = floatParam(proc, id);
    return p != nullptr ? static_cast<double>(*p) : 0.0;
}

void setChoice(PluginProcessor& proc, const char* id, int index)
{
    auto* p = choiceParam(proc, id);
    if (p == nullptr)
    {
        std::printf("missing choice parameter %s\n", id);
        ++g_failures;
        return;
    }
    const int n = p->choices.size();
    const int idx = juce::jlimit(0, n - 1, index);
    p->setValueNotifyingHost(n > 1 ? static_cast<float>(idx) / static_cast<float>(n - 1) : 0.0f);
}

void resetDefaults(PluginProcessor& proc)
{
    for (auto* p : proc.getParameters())
        p->setValueNotifyingHost(p->getDefaultValue());
}

void prepareProc(PluginProcessor& proc, double sr, int channels, int blockSize)
{
    proc.setPlayConfigDetails(channels, channels, sr, blockSize);
    proc.setRateAndBufferSizeDetails(sr, blockSize);
    proc.prepareToPlay(sr, blockSize);
}

enum class SignalMode { Impulse, NoiseBurst, SineBurst, DcBurst, Hostile, ContinuousSine };

struct StereoSignal
{
    std::vector<double> left;
    std::vector<double> right;
};

StereoSignal makeSignal(int totalSamples, double sr, SignalMode mode, double amp, double freqHz, int burstSamples)
{
    StereoSignal sig;
    sig.left.assign(static_cast<size_t>(totalSamples), 0.0);
    sig.right.assign(static_cast<size_t>(totalSamples), 0.0);
    unsigned int lcg = 22222u;
    const auto noise = [&lcg]()
    {
        lcg = lcg * 1664525u + 1013904223u;
        return (static_cast<double>((lcg >> 9) & 0x7FFFFFu) / 4194304.0 - 1.0);
    };

    for (int n = 0; n < totalSamples; ++n)
    {
        double l = 0.0;
        double r = 0.0;
        const bool inBurst = n < burstSamples;
        switch (mode)
        {
            case SignalMode::Impulse:
                if (n == 0) { l = amp; r = amp * 0.8; }
                break;
            case SignalMode::NoiseBurst:
                if (inBurst) { l = amp * noise(); r = amp * noise(); }
                break;
            case SignalMode::SineBurst:
                if (inBurst)
                {
                    const double ph = 6.283185307179586 * freqHz * static_cast<double>(n) / sr;
                    l = amp * std::sin(ph);
                    r = amp * 0.8 * std::cos(ph);
                }
                break;
            case SignalMode::ContinuousSine:
            {
                const double ph = 6.283185307179586 * freqHz * static_cast<double>(n) / sr;
                l = amp * std::sin(ph);
                r = amp * 0.8 * std::cos(ph);
                break;
            }
            case SignalMode::DcBurst:
                if (inBurst) { l = amp; r = amp; }
                break;
            case SignalMode::Hostile:
            {
                const int seg = (n / 512) % 5;
                const double values[5] = { 10.0, -1000.0, 5.0 * std::sin(0.01 * static_cast<double>(n)), 100000.0, -3.0 };
                l = values[seg];
                r = -values[seg] * 0.7;
                break;
            }
        }
        sig.left[static_cast<size_t>(n)] = l;
        sig.right[static_cast<size_t>(n)] = r;
    }
    return sig;
}

StereoSignal renderSignal(PluginProcessor& proc, const StereoSignal& input, int blockSize, int channels)
{
    StereoSignal out;
    const int total = static_cast<int>(input.left.size());
    out.left.assign(static_cast<size_t>(total), 0.0);
    out.right.assign(static_cast<size_t>(total), 0.0);
    juce::MidiBuffer midi;

    for (int start = 0; start < total; start += blockSize)
    {
        const int n = std::min(blockSize, total - start);
        if (channels == 1)
        {
            juce::AudioBuffer<float> buffer(1, n);
            for (int i = 0; i < n; ++i)
                buffer.setSample(0, i, static_cast<float>(input.left[static_cast<size_t>(start + i)]));
            proc.processBlock(buffer, midi);
            for (int i = 0; i < n; ++i)
            {
                const double v = buffer.getSample(0, i);
                out.left[static_cast<size_t>(start + i)] = v;
                out.right[static_cast<size_t>(start + i)] = v;
            }
        }
        else
        {
            juce::AudioBuffer<float> buffer(2, n);
            for (int i = 0; i < n; ++i)
            {
                buffer.setSample(0, i, static_cast<float>(input.left[static_cast<size_t>(start + i)]));
                buffer.setSample(1, i, static_cast<float>(input.right[static_cast<size_t>(start + i)]));
            }
            proc.processBlock(buffer, midi);
            for (int i = 0; i < n; ++i)
            {
                out.left[static_cast<size_t>(start + i)] = buffer.getSample(0, i);
                out.right[static_cast<size_t>(start + i)] = buffer.getSample(1, i);
            }
        }
    }
    return out;
}

double peakOf(const std::vector<double>& v, int from, int to)
{
    double peak = 0.0;
    const int end = std::min(to, static_cast<int>(v.size()));
    for (int i = from; i < end; ++i)
        peak = std::max(peak, std::abs(v[static_cast<size_t>(i)]));
    return peak;
}

double rmsOf(const std::vector<double>& v, int from, int to)
{
    double sum = 0.0;
    const int end = std::min(to, static_cast<int>(v.size()));
    if (end <= from)
        return 0.0;
    for (int i = from; i < end; ++i)
    {
        const double x = v[static_cast<size_t>(i)];
        sum += x * x;
    }
    return std::sqrt(sum / static_cast<double>(end - from));
}

double meanOf(const std::vector<double>& v, int from, int to)
{
    double sum = 0.0;
    const int end = std::min(to, static_cast<int>(v.size()));
    if (end <= from)
        return 0.0;
    for (int i = from; i < end; ++i)
        sum += v[static_cast<size_t>(i)];
    return sum / static_cast<double>(end - from);
}

bool finiteBounded(const StereoSignal& sig, double limit)
{
    for (double v : sig.left)
        if (!(v >= -limit && v <= limit))
            return false;
    for (double v : sig.right)
        if (!(v >= -limit && v <= limit))
            return false;
    return true;
}

double peakBoth(const StereoSignal& sig)
{
    return std::max(peakOf(sig.left, 0, static_cast<int>(sig.left.size())),
                    peakOf(sig.right, 0, static_cast<int>(sig.right.size())));
}

double maxDiff(const StereoSignal& a, const StereoSignal& b)
{
    double d = 0.0;
    const size_t n = std::min(a.left.size(), b.left.size());
    for (size_t i = 0; i < n; ++i)
    {
        d = std::max(d, std::abs(a.left[i] - b.left[i]));
        d = std::max(d, std::abs(a.right[i] - b.right[i]));
    }
    return d;
}

using FloatOverrides = std::map<std::string, double>;
using ChoiceOverrides = std::map<std::string, int>;

StereoSignal runScenario(const FloatOverrides& floats, const ChoiceOverrides& choices,
                         double sr, double seconds, SignalMode mode, double amp, double freqHz,
                         double burstSeconds, int blockSize = 512, int channels = 2)
{
    PluginProcessor proc;
    resetDefaults(proc);
    for (const auto& kv : floats)
        setRaw(proc, kv.first.c_str(), kv.second);
    for (const auto& kv : choices)
        setChoice(proc, kv.first.c_str(), kv.second);
    prepareProc(proc, sr, channels, 512);

    const int total = static_cast<int>(std::lround(seconds * sr));
    const int burst = static_cast<int>(std::lround(burstSeconds * sr));
    auto input = makeSignal(total, sr, mode, amp, freqHz, burst);
    return renderSignal(proc, input, blockSize, channels);
}

void checkDecayGate(const char* name, const StereoSignal& out, double sr, double burstSeconds, double totalSeconds)
{
    const int total = static_cast<int>(out.left.size());
    const int burstPeakEnd = static_cast<int>(std::lround(burstSeconds * sr));
    const double burstPeak = std::max(peakOf(out.left, 0, burstPeakEnd), peakOf(out.right, 0, burstPeakEnd));
    const int lastStart = static_cast<int>(std::lround((totalSeconds - 1.0) * sr));
    const double lastRms = std::max(rmsOf(out.left, lastStart, total), rmsOf(out.right, lastStart, total));
    const int prevStart = static_cast<int>(std::lround((totalSeconds - 2.0) * sr));
    const double prevRms = std::max(rmsOf(out.left, prevStart, lastStart), rmsOf(out.right, prevStart, lastStart));

    std::printf("  [%s] burstPeak=%.6f last1sRms=%.3e prev1sRms=%.3e relDb=%.1f\n", name, burstPeak, lastRms, prevRms,
                (burstPeak > 0.0 && lastRms > 0.0) ? 20.0 * std::log10(lastRms / burstPeak) : -999.0);
    check(finiteBounded(out, 2.0), (std::string(name) + " bounded <=2.0").c_str());
    check(lastRms <= burstPeak * 0.001, (std::string(name) + " decay gate -60dB").c_str());
    // A tail that has decayed to exact digital zero in both windows is
    // stronger than "still falling", not a failure of it.
    check(lastRms < prevRms || lastRms == 0.0, (std::string(name) + " still falling (or silent)").c_str());
}
} // namespace

int main(int argc, char* argv[])
{
    juce::ignoreUnused(argc, argv);
    const juce::ScopedNoDenormals ftz; // pin FTZ/DAZ (realtime-safety rules)

    const double sr = 44100.0;

    // ---- 1. Parameter record audit (DESIGN.md §7 table) -------------------
    {
        PluginProcessor proc;
        check(static_cast<int>(proc.getParameters().size()) == 17, "record: 17 parameters");

        struct Expected { const char* id; double start; double end; double def; double skewCentre; };
        const Expected expected[] = {
            { "pre_delay", 0.0, 200.0, 10.0, 25.0 },
            { "early_level", 0.0, 100.0, 40.0, 50.0 },
            { "edge", 0.0, 100.0, 30.0, 50.0 },
            { "wash", 0.0, 100.0, 55.0, 50.0 },
            { "decay", 0.2, 8.0, 2.8, 2.0 },
            { "size", 50.0, 150.0, 100.0, 100.0 },
            { "damp_high", 0.0, 100.0, 45.0, 50.0 },
            { "damp_mid", 0.0, 100.0, 25.0, 50.0 },
            { "damp_low", 0.0, 100.0, 15.0, 50.0 },
            { "harmonics", 0.0, 100.0, 0.0, 50.0 },
            { "mod_depth", 0.0, 100.0, 35.0, 50.0 },
            { "mod_rate", 0.05, 2.5, 0.35, 0.4 },
            { "dry", 0.0, 100.0, 100.0, 50.0 },
            { "wet", 0.0, 100.0, 80.0, 50.0 },
            { "card_morph", 0.0, 100.0, 0.0, 50.0 },
        };
        for (const auto& e : expected)
        {
            auto* p = floatParam(proc, e.id);
            bool ok = p != nullptr;
            if (ok)
            {
                const auto range = p->getNormalisableRange();
                const double defRaw = range.convertFrom0to1(static_cast<juce::AudioProcessorParameter*>(p)->getDefaultValue());
                const double centreRaw = range.convertFrom0to1(0.5f);
                ok = std::abs(static_cast<double>(range.start) - e.start) < 1e-4
                     && std::abs(static_cast<double>(range.end) - e.end) < 1e-4
                     && std::abs(defRaw - e.def) < 1e-3
                     && std::abs(static_cast<double>(centreRaw) - e.skewCentre) < 1e-3;
                if (!ok)
                    std::printf("  %s range=[%f,%f] def=%f centre(0.5)=%f expected def=%f centre=%f\n",
                                e.id, range.start, range.end, defRaw, centreRaw, e.def, e.skewCentre);
            }
            check(ok, (std::string("record: ") + e.id).c_str());
        }

        bool choicesOk = true;
        const char* expectedCards[12] = { "Jan Matsu", "Feb Ume", "Mar Sakura", "Apr Fuji",
                                          "May Ayame", "Jun Botan", "Jul Hagi", "Aug Susuki",
                                          "Sep Kiku", "Oct Momiji", "Nov Yanagi", "Dec Kiri" };
        for (const char* id : { "card_a", "card_b" })
        {
            auto* c = choiceParam(proc, id);
            if (c == nullptr || c->choices.size() != 12)
                choicesOk = false;
            else
                for (int i = 0; i < 12; ++i)
                    if (c->choices[i] != expectedCards[i])
                        choicesOk = false;
        }
        auto* cardA = choiceParam(proc, "card_a");
        auto* cardB = choiceParam(proc, "card_b");
        choicesOk = choicesOk && cardA != nullptr && cardB != nullptr
                    && cardA->getIndex() == 0 && cardB->getIndex() == 10;
        check(choicesOk, "record: card choices order + defaults (Jan A, Nov B)");

        resetDefaults(proc);
        check(floatParam(proc, "pre_delay")->getCurrentValueAsText().contains("ms"), "units: pre_delay ms");
        check(floatParam(proc, "decay")->getCurrentValueAsText().contains("s"), "units: decay s");
        check(floatParam(proc, "mod_rate")->getCurrentValueAsText().contains("Hz"), "units: mod_rate Hz");
        check(floatParam(proc, "dry")->getCurrentValueAsText().contains("%"), "units: dry %");
        check(proc.getProgramName(0) == "Default" && proc.getNumPrograms() == 1, "program: Default/1");
        check(proc.supportsDoublePrecisionProcessing(), "double precision supported");
    }

    // ---- 2. Neutrals --------------------------------------------------------
    {
        auto input = makeSignal(static_cast<int>(sr), sr, SignalMode::ContinuousSine, 0.5, 440.0, static_cast<int>(sr));
        PluginProcessor proc;
        resetDefaults(proc);
        setRaw(proc, "wet", 0.0);
        prepareProc(proc, sr, 2, 512);
        auto out = renderSignal(proc, input, 512, 2);
        check(maxDiff(out, input) < 1e-4, "neutral: Wet 0% + Dry 100% nulls to dry");
    }
    {
        const auto pureA = runScenario({}, { { "card_a", 3 }, { "card_b", 0 } }, sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        const auto pureB = runScenario({}, { { "card_a", 0 }, { "card_b", 3 } }, sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        // reuse morph via float overrides below (separate scenarios)
        (void) pureA; (void) pureB;
        const auto morph0 = runScenario({ { "card_morph", 0.0 } }, { { "card_a", 3 }, { "card_b", 9 } },
                                        sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        const auto morph100AsA = runScenario({}, { { "card_a", 3 }, { "card_b", 9 } },
                                             sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        const auto morph100 = runScenario({ { "card_morph", 100.0 } }, { { "card_a", 3 }, { "card_b", 9 } },
                                          sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        const auto pureOct = runScenario({}, { { "card_a", 9 }, { "card_b", 0 } },
                                         sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        check(maxDiff(morph0, morph100AsA) < 1e-6, "neutral: Morph 0% is exactly Card A");
        check(maxDiff(morph100, pureOct) < 1e-6, "neutral: Morph 100% is exactly Card B");
        const auto morph50 = runScenario({ { "card_morph", 50.0 } }, { { "card_a", 3 }, { "card_b", 9 } },
                                         sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        check(maxDiff(morph50, morph0) > 1e-4, "morph: 50% actually blends (differs from A)");
        check(finiteBounded(morph50, 2.0), "morph: 50% bounded");
    }
    {
        const auto wash0 = runScenario({ { "wash", 0.0 } }, {}, sr, 1.5, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        const int tailStart = static_cast<int>(sr * 0.5);
        check(rmsOf(wash0.left, tailStart, static_cast<int>(wash0.left.size())) > 1e-4,
              "wash: 0% still produces FDN tail (not dead)");
        const auto depth0 = runScenario({ { "mod_depth", 0.0 } }, {}, sr, 1.5, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
        check(finiteBounded(depth0, 2.0) && rmsOf(depth0.left, tailStart, static_cast<int>(depth0.left.size())) > 1e-4,
              "mod depth 0%: bounded tail");
    }

    // ---- 3. Safety + decay gates -------------------------------------------
    {
        const auto out = runScenario({}, {}, sr, 7.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5);
        checkDecayGate("defaults", out, sr, 0.5, 7.0);
        const int n = static_cast<int>(out.left.size());
        const double dc = std::max(std::abs(meanOf(out.left, n - static_cast<int>(sr), n)),
                                   std::abs(meanOf(out.right, n - static_cast<int>(sr), n)));
        std::printf("  [defaults] output DC last 1s = %.3e\n", dc);
        check(dc <= 1e-3, "defaults: output DC ~0 after excitation");
    }
    {
        FloatOverrides allMax { { "pre_delay", 200.0 }, { "early_level", 100.0 }, { "edge", 100.0 },
                                { "wash", 100.0 }, { "decay", 8.0 }, { "size", 150.0 },
                                { "damp_high", 100.0 }, { "damp_mid", 100.0 }, { "damp_low", 100.0 },
                                { "harmonics", 100.0 }, { "mod_depth", 100.0 }, { "mod_rate", 2.5 },
                                { "dry", 100.0 }, { "wet", 100.0 }, { "card_morph", 100.0 } };
        const auto out = runScenario(allMax, { { "card_a", 0 }, { "card_b", 11 } },
                                     sr, 16.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5);
        checkDecayGate("all-max", out, sr, 0.5, 16.0);
    }
    {
        FloatOverrides worstLow { { "decay", 8.0 }, { "size", 150.0 }, { "damp_high", 0.0 },
                                  { "damp_mid", 0.0 }, { "damp_low", 0.0 }, { "harmonics", 100.0 },
                                  { "wet", 100.0 }, { "wash", 100.0 }, { "mod_depth", 100.0 } };
        const auto out = runScenario(worstLow, {}, sr, 12.0, SignalMode::SineBurst, 0.9, 50.0, 0.5);
        checkDecayGate("50Hz max-decay no-damping", out, sr, 0.5, 12.0);
    }
    {
        const auto out = runScenario({}, {}, sr, 2.0, SignalMode::Hostile, 1.0, 0.0, 2.0);
        std::printf("  [hostile] peak=%.4f\n", peakBoth(out));
        check(finiteBounded(out, 2.0), "hostile input: finite and <=2.0");
    }
    {
        const auto out = runScenario({}, {}, sr, 5.0, SignalMode::DcBurst, 0.5, 0.0, 2.0);
        const int n = static_cast<int>(out.left.size());
        const double dc = std::max(std::abs(meanOf(out.left, n - static_cast<int>(sr), n)),
                                   std::abs(meanOf(out.right, n - static_cast<int>(sr), n)));
        std::printf("  [dc-step] peak=%.4f DC last 1s=%.3e\n", peakBoth(out), dc);
        check(finiteBounded(out, 2.0) && dc <= 1e-3, "DC step: bounded, DC decays to ~0");
    }
    {
        // Silence in → silence out (wet state starts at zero).
        const auto out = runScenario({}, {}, sr, 1.0, SignalMode::NoiseBurst, 0.0, 0.0, 0.0);
        check(peakBoth(out) == 0.0, "silence in: exact silence out");
    }

    // ---- 4. Endpoint sweep (each parameter min/max, others default) -------
    {
        const char* floatIds[] = { "pre_delay", "early_level", "edge", "wash", "decay", "size",
                                   "damp_high", "damp_mid", "damp_low", "harmonics", "mod_depth",
                                   "mod_rate", "dry", "wet", "card_morph" };
        bool sweepOk = true;
        for (const char* id : floatIds)
        {
            PluginProcessor probe;
            auto* p = floatParam(probe, id);
            const auto range = p->getNormalisableRange();
            for (double raw : { static_cast<double>(range.start), static_cast<double>(range.end) })
            {
                const auto out = runScenario({ { id, raw } }, {}, sr, 1.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.25);
                if (!finiteBounded(out, 2.0))
                {
                    sweepOk = false;
                    std::printf("  sweep FAIL %s=%f peak=%.4f\n", id, raw, peakBoth(out));
                }
            }
        }
        check(sweepOk, "endpoint sweep: every float at min/max bounded");
    }
    {
        // Automation sweep while rendering.
        PluginProcessor proc;
        resetDefaults(proc);
        prepareProc(proc, sr, 2, 512);
        auto input = makeSignal(static_cast<int>(sr * 2.0), sr, SignalMode::NoiseBurst, 0.5, 0.0, static_cast<int>(sr * 2.0));
        StereoSignal out;
        out.left.assign(input.left.size(), 0.0);
        out.right.assign(input.right.size(), 0.0);
        juce::MidiBuffer midi;
        const int block = 512;
        for (int start = 0, blk = 0; start < static_cast<int>(input.left.size()); start += block, ++blk)
        {
            const double t = static_cast<double>(blk) / 86.0;
            setRaw(proc, "decay", 0.2 + 7.8 * (0.5 + 0.5 * std::sin(t)));
            setRaw(proc, "wash", 100.0 * (0.5 + 0.5 * std::cos(t * 1.3)));
            setRaw(proc, "card_morph", 100.0 * (0.5 + 0.5 * std::sin(t * 0.7)));
            setRaw(proc, "size", 50.0 + 100.0 * (0.5 + 0.5 * std::cos(t * 0.9)));
            const int n = std::min(block, static_cast<int>(input.left.size()) - start);
            juce::AudioBuffer<float> buffer(2, n);
            for (int i = 0; i < n; ++i)
            {
                buffer.setSample(0, i, static_cast<float>(input.left[static_cast<size_t>(start + i)]));
                buffer.setSample(1, i, static_cast<float>(input.right[static_cast<size_t>(start + i)]));
            }
            proc.processBlock(buffer, midi);
            for (int i = 0; i < n; ++i)
            {
                out.left[static_cast<size_t>(start + i)] = buffer.getSample(0, i);
                out.right[static_cast<size_t>(start + i)] = buffer.getSample(1, i);
            }
        }
        check(finiteBounded(out, 2.0), "automation sweep: bounded");
    }

    // ---- 5. Block/rate invariance, zero/oversized, mono, double -----------
    {
        const auto in512 = runScenario({}, {}, sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5, 512);
        const auto in64 = runScenario({}, {}, sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5, 64);
        const double d = maxDiff(in512, in64);
        const double relDb = 20.0 * std::log10(std::max(1e-12, d / std::max(1e-12, peakBoth(in512))));
        std::printf("  [partition] 64 vs 512 maxDiff=%.3e (%.1f dB rel peak)\n", d, relDb);
        check(d <= peakBoth(in512) * 1e-4, "partition invariance 64 vs 512 (-80 dB rel peak)");
    }
    {
        const auto out96 = runScenario({}, {}, 96000.0, 3.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5);
        const int n96 = static_cast<int>(out96.left.size());
        const double tail96 = rmsOf(out96.left, n96 - 48000, n96);
        const auto out192 = runScenario({}, {}, 192000.0, 1.5, SignalMode::NoiseBurst, 0.5, 0.0, 0.5);
        std::printf("  [rates] 96k peak=%.4f tailRms=%.3e | 192k peak=%.4f\n",
                    peakBoth(out96), tail96, peakBoth(out192));
        check(finiteBounded(out96, 2.0) && finiteBounded(out192, 2.0), "rates 96k/192k bounded");
        check(peakBoth(out96) > 0.01 && tail96 > 0.0, "rates 96k: wet tail present");
    }
    {
        PluginProcessor proc;
        resetDefaults(proc);
        prepareProc(proc, sr, 2, 512);
        juce::MidiBuffer midi;
        auto chunk = makeSignal(512, sr, SignalMode::NoiseBurst, 0.5, 0.0, 512);
        juce::AudioBuffer<float> buffer(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buffer.setSample(0, i, static_cast<float>(chunk.left[static_cast<size_t>(i)]));
            buffer.setSample(1, i, static_cast<float>(chunk.right[static_cast<size_t>(i)]));
        }
        proc.processBlock(buffer, midi);
        juce::AudioBuffer<float> empty(2, 0);
        proc.processBlock(empty, midi); // zero-length must be a no-op
        proc.processBlock(buffer, midi);
        bool ok = true;
        for (int i = 0; i < 512; ++i)
            ok = ok && std::isfinite(buffer.getSample(0, i)) && std::abs(buffer.getSample(0, i)) <= 2.0f;
        check(ok, "zero-length block tolerated");

        const auto big = runScenario({}, {}, sr, 0.5, SignalMode::NoiseBurst, 0.5, 0.0, 0.5, 16384);
        check(finiteBounded(big, 2.0), "oversized single block (16384) bounded");
    }
    {
        const auto mono = runScenario({}, {}, sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5, 512, 1);
        const int tail = static_cast<int>(sr * 1.5);
        check(finiteBounded(mono, 2.0) && rmsOf(mono.left, tail, static_cast<int>(mono.left.size())) > 1e-5,
              "mono: bounded with wet tail");
    }
    {
        PluginProcessor proc;
        resetDefaults(proc);
        prepareProc(proc, sr, 2, 512);
        auto input = makeSignal(static_cast<int>(sr * 2.0), sr, SignalMode::NoiseBurst, 0.5, 0.0, static_cast<int>(sr * 0.5));
        juce::AudioBuffer<double> buffer(2, 512);
        juce::MidiBuffer midi;
        double peak = 0.0;
        for (int start = 0; start < static_cast<int>(input.left.size()); start += 512)
        {
            const int n = std::min(512, static_cast<int>(input.left.size()) - start);
            for (int i = 0; i < n; ++i)
            {
                buffer.setSample(0, i, input.left[static_cast<size_t>(start + i)]);
                buffer.setSample(1, i, input.right[static_cast<size_t>(start + i)]);
            }
            proc.processBlock(buffer, midi);
            for (int i = 0; i < n; ++i)
                peak = std::max(peak, std::abs(buffer.getSample(0, i)));
        }
        check(std::isfinite(peak) && peak <= 2.0 && peak > 0.01, "double processBlock: bounded, audible");
    }

    // ---- 6. State round-trip + corrupt state -------------------------------
    {
        const FloatOverrides floats { { "decay", 5.0 }, { "wash", 80.0 }, { "card_morph", 35.0 },
                                      { "damp_high", 70.0 }, { "wet", 90.0 }, { "pre_delay", 40.0 } };
        const ChoiceOverrides choices { { "card_a", 5 }, { "card_b", 8 } };
        const auto reference = runScenario(floats, choices, sr, 2.0, SignalMode::NoiseBurst, 0.5, 0.0, 0.5);

        PluginProcessor a;
        resetDefaults(a);
        for (const auto& kv : floats)
            setRaw(a, kv.first.c_str(), kv.second);
        for (const auto& kv : choices)
            setChoice(a, kv.first.c_str(), kv.second);
        juce::MemoryBlock blob;
        a.getStateInformation(blob);
        check(!blob.isEmpty(), "state: save produces data");

        PluginProcessor b;
        resetDefaults(b);
        b.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        prepareProc(b, sr, 2, 512);
        auto input = makeSignal(static_cast<int>(sr * 2.0), sr, SignalMode::NoiseBurst, 0.5, 0.0, static_cast<int>(sr * 0.5));
        const auto restored = renderSignal(b, input, 512, 2);
        check(maxDiff(reference, restored) < 1e-6, "state: load reproduces render");

        // Garbage bytes and truncated state must not crash or blast.
        PluginProcessor c;
        resetDefaults(c);
        const unsigned char garbage[] = { 0xFF, 0x00, 0x42, 0x13, 0x37, 0xFE, 0x01, 0x99 };
        c.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
        c.setStateInformation(blob.getData(), 8);
        prepareProc(c, sr, 2, 512);
        const auto afterCorrupt = renderSignal(c, input, 512, 2);
        check(finiteBounded(afterCorrupt, 2.0), "state: garbage/truncated state safe");

        // Out-of-range values are clamped to legal ranges at load.
        PluginProcessor d;
        juce::XmlElement xml("yoinreverb");
        xml.setAttribute("decay", 9999.0);
        xml.setAttribute("size", -50.0);
        xml.setAttribute("card_a", 99);
        xml.setAttribute("wet", 1.0e9);
        juce::MemoryBlock corruptBlob;
        juce::AudioProcessor::copyXmlToBinary(xml, corruptBlob);
        d.setStateInformation(corruptBlob.getData(), static_cast<int>(corruptBlob.getSize()));
        const bool clamped = std::abs(getRaw(d, "decay") - 8.0) < 1e-4
                             && std::abs(getRaw(d, "size") - 50.0) < 1e-4
                             && std::abs(getRaw(d, "wet") - 100.0) < 1e-4
                             && choiceParam(d, "card_a")->getIndex() == 11;
        check(clamped, "state: out-of-range values clamped at load");
        prepareProc(d, sr, 2, 512);
        const auto afterRange = renderSignal(d, input, 512, 2);
        check(finiteBounded(afterRange, 2.0), "state: clamped-state render bounded");
    }

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
