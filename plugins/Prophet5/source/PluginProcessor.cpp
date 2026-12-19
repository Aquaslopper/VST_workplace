#include "PluginProcessor.h"
#include "Prophet5Editor.h"

namespace
{
bool parseFloatStrict(const juce::String& raw, float& out) noexcept
{
    const auto s = raw.trim();
    if (s.isEmpty() || !s.containsOnly("0123456789.-+eE") || !s.containsAnyOf("0123456789"))
        return false;
    const auto lower = s.toLowerCase();
    if (lower.contains("inf") || lower.contains("nan"))
        return false;
    const float val = s.getFloatValue();
    if (!prophet5::finiteValue(val))
        return false;
    out = val;
    return true;
}

std::unique_ptr<juce::AudioParameterFloat> makePctParam(const char* id, const char* name, float defVal)
{
    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name,
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), defVal,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(
                [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })
            .withValueFromStringFunction(
                [defVal](const juce::String& text)
                {
                    float pct = 0.0f;
                    if (!parseFloatStrict(text.trim().replace("%", ""), pct))
                        return defVal;
                    return std::clamp(pct * 0.01f, 0.0f, 1.0f);
                }));
}

std::unique_ptr<juce::AudioParameterFloat> makeBipolarPctParam(const char* id, const char* name, float defVal)
{
    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name,
        juce::NormalisableRange<float>(-1.0f, 1.0f, 0.001f), defVal,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(
                [](float v, int)
                {
                    const int pct = juce::roundToInt(v * 100.0f);
                    return (pct > 0 ? "+" : "") + juce::String(pct) + "%";
                })
            .withValueFromStringFunction(
                [defVal](const juce::String& text)
                {
                    float pct = 0.0f;
                    if (!parseFloatStrict(text.trim().replace("%", ""), pct))
                        return defVal;
                    return std::clamp(pct * 0.01f, -1.0f, 1.0f);
                }));
}

std::unique_ptr<juce::AudioParameterFloat> makeVolumeParam(const char* id, const char* name, float defGain)
{
    // Stored value remains linear gain [0.0, 1.0] so saved projects and
    // factory presets stay compatible; display and text entry are true dB
    // matching the gain applied in Prophet5DSP.h (-inf dB .. 0.0 dB).
    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name,
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f, 0.5f), defGain,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(
                [](float v, int)
                {
                    if (v <= 0.0005f)
                        return juce::String("-inf dB");
                    const float db = 20.0f * std::log10(v);
                    if (std::abs(db) < 0.05f)
                        return juce::String("0.0 dB");
                    return juce::String(db, 1) + " dB";
                })
            .withValueFromStringFunction(
                [](const juce::String& text)
                {
                    const auto trimmed = text.trim().toLowerCase();
                    if (trimmed.isEmpty() || trimmed.contains("inf") || trimmed.contains("nan"))
                        return 0.0f;
                    float db = 0.0f;
                    if (!parseFloatStrict(trimmed.replace("db", ""), db) || db <= -60.0f)
                        return 0.0f;
                    return std::clamp(std::pow(10.0f, db / 20.0f), 0.0f, 1.0f);
                }));
}

std::unique_ptr<juce::AudioParameterFloat> makeTimeParam(const char* id, const char* name,
                                                         float minSec, float maxSec, float defSec)
{
    // A zero lower bound has no valid logarithmic centre. Use the same gentle
    // explicit taper as the other synth glide controls instead of asking JUCE
    // to skew around zero.
    juce::NormalisableRange<float> range(minSec, maxSec, 0.0005f, minSec > 0.0f ? 1.0f : 0.4f);
    if (minSec > 0.0f)
        range.setSkewForCentre(std::sqrt(minSec * maxSec) * 1.4f);
    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name, range, defSec,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(
                [](float v, int)
                {
                    const int ms = juce::roundToInt(v * 1000.0f);
                    if (ms < 1000)
                        return juce::String(ms) + " ms";
                    return juce::String(v, 2) + " s";
                })
            .withValueFromStringFunction(
                [minSec, maxSec, defSec](const juce::String& text)
                {
                    auto lower = text.trim().toLowerCase();
                    bool isMs = false;
                    if (lower.endsWith("ms"))
                    {
                        isMs = true;
                        lower = lower.dropLastCharacters(2);
                    }
                    else if (lower.endsWith("s"))
                    {
                        lower = lower.dropLastCharacters(1);
                    }
                    float val = 0.0f;
                    if (!parseFloatStrict(lower, val))
                        return defSec;
                    if (isMs)
                        val *= 0.001f;
                    return std::clamp(val, minSec, maxSec);
                }));
}

std::unique_ptr<juce::AudioParameterFloat> makePwParam(const char* id, const char* name, float defVal)
{
    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name,
        juce::NormalisableRange<float>(0.05f, 0.95f, 0.005f), defVal,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(
                [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; })
            .withValueFromStringFunction(
                [defVal](const juce::String& text)
                {
                    float pct = 0.0f;
                    if (!parseFloatStrict(text.trim().replace("%", ""), pct))
                        return defVal;
                    return std::clamp(pct * 0.01f, 0.05f, 0.95f);
                }));
}

