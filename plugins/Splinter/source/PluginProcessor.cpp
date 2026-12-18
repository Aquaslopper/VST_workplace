#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>

namespace
{
// Release builds run with /fp:fast, so std::isnan/isinf are not trustworthy.
bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

uint32_t xorshift32(uint32_t& state) noexcept
{
    if (state == 0u) state = 0x9e3779b9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// Smooth algebraic saturator: unity at the origin, bounded to (-1, 1).
double saturate(double x) noexcept
{
    return x / std::sqrt(1.0 + x * x);
}

// Final per-sample output guard: kill non-finite values, dither away denormals
// with the Airwindows-style xorshift state, then hard-clamp to +6 dBFS.
template <typename T>
T sanitizeOut(double x, uint32_t& seed) noexcept
{
    if (!finiteValue(x)) x = 0.0;
    int exp = 0;
    std::frexp(x, &exp);
    const double noise = (static_cast<double>(xorshift32(seed)) - 2147483648.0)
                       * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    x += std::ldexp(noise, exp + 62);
    return static_cast<T>(juce::jlimit(-2.0, 2.0, x));
}

int floorMod(int value, int modulus) noexcept
{
    const int r = value % modulus;
    return r < 0 ? r + modulus : r;
}

// State sanitization for the audio thread: /fp:fast makes std::isnan/isinf
// unreliable, so use a bitwise finite check plus a magnitude clamp. Anything
// that escapes the sane range is dropped to zero instead of poisoning the
// echo line, the grain history or the loop filter.
double sanitizeState(double x) noexcept
{
    if (!finiteValue(x) || x > 100.0 || x < -100.0)
        return 0.0;
    return x;
}
} // namespace

struct PluginProcessor::Engine
{
    // Echo line. The read head is a fractional delay so knob moves glide.
    std::vector<double> delayL, delayR;
    int delayCapacity = 0;
    int writeIndex = 0;

    // Granular history: the shatter reads grains out of this rolling window.
    std::vector<double> histL, histR;
    int histSize = 0;
    int histWrite = 0;
    int grainInt = 1;
    int readIndex = 0;
    int readBase = 0;
    double grainSmooth = 0.0;
    uint32_t rngState = 0x9e3779b9u;

    // Per-grain stereo orbit.
    double angle = 0.0, cosAngle = 1.0, sinAngle = 0.0, orbitStep = 0.0;

    // Smoothed parameters (actual units: ms / % / Hz).
    double timeSmooth = 0.0, feedbackSmooth = 0.0, scatterSmooth = 0.0;
    double orbitSmooth = 0.0, toneSmooth = 0.0, mixSmooth = 0.0;

    // Loop filter (one-pole low pass in the feedback path).
    double lpL = 0.0, lpR = 0.0, lpCoeff = 0.0;

    double smoothCoeff = 0.0, delayCoeff = 0.0;
    double inputGain = 1.0;
    int maxGrainSamples = 1;
    uint32_t fpdL = 1u, fpdR = 2u;
};

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                     .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto group = std::make_unique<Group>("delay", "Delay", "|");
    auto add = [&](Param index, const char* id, const char* name, float lo, float hi, float initial,
                   float skew, const std::function<juce::String(float, int)>& text)
    {
        auto attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(text);
        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(lo, hi, 0.0f, skew), initial, attrs);
        params[index] = p.get();
        group->addChild(std::move(p));
    };
    auto toggle = [&](Param index, const char* id, const char* name, bool initial)
    {
        auto attrs = juce::AudioParameterBoolAttributes().withStringFromValueFunction(
            [](bool on, int) { return juce::String(on ? "ON" : "OFF"); });
        auto p = std::make_unique<juce::AudioParameterBool>(juce::ParameterID(id, 1), name, initial, attrs);
        params[index] = p.get();
        group->addChild(std::move(p));
    };

    auto pct = [](float value, int) { return juce::String(value, 0) + " %"; };
    auto ms = [](float value, int)
    {
        return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " s"
                                : juce::String(value, 0) + " ms";
    };
    auto hz = [](float value, int)
    {
        return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " kHz"
                                : juce::String(value, 0) + " Hz";
    };

    add(time, "time", "Time", 50.0f, 2000.0f, 250.0f, 0.35f, ms);
    add(feedback, "feedback", "Feedback", 0.0f, 95.0f, 35.0f, 1.0f, pct);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("shatter", "Shatter", "|");
    add(grain, "grain", "Grain", 10.0f, 150.0f, 50.0f, 0.4f, ms);
    add(scatter, "scatter", "Scatter", 0.0f, 100.0f, 45.0f, 1.0f, pct);
    add(orbit, "orbit", "Orbit", 0.0f, 100.0f, 35.0f, 1.0f, pct);
    add(tone, "tone", "Tone", 300.0f, 12000.0f, 8000.0f, 0.4f, hz);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("master", "Master", "|");
    add(mix, "mix", "Mix", 0.0f, 100.0f, 40.0f, 1.0f, pct);
    toggle(freeze, "freeze", "Freeze", false);
    addParameterGroup(std::move(group));
}

