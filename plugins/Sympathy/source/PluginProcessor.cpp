// SYMPATHY: sympathetic resonator bank.
//
// Four feedback delay lines ("strings") are tuned to a root note and a chord
// shape. Each string is:
//   delay line -> TPT one-pole damping lowpass -> DC blocker
//              -> static soft clip on (signal * loop gain) -> back into the line
// The input excites all strings; they ring at the chosen pitches.
//
// Safety: the loop gain is capped below 1 (max 0.96), the feedback product
// goes through a static soft clip with a 0.5 ceiling, every filter/DC state is
// clamped to +-2, the ring buffer is clamped on write, and the final output is
// clamped to [-2, 2] with NaN/Inf replaced by silence.
#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <cmath>
#include <functional>
#include <memory>

namespace
{
constexpr double kStateCeiling = 2.0;
constexpr double kFeedbackCeiling = 0.5;
constexpr double kDcCornerHz = 15.0;        // in-loop DC blocker corner (DSP_RULES: 10-20 Hz)
constexpr double kMaxRatio = 0.45;           // delay never above Nyquist-ish
constexpr double kMinDelay = 2.0;            // linear interpolation needs >= 2 samples
constexpr double kMinFreq = 20.0;

// Chord shapes: frequency ratios of the four strings.
constexpr double kChords[5][4] = {
    { 1.0, 2.0, 3.0, 4.0 },                 // Octaves
    { 1.0, 1.5, 2.0, 3.0 },                 // Fifth
    { 1.0, 1.25, 1.5, 2.0 },                // Major
    { 1.0, 1.2, 1.5, 2.0 },                 // Minor
    { 1.0, 4.0 / 3.0, 16.0 / 9.0, 64.0 / 27.0 } // Quartal
};

// Micro-detune per string in cents (multiplied by Spread).
constexpr double kDetuneCents[4] = { -25.0, 25.0, -12.5, 12.5 };

inline double finiteOr(double x, double fallback) noexcept
{
    return std::isfinite(x) ? x : fallback;
}

inline double clampState(double x) noexcept
{
    return x > kStateCeiling ? kStateCeiling : (x < -kStateCeiling ? -kStateCeiling : x);
}

// Static soft clip: linear near zero, saturates at +-kFeedbackCeiling.
inline double feedbackClip(double x) noexcept
{
    return kFeedbackCeiling * std::tanh(2.0 * x);
}

juce::String pctString(float v) { return juce::String(v * 100.0f, 0) + " %"; }
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto addFloat = [this](Group& group, juce::AudioParameterFloat*& slot, const char* id, const char* name,
                           juce::NormalisableRange<float> range, float initial,
                           std::function<juce::String(float)> toText)
    {
        auto attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [toText](float v, int) { return toText(v); });
        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name, range, initial, attrs);
        slot = p.get();
        params.push_back(p.get());
        group.addChild(std::move(p));
    };

    auto group = std::make_unique<Group>("tuning", "Tuning", "|");
    addFloat(*group, rootP, "root", "Root", { 0.0f, 1.0f, 0.0f }, 0.5f,
             [](float v) { return juce::String(40.0 * std::pow(22.0, (double) v), 1) + " Hz"; });
    {
        auto p = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("chord", 1), "Chord",
            juce::StringArray { "Octaves", "Fifth", "Major", "Minor", "Quartal" }, 2);
        chordP = p.get();
        params.push_back(p.get());
        group->addChild(std::move(p));
    }
    addFloat(*group, spreadP, "spread", "Spread", { 0.0f, 1.0f, 0.0f }, 0.2f, pctString);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("resonance", "Resonance", "|");
    addFloat(*group, decayP, "decay", "Decay", { 0.0f, 1.0f, 0.0f }, 0.6f, pctString);
    addFloat(*group, dampP, "damp", "Damping", { 0.0f, 1.0f, 0.0f }, 0.7f,
             [](float v) { return juce::String(600.0 * std::pow(30.0, (double) v), 0) + " Hz"; });
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("master", "Master", "|");
    addFloat(*group, driveP, "drive", "Drive", { -24.0f, 12.0f, 0.1f }, 0.0f,
             [](float v) { return juce::String(v, 1) + " dB"; });
    addFloat(*group, mixP, "mix", "Mix", { 0.0f, 100.0f, 0.1f }, 60.0f,
             [](float v) { return juce::String(v, 0) + " %"; });
    addFloat(*group, outputP, "output", "Output", { -24.0f, 6.0f, 0.1f }, 0.0f,
             [](float v) { return juce::String(v, 1) + " dB"; });
    addParameterGroup(std::move(group));
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
    return false;
}

bool PluginProcessor::producesMidi() const
{
    return false;
}

bool PluginProcessor::isMidiEffect() const
{
    return false;
}

double PluginProcessor::getTailLengthSeconds() const
{
    return 0.0;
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

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sr = (std::isfinite(sampleRate) && sampleRate > 1000.0) ? sampleRate : 44100.0;
    for (auto& ch : channels)
        for (auto& v : ch.voices)
        {
            v.ring.assign(ringSize, 0.0);
            v.write = 0;
            v.lpState = 0.0;
            v.dcX = v.dcY = 0.0;
            v.delaySmooth = 2.0;
        }
    snapped = false;
}