template <typename T>
T ditherOut(double x, uint32_t& seed) noexcept
{
    if (!prophet5::finiteValue(x))
        x = 0.0;
    x = std::clamp(x, -2.0, 2.0);
    if (x == 0.0 || std::abs(x) < std::numeric_limits<T>::min())
        return T{};

    const uint32_t random = prophet5::xorshift32(seed);
    const double dither = (static_cast<double>(random) / 4294967296.0 - 0.5)
                        * (sizeof(T) == 4 ? 1.1920928955078125e-7 : 2.220446049250313e-16);
    return static_cast<T>(std::clamp(x + dither, -2.0, 2.0));
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Prophet5State", createParameterLayout())
{
    using namespace prophet5::ParamIDs;

    raw.oscAFreqSemi   = apvts.getRawParameterValue(oscAFreqSemi);
    raw.oscASaw        = apvts.getRawParameterValue(oscASaw);
    raw.oscAPulse      = apvts.getRawParameterValue(oscAPulse);
    raw.oscAPW         = apvts.getRawParameterValue(oscAPW);
    raw.oscASync       = apvts.getRawParameterValue(oscASync);

    raw.oscBFreqSemi   = apvts.getRawParameterValue(oscBFreqSemi);
    raw.oscBFineCents  = apvts.getRawParameterValue(oscBFineCents);
    raw.oscBSaw        = apvts.getRawParameterValue(oscBSaw);
    raw.oscBTri        = apvts.getRawParameterValue(oscBTri);
    raw.oscBPulse      = apvts.getRawParameterValue(oscBPulse);
    raw.oscBPW         = apvts.getRawParameterValue(oscBPW);
    raw.oscBLoFreq     = apvts.getRawParameterValue(oscBLoFreq);
    raw.oscBKeyTrack   = apvts.getRawParameterValue(oscBKeyTrack);

    raw.mixOscA        = apvts.getRawParameterValue(mixOscA);
    raw.mixOscB        = apvts.getRawParameterValue(mixOscB);
    raw.mixNoise       = apvts.getRawParameterValue(mixNoise);
    raw.glide          = apvts.getRawParameterValue(glide);

    raw.polyFilEnv     = apvts.getRawParameterValue(polyFilEnv);
    raw.polyOscB       = apvts.getRawParameterValue(polyOscB);
    raw.polyDestFreqA  = apvts.getRawParameterValue(polyDestFreqA);
    raw.polyDestPWA    = apvts.getRawParameterValue(polyDestPWA);
    raw.polyDestFilter = apvts.getRawParameterValue(polyDestFilter);

    raw.lfoFreq        = apvts.getRawParameterValue(lfoFreq);
    raw.lfoWave        = apvts.getRawParameterValue(lfoWave);
    raw.lfoAmt         = apvts.getRawParameterValue(lfoAmt);
    raw.lfoDestFreqA   = apvts.getRawParameterValue(lfoDestFreqA);
    raw.lfoDestFreqB   = apvts.getRawParameterValue(lfoDestFreqB);
    raw.lfoDestPWA     = apvts.getRawParameterValue(lfoDestPWA);
    raw.lfoDestPWB     = apvts.getRawParameterValue(lfoDestPWB);
    raw.lfoDestFilter  = apvts.getRawParameterValue(lfoDestFilter);

    raw.cutoff         = apvts.getRawParameterValue(cutoff);
    raw.resonance      = apvts.getRawParameterValue(resonance);
    raw.filterEnvAmt   = apvts.getRawParameterValue(filterEnvAmt);
    raw.filterKeyTrack = apvts.getRawParameterValue(filterKeyTrack);
    raw.filAttack      = apvts.getRawParameterValue(filAttack);
    raw.filDecay       = apvts.getRawParameterValue(filDecay);
    raw.filSustain     = apvts.getRawParameterValue(filSustain);
    raw.filRelease     = apvts.getRawParameterValue(filRelease);

    raw.ampAttack      = apvts.getRawParameterValue(ampAttack);
    raw.ampDecay       = apvts.getRawParameterValue(ampDecay);
    raw.ampSustain     = apvts.getRawParameterValue(ampSustain);
    raw.ampRelease     = apvts.getRawParameterValue(ampRelease);
    raw.velocitySens   = apvts.getRawParameterValue(velocitySens);

    raw.unison         = apvts.getRawParameterValue(unison);
    raw.unisonDetune   = apvts.getRawParameterValue(unisonDetune);
    raw.vintageDrift   = apvts.getRawParameterValue(vintageDrift);
    raw.masterTune     = apvts.getRawParameterValue(masterTune);
    raw.masterVolume   = apvts.getRawParameterValue(masterVolume);
    lastParams         = readSynthParams();
}

PluginProcessor::~PluginProcessor() = default;

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    using namespace prophet5::ParamIDs;
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto polyModGroup = std::make_unique<juce::AudioProcessorParameterGroup>("polymod", "POLY-MOD", "|");
    polyModGroup->addChild(makePctParam(polyFilEnv, "Fil Env", 0.0f));
    polyModGroup->addChild(makePctParam(polyOscB, "Osc B", 0.0f));
    polyModGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(polyDestFreqA, 1), "Freq A", false));
    polyModGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(polyDestPWA, 1), "PW A", false));
    polyModGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(polyDestFilter, 1), "Filter", false));
    layout.add(std::move(polyModGroup));

    auto lfoGroup = std::make_unique<juce::AudioProcessorParameterGroup>("lfo", "LFO & WHEEL-MOD", "|");
    {
        juce::NormalisableRange<float> lfoRange(0.1f, 25.0f, 0.01f);
        lfoRange.setSkewForCentre(3.0f);
        lfoGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(lfoFreq, 1), "LFO Freq", lfoRange, 3.5f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return juce::String(v, 2) + " Hz"; })));
    }
    lfoGroup->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(lfoWave, 1), "LFO Wave", juce::StringArray { "Saw", "Tri", "Sq" }, 1));
    lfoGroup->addChild(makePctParam(lfoAmt, "Mod Amt", 0.0f));
    lfoGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(lfoDestFreqA, 1), "Freq A", false));
    lfoGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(lfoDestFreqB, 1), "Freq B", false));
    lfoGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(lfoDestPWA, 1), "PW A", false));
    lfoGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(lfoDestPWB, 1), "PW B", false));
    lfoGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(lfoDestFilter, 1), "Filter", false));
    layout.add(std::move(lfoGroup));

    auto oscAGroup = std::make_unique<juce::AudioProcessorParameterGroup>("osca", "OSCILLATOR A", "|");
    oscAGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(oscAFreqSemi, 1), "Freq A",
        juce::NormalisableRange<float>(-24.0f, 24.0f, 1.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int)
            {
                const int s = juce::roundToInt(v);
                return (s > 0 ? "+" : "") + juce::String(s) + " st";
            })));
    oscAGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscASaw, 1), "Saw A", true));
    oscAGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscAPulse, 1), "Pulse A", false));
    oscAGroup->addChild(makePwParam(oscAPW, "PW A", 0.50f));
    oscAGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscASync, 1), "Sync", false));
    layout.add(std::move(oscAGroup));

    auto oscBGroup = std::make_unique<juce::AudioProcessorParameterGroup>("oscb", "OSCILLATOR B", "|");
    oscBGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(oscBFreqSemi, 1), "Freq B",
        juce::NormalisableRange<float>(-24.0f, 24.0f, 1.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int)
            {
                const int s = juce::roundToInt(v);
                return (s > 0 ? "+" : "") + juce::String(s) + " st";
            })));
    oscBGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(oscBFineCents, 1), "Fine B",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 6.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int)
            {
                const int c = juce::roundToInt(v);
                return (c > 0 ? "+" : "") + juce::String(c) + " ct";
            })));
    oscBGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscBSaw, 1), "Saw B", true));
    oscBGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscBTri, 1), "Tri B", false));
    oscBGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscBPulse, 1), "Pulse B", false));
    oscBGroup->addChild(makePwParam(oscBPW, "PW B", 0.50f));
    oscBGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscBLoFreq, 1), "Lo-Freq", false));
    oscBGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(oscBKeyTrack, 1), "Keyboard", true));
    layout.add(std::move(oscBGroup));

    auto mixerGroup = std::make_unique<juce::AudioProcessorParameterGroup>("mixer", "MIXER", "|");
    mixerGroup->addChild(makePctParam(mixOscA, "Osc A", 0.78f));
    mixerGroup->addChild(makePctParam(mixOscB, "Osc B", 0.72f));
    mixerGroup->addChild(makePctParam(mixNoise, "Noise", 0.0f));
    mixerGroup->addChild(makeTimeParam(glide, "Glide", 0.0f, 2.0f, 0.0f));
    layout.add(std::move(mixerGroup));

    auto filterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("filter", "FILTER", "|");
    {
        juce::NormalisableRange<float> cutRange(20.0f, 18000.0f, 0.5f);
        cutRange.setSkewForCentre(1100.0f);
        filterGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(cutoff, 1), "Cutoff", cutRange, 2800.0f,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction(
                    [](float v, int)
                    {
                        if (v >= 1000.0f)
                            return juce::String(v * 0.001f, 2) + " kHz";
                        return juce::String(juce::roundToInt(v)) + " Hz";
                    })
                .withValueFromStringFunction(
                    [](const juce::String& text)
                    {
                        auto lower = text.trim().toLowerCase();
                        bool isKhz = false;
                        if (lower.endsWith("khz"))
                        {
                            isKhz = true;
                            lower = lower.dropLastCharacters(3);
                        }
                        else if (lower.endsWith("k"))
                        {
                            isKhz = true;
                            lower = lower.dropLastCharacters(1);
                        }
                        else if (lower.endsWith("hz"))
                        {
                            lower = lower.dropLastCharacters(2);
                        }
                        float hz = 0.0f;
                        if (!parseFloatStrict(lower, hz))
                            return 2800.0f;
                        if (isKhz)
                            hz *= 1000.0f;
                        return std::clamp(hz, 20.0f, 18000.0f);
                    })));
    }
    filterGroup->addChild(makePctParam(resonance, "Resonance", 0.18f));
    filterGroup->addChild(makeBipolarPctParam(filterEnvAmt, "Env Amt", 0.35f));
    filterGroup->addChild(makePctParam(filterKeyTrack, "Key Track", 0.50f));
    filterGroup->addChild(makeTimeParam(filAttack, "F Attack", 0.002f, 5.0f, 0.015f));
    filterGroup->addChild(makeTimeParam(filDecay, "F Decay", 0.005f, 8.0f, 0.45f));
    filterGroup->addChild(makePctParam(filSustain, "F Sustain", 0.35f));
    filterGroup->addChild(makeTimeParam(filRelease, "F Release", 0.005f, 8.0f, 0.35f));
    layout.add(std::move(filterGroup));

    auto ampGroup = std::make_unique<juce::AudioProcessorParameterGroup>("amp", "AMPLIFIER", "|");
    ampGroup->addChild(makeTimeParam(ampAttack, "A Attack", 0.002f, 5.0f, 0.008f));
    ampGroup->addChild(makeTimeParam(ampDecay, "A Decay", 0.005f, 8.0f, 0.35f));
    ampGroup->addChild(makePctParam(ampSustain, "A Sustain", 0.78f));
    ampGroup->addChild(makeTimeParam(ampRelease, "A Release", 0.005f, 8.0f, 0.32f));
    ampGroup->addChild(makePctParam(velocitySens, "Velocity", 0.35f));
    layout.add(std::move(ampGroup));

    auto masterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("master", "MASTER", "|");
    masterGroup->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID(unison, 1), "Unison", false));
    masterGroup->addChild(makePctParam(unisonDetune, "Spread", 0.22f));
    masterGroup->addChild(makePctParam(vintageDrift, "Vintage", 0.25f));
    masterGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(masterTune, 1), "Tune",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int)
            {
                const int c = juce::roundToInt(v);
                return (c > 0 ? "+" : "") + juce::String(c) + " ct";
            })));
    masterGroup->addChild(makeVolumeParam(masterVolume, "Volume", 0.75f));
    layout.add(std::move(masterGroup));

    return layout;
}