PluginProcessor::~PluginProcessor() = default;

PluginProcessor::Values PluginProcessor::settings() const noexcept
{
    Values v {};
    for (int i = 0; i < count; ++i)
    {
        if (i == freeze)
            v[i] = static_cast<const juce::AudioParameterBool*>(params[i])->get() ? 1.0f : 0.0f;
        else
            v[i] = static_cast<const juce::AudioParameterFloat*>(params[i])->get();
    }
    return v;
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const double sr = (sampleRate > 0.0 && finiteValue(sampleRate)) ? sampleRate : 44100.0;
    engine = std::make_unique<Engine>();
    auto& e = *engine;

    e.delayCapacity = juce::roundToInt(std::ceil(3.0 * sr)) + 2;
    e.delayL.assign(e.delayCapacity, 0.0);
    e.delayR.assign(e.delayCapacity, 0.0);

    const double maxGrainSeconds = 0.15;              // Grain tops out at 150 ms
    e.maxGrainSamples = juce::roundToInt(std::ceil(maxGrainSeconds * sr));
    // The shatter can reach back over one grain plus a four-grain scatter window.
    e.histSize = juce::roundToInt(std::ceil(maxGrainSeconds * 5.0 * sr)) + 2;
    e.histL.assign(e.histSize, 0.0);
    e.histR.assign(e.histSize, 0.0);

    e.smoothCoeff = 1.0 - std::exp(-1.0 / (0.004 * sr));
    e.delayCoeff = 1.0 - std::exp(-1.0 / (0.020 * sr));

    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    if (!engine) return;
    auto& e = *engine;

    std::fill(e.delayL.begin(), e.delayL.end(), 0.0);
    std::fill(e.delayR.begin(), e.delayR.end(), 0.0);
    std::fill(e.histL.begin(), e.histL.end(), 0.0);
    std::fill(e.histR.begin(), e.histR.end(), 0.0);

    const Values v = settings();
    e.timeSmooth = v[time];
    e.feedbackSmooth = v[feedback] * 0.01f;
    e.grainSmooth = v[grain];
    e.scatterSmooth = v[scatter] * 0.01f;
    e.orbitSmooth = v[orbit] * 0.01f;
    e.toneSmooth = v[tone];
    e.mixSmooth = v[mix] * 0.01f;

    e.writeIndex = 0;
    e.histWrite = 0;
    e.grainInt = 1;
    e.readIndex = 0;
    e.readBase = 0;
    e.rngState = 0x9e3779b9u;
    e.angle = 0.0;
    e.cosAngle = 1.0;
    e.sinAngle = 0.0;
    e.orbitStep = 0.0;
    e.lpL = e.lpR = 0.0;
    e.lpCoeff = 0.0;
    e.inputGain = 1.0;
    e.fpdL = 1u;
    e.fpdR = 2u;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto main = layouts.getMainOutputChannelSet();
    if (layouts.getMainInputChannelSet() != main) return false;
    return main == juce::AudioChannelSet::mono() || main == juce::AudioChannelSet::stereo();
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio)
{
    juce::ScopedNoDenormals noDenormals;
    auto& e = *engine;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = audio.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        audio.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(audio, false, 0);
    auto mainInput = getBusBuffer(audio, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0) return;

    const double sr = getSampleRate() > 0.0 && finiteValue(getSampleRate()) ? getSampleRate() : 44100.0;
    const Values v = settings();

    const double timeTarget = v[time];
    const double feedbackTarget = v[feedback] * 0.01f;
    const double grainTarget = v[grain];
    const double scatterTarget = v[scatter] * 0.01f;
    const double orbitTarget = v[orbit] * 0.01f;
    const double toneTarget = v[tone];
    const double mixTarget = v[mix] * 0.01f;
    const bool frozen = v[freeze] >= 0.5f;

    e.inputGain = frozen ? 0.0 : 1.0;
    e.orbitStep = e.orbitSmooth * 0.6;
    e.lpCoeff = 1.0 - std::exp(-juce::MathConstants<double>::twoPi * e.toneSmooth / sr);

    const auto* inL = mainInput.getReadPointer(0);
    const auto* inR = numChannels > 1 ? mainInput.getReadPointer(1) : inL;
    auto* outL = mainOutput.getWritePointer(0);
    auto* outR = numChannels > 1 ? mainOutput.getWritePointer(1) : nullptr;

    for (int s = 0; s < numSamples; ++s)
    {
        e.timeSmooth += (timeTarget - e.timeSmooth) * e.delayCoeff;
        e.feedbackSmooth += (feedbackTarget - e.feedbackSmooth) * e.smoothCoeff;
        e.grainSmooth += (grainTarget - e.grainSmooth) * e.smoothCoeff;
        e.scatterSmooth += (scatterTarget - e.scatterSmooth) * e.smoothCoeff;
        e.orbitSmooth += (orbitTarget - e.orbitSmooth) * e.smoothCoeff;
        e.toneSmooth += (toneTarget - e.toneSmooth) * e.smoothCoeff;
        e.mixSmooth += (mixTarget - e.mixSmooth) * e.smoothCoeff;

        const double grainSamples = juce::jlimit(1.0, static_cast<double>(e.maxGrainSamples),
                                                 e.grainSmooth * 0.001 * sr);
        e.grainInt = juce::jmax(1, juce::roundToInt(grainSamples));

        // The shatter always lags by at least one grain, so pull that back out
        // of the echo time to keep the first repeat where the knob says it is.
        const double echoSamples = juce::jlimit(0.0, static_cast<double>(e.delayCapacity - 2),
                                                e.timeSmooth * 0.001 * sr - grainSamples);
        const double readPos = static_cast<double>(e.writeIndex) - echoSamples;
        const int tap0 = floorMod(static_cast<int>(std::floor(readPos)), e.delayCapacity);
        const int tap1 = floorMod(tap0 + 1, e.delayCapacity);
        const double frac = readPos - std::floor(readPos);
        const double tapL = sanitizeState(e.delayL[tap0] + (e.delayL[tap1] - e.delayL[tap0]) * frac);
        const double tapR = numChannels > 1
            ? sanitizeState(e.delayR[tap0] + (e.delayR[tap1] - e.delayR[tap0]) * frac) : tapL;

        e.histL[e.histWrite] = tapL;
        e.histR[e.histWrite] = tapR;

        if (e.readIndex == 0)
        {
            e.rngState = xorshift32(e.rngState);
            const int maxOffset = juce::roundToInt(e.scatterSmooth * grainSamples * 4.0);
            const int offset = maxOffset > 0
                ? static_cast<int>((e.rngState >> 8) % static_cast<uint32_t>(maxOffset + 1)) : 0;
            e.readBase = e.histWrite - e.grainInt - offset;
            e.angle += e.orbitStep;
            if (e.angle > juce::MathConstants<double>::twoPi)
                e.angle -= juce::MathConstants<double>::twoPi;
            e.cosAngle = std::cos(e.angle);
            e.sinAngle = std::sin(e.angle);
        }

        const int hp = floorMod(e.readBase + e.readIndex, e.histSize);
        const double hl = e.histL[hp];
        const double hr = e.histR[hp];
        const double hann = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi
                                                  * static_cast<double>(e.readIndex) / grainSamples);
        const double window = 1.0 + (hann - 1.0) * e.scatterSmooth;
        const double shatterL = sanitizeState((hl * e.cosAngle - hr * e.sinAngle) * window);
        const double shatterR = sanitizeState((hl * e.sinAngle + hr * e.cosAngle) * window);

        if (++e.readIndex >= e.grainInt)
            e.readIndex = 0;

        // Scatter-scaled lifeline: a little of the clean tap is always mixed
        // into the wet path and the loop, so a transient the grain reader
        // skips over can never vanish completely.
        const double lifeLine = 0.2 * e.scatterSmooth;
        const double wetL = shatterL * (1.0 - lifeLine) + tapL * lifeLine;
        const double wetR = shatterR * (1.0 - lifeLine) + tapR * lifeLine;

        // Feedback loop: low pass -> soft saturator -> back into the echo line.
        e.lpL = sanitizeState(e.lpL + e.lpCoeff * (wetL - e.lpL));
        e.lpR = sanitizeState(e.lpR + e.lpCoeff * (wetR - e.lpR));
        const double feedbackGain = frozen ? 0.995 : e.feedbackSmooth;
        const double fbL = sanitizeState(saturate(e.lpL) * feedbackGain);
        const double fbR = sanitizeState(saturate(e.lpR) * feedbackGain);

        const double dryL = sanitizeState(static_cast<double>(inL[s]));
        const double dryR = sanitizeState(static_cast<double>(inR[s]));
        e.delayL[e.writeIndex] = sanitizeState(dryL * e.inputGain + fbL);
        e.delayR[e.writeIndex] = sanitizeState(dryR * e.inputGain + fbR);

        const double wetGain = e.mixSmooth;
        const double dryGain = 1.0 - wetGain;
        outL[s] = sanitizeOut<T>(dryL * dryGain + wetL * wetGain, e.fpdL);
        if (outR != nullptr)
            outR[s] = sanitizeOut<T>(dryR * dryGain + wetR * wetGain, e.fpdR);

        if (++e.writeIndex >= e.delayCapacity)
            e.writeIndex = 0;
        if (++e.histWrite >= e.histSize)
            e.histWrite = 0;
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) { render(audio); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& audio, juce::MidiBuffer&) { render(audio); }

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    auto xml = std::make_unique<juce::XmlElement>("splinter");
    for (auto* p : params)
        xml->setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(*xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int bytes)
{
    const auto xml = getXmlFromBinary(data, bytes);
    if (!xml || !xml->hasTagName("splinter")) return;
    for (auto* p : params)
    {
        if (!xml->hasAttribute(p->paramID)) continue;
        const double value = xml->getDoubleAttribute(p->paramID);
        if (finiteValue(value))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