void PluginProcessor::releaseResources()
{
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    const int numCh = juce::jmin(getTotalNumInputChannels(), getTotalNumOutputChannels(), 2, buffer.getNumChannels());

    for (int c = numCh; c < getTotalNumOutputChannels(); ++c)
        buffer.clear(c, 0, numSamples);

    if (numCh <= 0 || numSamples <= 0 || !(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;
    if (channels[0].voices[0].ring.size() != (size_t) ringSize)   // not prepared yet
    {
        buffer.clear();
        return;
    }

    // ---- Block snapshot of parameters (natural units) ----
    const double rootHz   = 40.0 * std::pow(22.0, (double) rootP->get());
    const double decayG   = 0.5 + 0.46 * (double) decayP->get();     // loop gain 0.5 .. 0.96
    const double dampHz   = juce::jlimit(200.0, 0.45 * sr, 600.0 * std::pow(30.0, (double) dampP->get()));
    const double dampG    = std::tan(juce::MathConstants<double>::pi * dampHz / sr);
    const double spread   = (double) spreadP->get();
    const int chordIdx    = juce::jlimit(0, numChords - 1, chordP->getIndex());
    const double inTarget = juce::Decibels::decibelsToGain((double) driveP->get());
    const double mixTarget = juce::jlimit(0.0, 1.0, (double) mixP->get() * 0.01);
    const double outTarget = juce::Decibels::decibelsToGain((double) outputP->get());

    // Per-string target delay lengths for each channel (stereo width: R is
    // slightly sharp, so the two channels beat against each other).
    std::array<std::array<double, numVoices>, 2> targetDelay {};
    for (int c = 0; c < 2; ++c)
        for (int v = 0; v < numVoices; ++v)
        {
            const double cents = kDetuneCents[v] * spread + (c == 1 ? 4.0 * spread : 0.0);
            double f = rootHz * kChords[chordIdx][v] * std::pow(2.0, cents / 1200.0);
            f = juce::jlimit(kMinFreq, kMaxRatio * sr, f);
            targetDelay[(size_t) c][(size_t) v] = juce::jlimit(kMinDelay, (double) (ringSize - 64), sr / f);
        }

    if (!snapped)
    {
        mixSmooth = mixTarget;
        outSmooth = outTarget;
        inSmooth = inTarget;
        for (int c = 0; c < 2; ++c)
            for (int v = 0; v < numVoices; ++v)
                channels[(size_t) c].voices[(size_t) v].delaySmooth = targetDelay[(size_t) c][(size_t) v];
        snapped = true;
    }

    // One-pole smoothing coefficients (~5 ms gains, ~20 ms pitch glide).
    const double dcR = std::exp(-2.0 * juce::MathConstants<double>::pi * kDcCornerHz / sr);
    const double gainCoeff  = 1.0 - std::exp(-1.0 / (0.005 * sr));
    const double pitchCoeff = 1.0 - std::exp(-1.0 / (0.020 * sr));

    for (int i = 0; i < numSamples; ++i)
    {
        mixSmooth += (mixTarget - mixSmooth) * gainCoeff;
        outSmooth += (outTarget - outSmooth) * gainCoeff;
        inSmooth  += (inTarget - inSmooth) * gainCoeff;
        const double mix = mixSmooth;
        const double outG = outSmooth;
        const double inG = inSmooth;

        for (int c = 0; c < numCh; ++c)
        {
            auto& channel = channels[(size_t) c];
            const double dry = finiteOr((double) buffer.getSample(c, i), 0.0);
            const double excitation = 0.5 * inG * dry;
            double wetSum = 0.0;

            for (int v = 0; v < numVoices; ++v)
            {
                auto& V = channel.voices[(size_t) v];
                V.delaySmooth += (targetDelay[(size_t) c][(size_t) v] - V.delaySmooth) * pitchCoeff;

                // Fractional read, linear interpolation (delay >= 2 samples).
                double rp = (double) V.write - V.delaySmooth;
                if (rp < 0.0) rp += (double) ringSize;
                const int i0 = (int) rp;
                const double frac = rp - (double) i0;
                const int i1 = (i0 + 1) % ringSize;
                const double y = V.ring[(size_t) i0] * (1.0 - frac) + V.ring[(size_t) i1] * frac;

                // TPT one-pole damping lowpass in the loop.
                const double G = dampG / (1.0 + dampG);
                const double bp = (y - V.lpState) * G;
                const double lp = clampState(bp + V.lpState);
                V.lpState = clampState(lp + bp);

                // DC blocker in the loop.
                const double dc = clampState(lp - V.dcX + dcR * V.dcY);
                V.dcX = lp;
                V.dcY = dc;

                // Feedback product with static soft clip, bounded write.
                const double fb = feedbackClip(dc * decayG);
                V.ring[(size_t) V.write] = juce::jlimit(-kStateCeiling, kStateCeiling, excitation + fb);
                V.write = (V.write + 1) % ringSize;

                wetSum += y;
            }

            const double wet = 0.25 * wetSum;
            const double out = ((1.0 - mix) * dry + mix * wet) * outG;
            const double safe = std::isfinite(out) ? juce::jlimit(-2.0, 2.0, out) : 0.0;
            buffer.setSample(c, i, static_cast<T>(safe));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    render(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    render(buffer);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("sympathy");
    for (auto* p : params)
        if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(id->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("sympathy"))
        return;
    for (auto* p : params)
    {
        auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (id == nullptr || !xml->hasAttribute(id->paramID))
            continue;
        const double value = xml->getDoubleAttribute(id->paramID);
        if (std::isfinite(value))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