prophet5::SynthParams PluginProcessor::readSynthParams() const noexcept
{
    prophet5::SynthParams p;
    p.oscAFreqSemi    = raw.oscAFreqSemi->load(std::memory_order_relaxed);
    p.oscASaw         = raw.oscASaw->load(std::memory_order_relaxed) >= 0.5f;
    p.oscAPulse       = raw.oscAPulse->load(std::memory_order_relaxed) >= 0.5f;
    p.oscAPW          = raw.oscAPW->load(std::memory_order_relaxed);
    p.oscASync        = raw.oscASync->load(std::memory_order_relaxed) >= 0.5f;

    p.oscBFreqSemi    = raw.oscBFreqSemi->load(std::memory_order_relaxed);
    p.oscBFineCents   = raw.oscBFineCents->load(std::memory_order_relaxed);
    p.oscBSaw         = raw.oscBSaw->load(std::memory_order_relaxed) >= 0.5f;
    p.oscBTri         = raw.oscBTri->load(std::memory_order_relaxed) >= 0.5f;
    p.oscBPulse       = raw.oscBPulse->load(std::memory_order_relaxed) >= 0.5f;
    p.oscBPW          = raw.oscBPW->load(std::memory_order_relaxed);
    p.oscBLoFreq      = raw.oscBLoFreq->load(std::memory_order_relaxed) >= 0.5f;
    p.oscBKeyTrack    = raw.oscBKeyTrack->load(std::memory_order_relaxed) >= 0.5f;

    p.mixOscA         = raw.mixOscA->load(std::memory_order_relaxed);
    p.mixOscB         = raw.mixOscB->load(std::memory_order_relaxed);
    p.mixNoise        = raw.mixNoise->load(std::memory_order_relaxed);
    p.glideSec        = raw.glide->load(std::memory_order_relaxed);

    p.polyModFilEnv   = raw.polyFilEnv->load(std::memory_order_relaxed);
    p.polyModOscB     = raw.polyOscB->load(std::memory_order_relaxed);
    p.polyDestFreqA   = raw.polyDestFreqA->load(std::memory_order_relaxed) >= 0.5f;
    p.polyDestPWA     = raw.polyDestPWA->load(std::memory_order_relaxed) >= 0.5f;
    p.polyDestFilter  = raw.polyDestFilter->load(std::memory_order_relaxed) >= 0.5f;

    p.lfoFreqHz       = raw.lfoFreq->load(std::memory_order_relaxed);
    const float lfoWaveValue = raw.lfoWave->load(std::memory_order_relaxed);
    p.lfoWave         = prophet5::finiteValue(lfoWaveValue)
                            ? juce::jlimit(0, 2, juce::roundToInt(lfoWaveValue))
                            : 1;
    p.lfoAmount       = raw.lfoAmt->load(std::memory_order_relaxed);
    p.lfoDestFreqA    = raw.lfoDestFreqA->load(std::memory_order_relaxed) >= 0.5f;
    p.lfoDestFreqB    = raw.lfoDestFreqB->load(std::memory_order_relaxed) >= 0.5f;
    p.lfoDestPWA      = raw.lfoDestPWA->load(std::memory_order_relaxed) >= 0.5f;
    p.lfoDestPWB      = raw.lfoDestPWB->load(std::memory_order_relaxed) >= 0.5f;
    p.lfoDestFilter   = raw.lfoDestFilter->load(std::memory_order_relaxed) >= 0.5f;

    p.cutoffHz        = raw.cutoff->load(std::memory_order_relaxed);
    p.resonance       = raw.resonance->load(std::memory_order_relaxed);
    p.filterEnvAmt    = raw.filterEnvAmt->load(std::memory_order_relaxed);
    p.filterKeyTrack  = raw.filterKeyTrack->load(std::memory_order_relaxed);
    p.filAttack       = raw.filAttack->load(std::memory_order_relaxed);
    p.filDecay        = raw.filDecay->load(std::memory_order_relaxed);
    p.filSustain      = raw.filSustain->load(std::memory_order_relaxed);
    p.filRelease      = raw.filRelease->load(std::memory_order_relaxed);

    p.ampAttack       = raw.ampAttack->load(std::memory_order_relaxed);
    p.ampDecay        = raw.ampDecay->load(std::memory_order_relaxed);
    p.ampSustain      = raw.ampSustain->load(std::memory_order_relaxed);
    p.ampRelease      = raw.ampRelease->load(std::memory_order_relaxed);
    p.velocitySens    = raw.velocitySens->load(std::memory_order_relaxed);

    p.unison          = raw.unison->load(std::memory_order_relaxed) >= 0.5f;
    p.unisonDetune    = raw.unisonDetune->load(std::memory_order_relaxed);
    p.vintageDrift    = raw.vintageDrift->load(std::memory_order_relaxed);
    p.masterTuneCents = raw.masterTune->load(std::memory_order_relaxed);
    p.masterVolume    = raw.masterVolume->load(std::memory_order_relaxed);
    return p;
}

const std::array<PluginProcessor::FactoryPreset, 12>& PluginProcessor::getFactoryPresets()
{
    static const std::array<FactoryPreset, 12> kPresets {{
        { "Prophet Brass", prophet5::SynthParams {
            0.0f, true, false, 0.50f, false,
            0.0f, 8.0f, true, false, false, 0.50f, false, true,
            0.82f, 0.78f, 0.0f, 0.0f,
            0.0f, 0.0f, false, false, false,
            4.2f, 1, 0.08f, true, true, false, false, false,
            820.0f, 0.24f, 0.58f, 0.65f, 0.045f, 0.42f, 0.55f, 0.22f,
            0.025f, 0.30f, 0.85f, 0.22f, 0.45f,
            false, 0.24f, 0.28f, 0.0f, 0.78f
        }},
        { "Classic Sync Lead", prophet5::SynthParams {
            12.0f, true, true, 0.42f, true,
            0.0f, 0.0f, true, false, false, 0.50f, false, true,
            0.90f, 0.25f, 0.0f, 0.05f,
            0.62f, 0.0f, true, false, false,
            5.5f, 1, 0.06f, true, false, false, false, false,
            4800.0f, 0.22f, 0.32f, 0.80f, 0.008f, 0.55f, 0.38f, 0.28f,
            0.005f, 0.25f, 0.90f, 0.25f, 0.25f,
            true, 0.22f, 0.18f, 0.0f, 0.74f
        }},
        { "Warm Poly Strings", prophet5::SynthParams {
            0.0f, true, true, 0.55f, false,
            0.0f, 11.0f, true, false, true, 0.35f, false, true,
            0.72f, 0.72f, 0.04f, 0.0f,
            0.0f, 0.0f, false, false, false,
            3.2f, 1, 0.22f, false, false, true, true, false,
            1950.0f, 0.12f, 0.28f, 0.55f, 0.28f, 1.10f, 0.75f, 0.85f,
            0.32f, 0.75f, 0.85f, 0.92f, 0.30f,
            false, 0.48f, 0.32f, 0.0f, 0.76f
        }},
        { "Unison Funk Bass", prophet5::SynthParams {
            -12.0f, true, true, 0.30f, false,
            -12.0f, 7.0f, true, false, false, 0.50f, false, true,
            0.85f, 0.75f, 0.0f, 0.02f,
            0.0f, 0.0f, false, false, false,
            2.0f, 1, 0.0f, false, false, false, false, false,
            260.0f, 0.46f, 0.72f, 0.40f, 0.003f, 0.22f, 0.12f, 0.12f,
            0.002f, 0.25f, 0.45f, 0.10f, 0.40f,
            true, 0.20f, 0.20f, 0.0f, 0.78f
        }},
        { "Poly-Mod Bell", prophet5::SynthParams {
            0.0f, false, true, 0.50f, false,
            7.0f, 3.0f, false, true, false, 0.50f, false, true,
            0.85f, 0.35f, 0.0f, 0.0f,
            0.12f, 0.48f, true, false, true,
            2.4f, 1, 0.05f, false, false, true, false, false,
            3400.0f, 0.28f, 0.42f, 0.75f, 0.002f, 0.85f, 0.10f, 1.10f,
            0.002f, 1.20f, 0.15f, 1.35f, 0.55f,
            false, 0.30f, 0.20f, 0.0f, 0.74f
        }},
        { "80s Poly Keys", prophet5::SynthParams {
            0.0f, true, false, 0.50f, false,
            12.0f, -6.0f, false, false, true, 0.25f, false, true,
            0.76f, 0.64f, 0.0f, 0.0f,
            0.0f, 0.0f, false, false, false,
            1.8f, 1, 0.15f, false, false, false, true, false,
            1400.0f, 0.18f, 0.46f, 0.60f, 0.004f, 0.48f, 0.30f, 0.35f,
            0.004f, 0.55f, 0.58f, 0.42f, 0.50f,
            false, 0.35f, 0.25f, 0.0f, 0.76f
        }},
        { "Resonant Sweep Pad", prophet5::SynthParams {
            0.0f, true, true, 0.48f, false,
            -12.0f, 9.0f, true, false, false, 0.50f, false, true,
            0.72f, 0.78f, 0.06f, 0.0f,
            0.0f, 0.0f, false, false, false,
            0.35f, 1, 0.35f, false, false, true, false, true,
            680.0f, 0.64f, 0.52f, 0.50f, 0.85f, 2.20f, 0.45f, 1.40f,
            0.45f, 1.20f, 0.82f, 1.35f, 0.20f,
            false, 0.55f, 0.30f, 0.0f, 0.72f
        }},
        { "Analog Clav", prophet5::SynthParams {
            0.0f, false, true, 0.16f, false,
            12.0f, 4.0f, true, false, false, 0.50f, false, true,
            0.88f, 0.45f, 0.0f, 0.0f,
            0.22f, 0.0f, false, true, false,
            6.0f, 1, 0.0f, false, false, false, false, false,
            520.0f, 0.34f, 0.68f, 0.70f, 0.002f, 0.16f, 0.08f, 0.12f,
            0.002f, 0.22f, 0.12f, 0.10f, 0.65f,
            false, 0.12f, 0.18f, 0.0f, 0.80f
        }},
        { "Fifths Horizon", prophet5::SynthParams {
            0.0f, true, false, 0.50f, false,
            7.0f, 5.0f, true, false, true, 0.40f, false, true,
            0.78f, 0.68f, 0.0f, 0.0f,
            0.0f, 0.0f, false, false, false,
            0.85f, 1, 0.18f, false, false, false, true, true,
            1250.0f, 0.22f, 0.40f, 0.65f, 0.18f, 0.90f, 0.60f, 0.80f,
            0.09f, 0.60f, 0.80f, 0.85f, 0.30f,
            false, 0.42f, 0.26f, 0.0f, 0.74f
        }},
        { "Sci-Fi Cross-Mod", prophet5::SynthParams {
            5.0f, true, true, 0.50f, true,
            -17.0f, -15.0f, false, true, true, 0.30f, true, false,
            0.85f, 0.45f, 0.12f, 0.12f,
            0.45f, 0.65f, true, true, true,
            4.8f, 2, 0.28f, false, true, false, false, true,
            1800.0f, 0.72f, -0.45f, 0.50f, 0.06f, 0.85f, 0.40f, 0.65f,
            0.015f, 0.50f, 0.75f, 0.65f, 0.20f,
            false, 0.35f, 0.40f, 0.0f, 0.70f
        }},
        { "Velvet Flute", prophet5::SynthParams {
            0.0f, false, true, 0.50f, false,
            0.0f, 0.0f, false, true, false, 0.50f, false, true,
            0.35f, 0.85f, 0.14f, 0.04f,
            0.0f, 0.0f, false, false, false,
            5.4f, 1, 0.14f, true, true, false, false, false,
            1150.0f, 0.14f, 0.22f, 0.85f, 0.04f, 0.28f, 0.65f, 0.24f,
            0.055f, 0.25f, 0.88f, 0.28f, 0.40f,
            false, 0.15f, 0.22f, 0.0f, 0.78f
        }},
        { "Init Raw Saw", prophet5::SynthParams {
            0.0f, true, false, 0.50f, false,
            0.0f, 6.0f, true, false, false, 0.50f, false, true,
            0.78f, 0.72f, 0.0f, 0.0f,
            0.0f, 0.0f, false, false, false,
            3.5f, 1, 0.0f, false, false, false, false, false,
            2800.0f, 0.18f, 0.35f, 0.50f, 0.015f, 0.45f, 0.35f, 0.35f,
            0.008f, 0.35f, 0.78f, 0.32f, 0.35f,
            false, 0.22f, 0.25f, 0.0f, 0.75f
        }}
    }};
    return kPresets;
}

void PluginProcessor::applyParamsToAPVTS(const prophet5::SynthParams& p)
{
    using namespace prophet5::ParamIDs;
    auto setFloat = [this](const char* id, float val)
    {
        if (auto* param = apvts.getParameter(id))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(val));
            param->endChangeGesture();
        }
    };
    auto setBool = [this](const char* id, bool val)
    {
        if (auto* param = apvts.getParameter(id))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost(val ? 1.0f : 0.0f);
            param->endChangeGesture();
        }
    };

    setFloat(oscAFreqSemi, p.oscAFreqSemi);
    setBool(oscASaw, p.oscASaw);
    setBool(oscAPulse, p.oscAPulse);
    setFloat(oscAPW, p.oscAPW);
    setBool(oscASync, p.oscASync);

    setFloat(oscBFreqSemi, p.oscBFreqSemi);
    setFloat(oscBFineCents, p.oscBFineCents);
    setBool(oscBSaw, p.oscBSaw);
    setBool(oscBTri, p.oscBTri);
    setBool(oscBPulse, p.oscBPulse);
    setFloat(oscBPW, p.oscBPW);
    setBool(oscBLoFreq, p.oscBLoFreq);
    setBool(oscBKeyTrack, p.oscBKeyTrack);

    setFloat(mixOscA, p.mixOscA);
    setFloat(mixOscB, p.mixOscB);
    setFloat(mixNoise, p.mixNoise);
    setFloat(glide, p.glideSec);

    setFloat(polyFilEnv, p.polyModFilEnv);
    setFloat(polyOscB, p.polyModOscB);
    setBool(polyDestFreqA, p.polyDestFreqA);
    setBool(polyDestPWA, p.polyDestPWA);
    setBool(polyDestFilter, p.polyDestFilter);

    setFloat(lfoFreq, p.lfoFreqHz);
    setFloat(lfoWave, static_cast<float>(p.lfoWave));
    setFloat(lfoAmt, p.lfoAmount);
    setBool(lfoDestFreqA, p.lfoDestFreqA);
    setBool(lfoDestFreqB, p.lfoDestFreqB);
    setBool(lfoDestPWA, p.lfoDestPWA);
    setBool(lfoDestPWB, p.lfoDestPWB);
    setBool(lfoDestFilter, p.lfoDestFilter);

    setFloat(cutoff, p.cutoffHz);
    setFloat(resonance, p.resonance);
    setFloat(filterEnvAmt, p.filterEnvAmt);
    setFloat(filterKeyTrack, p.filterKeyTrack);
    setFloat(filAttack, p.filAttack);
    setFloat(filDecay, p.filDecay);
    setFloat(filSustain, p.filSustain);
    setFloat(filRelease, p.filRelease);

    setFloat(ampAttack, p.ampAttack);
    setFloat(ampDecay, p.ampDecay);
    setFloat(ampSustain, p.ampSustain);
    setFloat(ampRelease, p.ampRelease);
    setFloat(velocitySens, p.velocitySens);

    setBool(unison, p.unison);
    setFloat(unisonDetune, p.unisonDetune);
    setFloat(vintageDrift, p.vintageDrift);
    setFloat(masterTune, p.masterTuneCents);
    setFloat(masterVolume, p.masterVolume);
}

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }

bool PluginProcessor::acceptsMidi() const { return true; }

bool PluginProcessor::producesMidi() const { return false; }

bool PluginProcessor::isMidiEffect() const { return false; }

double PluginProcessor::getTailLengthSeconds() const
{
    const float rel = (raw.ampRelease != nullptr) ? raw.ampRelease->load(std::memory_order_relaxed) : 0.32f;
    const double safeRel = prophet5::sanitizeParam(rel, 0.005, 8.0, 0.32);
    // Worst-case vintageDrift scale (1.16) * ln(1e5) * 0.28 exponential decay to -100 dB
    return std::clamp(safeRel * 1.16 * 3.23, 0.1, 30.0);
}

int PluginProcessor::getNumPrograms()
{
    return 1;
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram(int index)
{
    // Host program changes are intentionally a single Default program. The
    // custom factory bank is exposed separately to the editor below.
    juce::ignoreUnused(index);
}

const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

int PluginProcessor::getFactoryPresetCount() const noexcept
{
    return static_cast<int>(getFactoryPresets().size());
}

int PluginProcessor::getFactoryPresetIndex() const noexcept
{
    return currentProgramIndex.load(std::memory_order_relaxed);
}

void PluginProcessor::setFactoryPreset(int index)
{
    const auto& presets = getFactoryPresets();
    if (index < 0 || index >= static_cast<int>(presets.size()))
        return;
    currentProgramIndex.store(index, std::memory_order_relaxed);
    presetEpoch.fetch_add(1u, std::memory_order_acq_rel);
    applyParamsToAPVTS(presets[static_cast<size_t>(index)].params);
    presetEpoch.fetch_add(1u, std::memory_order_release);
}

const juce::String PluginProcessor::getFactoryPresetName(int index) const
{
    const auto& presets = getFactoryPresets();
    if (index >= 0 && index < static_cast<int>(presets.size()))
        return presets[static_cast<size_t>(index)].name;
    return "Default";
}

void PluginProcessor::pushUiNote(int midiNote, bool isNoteOn, float velocity) noexcept
{
    if (midiNote < 0 || midiNote > 127)
        return;
    const auto scope = uiNoteFifo.write(1);
    if (scope.blockSize1 > 0)
    {
        auto& ev = uiNoteRing[static_cast<size_t>(scope.startIndex1)];
        ev.note = static_cast<uint8_t>(midiNote);
        ev.velocity = static_cast<uint8_t>(juce::jlimit(0, 127, juce::roundToInt(velocity * 127.0f)));
        ev.isNoteOn = isNoteOn ? 1u : 0u;
    }
}

void PluginProcessor::setHostNoteBit(int midiNote, bool down) noexcept
{
    if (midiNote < 0 || midiNote > 127)
        return;
    if (midiNote < 64)
    {
        const uint64_t bit = uint64_t { 1 } << static_cast<unsigned>(midiNote);
        if (down)
            activeNoteMaskLo.fetch_or(bit, std::memory_order_relaxed);
        else
            activeNoteMaskLo.fetch_and(~bit, std::memory_order_relaxed);
    }
    else
    {
        const uint64_t bit = uint64_t { 1 } << static_cast<unsigned>(midiNote - 64);
        if (down)
            activeNoteMaskHi.fetch_or(bit, std::memory_order_relaxed);
        else
            activeNoteMaskHi.fetch_and(~bit, std::memory_order_relaxed);
    }
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    engine.prepare(sampleRate);
    activeNoteMaskLo.store(0u, std::memory_order_relaxed);
    activeNoteMaskHi.store(0u, std::memory_order_relaxed);
    fpdL = 0x783AD71Bu;
    fpdR = 0xB67026D3u;
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    engine.reset();
    activeNoteMaskLo.store(0u, std::memory_order_relaxed);
    activeNoteMaskHi.store(0u, std::memory_order_relaxed);
    fpdL = 0x783AD71Bu;
    fpdR = 0xB67026D3u;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;

    const auto mainOut = layouts.getMainOutputChannelSet();
    return mainOut == juce::AudioChannelSet::mono()
        || mainOut == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processBlockInternal(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    processBlockInternal(buffer, midiMessages);
}

template <typename SampleType>
void PluginProcessor::processBlockInternal(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const auto* outBus = getBus(false, 0);
    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    // This is an instrument, so its input bus is intentionally disabled. Only
    // the output bus controls whether the host buffer may be rendered.
    if (outBus == nullptr || !outBus->isEnabled() || numSamples <= 0 || numChannels <= 0)
    {
        buffer.clear();
        midiMessages.clear();
        return;
    }

    for (int ch = 0; ch < numChannels; ++ch)
        buffer.clear(ch, 0, numSamples);

    const uint32_t epochBefore = presetEpoch.load(std::memory_order_acquire);
    if ((epochBefore & 1u) == 0u)
    {
        const prophet5::SynthParams candidate = readSynthParams();
        std::atomic_thread_fence(std::memory_order_acquire);
        if (presetEpoch.load(std::memory_order_relaxed) == epochBefore)
            lastParams = candidate;
    }
    const prophet5::SynthParams params = lastParams;

    // Lock-free drain of UI MiniKeyboard note events (no CriticalSection or allocations).
    {
        const int ready = uiNoteFifo.getNumReady();
        if (ready > 0)
        {
            const auto scope = uiNoteFifo.read(ready);
            auto dispatch = [this, &params](const UiNoteEvent& ev) noexcept
            {
                if (ev.isNoteOn && ev.velocity > 0)
                    engine.handleNoteOn(ev.note, static_cast<float>(ev.velocity) / 127.0f, params);
                else
                    engine.handleNoteOff(ev.note, params);
            };
            for (int i = 0; i < scope.blockSize1; ++i)
                dispatch(uiNoteRing[static_cast<size_t>(scope.startIndex1 + i)]);
            for (int i = 0; i < scope.blockSize2; ++i)
                dispatch(uiNoteRing[static_cast<size_t>(scope.startIndex2 + i)]);
        }
    }

    auto* outL = buffer.getWritePointer(0);
    auto* outR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

    int samplePos = 0;
    for (const auto metadata : midiMessages)
    {
        const int eventSample = juce::jlimit(0, numSamples, metadata.samplePosition);
        while (samplePos < eventSample)
        {
            double sL = 0.0;
            double sR = 0.0;
            engine.processSample(params, sL, sR);
            if (outR != nullptr)
            {
                outL[samplePos] = ditherOut<SampleType>(sL, fpdL);
                outR[samplePos] = ditherOut<SampleType>(sR, fpdR);
            }
            else
            {
                outL[samplePos] = ditherOut<SampleType>(0.5 * (sL + sR), fpdL);
            }
            ++samplePos;
        }

        const auto msg = metadata.getMessage();
        if (msg.isNoteOn(false))
        {
            const int note = msg.getNoteNumber();
            const float vel = msg.getFloatVelocity();
            engine.handleNoteOn(note, vel, params);
            setHostNoteBit(note, vel > 0.0f);
        }
        else if (msg.isNoteOff(true))
        {
            const int note = msg.getNoteNumber();
            engine.handleNoteOff(note, params);
            setHostNoteBit(note, false);
        }
        else if (msg.isAllNotesOff())
        {
            engine.allNotesOff();
            activeNoteMaskLo.store(0u, std::memory_order_relaxed);
            activeNoteMaskHi.store(0u, std::memory_order_relaxed);
        }
        else if (msg.isAllSoundOff())
        {
            engine.allSoundOff();
            activeNoteMaskLo.store(0u, std::memory_order_relaxed);
            activeNoteMaskHi.store(0u, std::memory_order_relaxed);
        }
        else if (msg.isPitchWheel())
            engine.handlePitchBend(msg.getPitchWheelValue());
        else if (msg.isController())
        {
            const int cc = msg.getControllerNumber();
            if (cc == 1)
                engine.handleModWheel(msg.getControllerValue());
            else if (cc == 64)
                engine.handleSustainPedal(msg.getControllerValue() >= 64);
        }
    }

    while (samplePos < numSamples)
    {
        double sL = 0.0;
        double sR = 0.0;
        engine.processSample(params, sL, sR);
        if (outR != nullptr)
        {
            outL[samplePos] = ditherOut<SampleType>(sL, fpdL);
            outR[samplePos] = ditherOut<SampleType>(sR, fpdR);
        }
        else
        {
            outL[samplePos] = ditherOut<SampleType>(0.5 * (sL + sR), fpdL);
        }
        ++samplePos;
    }

    engine.publishTelemetry();

    // This is an instrument, not a MIDI effect: consume the host's input events
    // after rendering so a reused buffer cannot retrigger notes next block.
    midiMessages.clear();
}

bool PluginProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Prophet5Editor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty("currentProgram", currentProgramIndex.load(std::memory_order_relaxed), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
    {
        auto tree = juce::ValueTree::fromXml(*xmlState);
        if (tree.hasProperty("currentProgram"))
            currentProgramIndex.store(
                juce::jlimit(0, getFactoryPresetCount() - 1, static_cast<int>(tree.getProperty("currentProgram"))),
                std::memory_order_relaxed);
        presetEpoch.fetch_add(1u, std::memory_order_acq_rel);
        apvts.replaceState(tree);
        presetEpoch.fetch_add(1u, std::memory_order_release);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
