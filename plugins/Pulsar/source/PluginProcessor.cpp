#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

// Note divisions offered for the step rate. Index order is the musical ladder
// 1/4 .. 1/64 with dotted (.) and triplet (T) variants. "stepsPerBeat" is how
// many sequencer steps fall in one quarter-note; the phase advances by
// stepsPerBeat * bpm / 60 steps per second, so the *physical* tempo of the
// pattern is identical at 44.1 kHz and 192 kHz (B2 invariance).
const juce::StringArray kRateTacts {
    "1/4", "1/4.", "1/4T",
    "1/8", "1/8.", "1/8T",
    "1/16", "1/16.", "1/16T",
    "1/32", "1/32.", "1/32T",
    "1/64", "1/64.", "1/64T"
};
constexpr std::array<double, 15> kRateBeats {
    1.0, 1.0 / 1.5, 1.5,
    2.0, 2.0 / 1.5, 3.0,
    4.0, 4.0 / 1.5, 6.0,
    8.0, 8.0 / 1.5, 12.0,
    16.0, 16.0 / 1.5, 24.0
};

const juce::StringArray kShapeNames { "Hold", "Tri", "Sine", "Saw", "Square", "Noise" };
const juce::StringArray kStereoNames { "Mono", "Stereo", "Ping-Pong" };

constexpr double kPi = 3.14159265358979323846;

// /fp:fast safe finite check: NaN and Inf both have the all-ones exponent field.
bool finiteD(double x) noexcept
{
    std::uint64_t bits;
    std::memcpy(&bits, &x, sizeof bits);
    return (bits & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

// Deterministic per-step pseudo-random in [0, 1) for the Noise shape's flicker.
double hash01(int s) noexcept
{
    std::uint32_t x = static_cast<std::uint32_t>(s) * 2654435761u + 0x9E3779B9u;
    x ^= x >> 15;
    x *= 0x85EBCA6Bu;
    x ^= x >> 13;
    return static_cast<double>(x & 0xFFFFFFu) / static_cast<double>(0x1000000u);
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto pattern = std::make_unique<Group>("pattern", "Pattern", "|");
    auto gate = std::make_unique<Group>("gate", "Gate", "|");
    auto level = std::make_unique<Group>("level", "Level", "|");

    for (int i = 0; i < kSteps; ++i)
    {
        const auto nn = juce::String(i + 1).paddedLeft('0', 2);
        auto on = std::make_unique<juce::AudioParameterBool>(juce::ParameterID("step_" + nn, 1),
                                                            "Step " + nn, true);
        stepOn[i] = on.get();
        gate->addChild(std::move(on));

        auto lvl = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("level_" + nn, 1), "Level " + nn,
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f);
        stepLevel[i] = lvl.get();
        level->addChild(std::move(lvl));
    }
    pattern->addChild(std::move(gate));
    pattern->addChild(std::move(level));

    auto controls = std::make_unique<Group>("controls", "Controls", "|");

    rate = new juce::AudioParameterChoice(juce::ParameterID("rate", 1), "Rate", kRateTacts, 4); // 1/8
    controls->addChild(std::unique_ptr<juce::AudioParameterChoice>(rate));

    bpm = new juce::AudioParameterFloat(juce::ParameterID("bpm", 1), "Tempo",
                                         juce::NormalisableRange<float>(40.0f, 240.0f, 0.1f), 120.0f);
    controls->addChild(std::unique_ptr<juce::AudioParameterFloat>(bpm));

    swing = new juce::AudioParameterFloat(juce::ParameterID("swing", 1), "Swing",
                                          juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f);
    controls->addChild(std::unique_ptr<juce::AudioParameterFloat>(swing));

    shape = new juce::AudioParameterChoice(juce::ParameterID("shape", 1), "Shape", kShapeNames, 2); // Sine
    controls->addChild(std::unique_ptr<juce::AudioParameterChoice>(shape));

    smooth = new juce::AudioParameterFloat(juce::ParameterID("smooth", 1), "Smooth",
                                           juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 20.0f);
    controls->addChild(std::unique_ptr<juce::AudioParameterFloat>(smooth));

    stereo = new juce::AudioParameterChoice(juce::ParameterID("stereo", 1), "Stereo", kStereoNames, 0); // Mono
    controls->addChild(std::unique_ptr<juce::AudioParameterChoice>(stereo));

    depth = new juce::AudioParameterFloat(juce::ParameterID("depth", 1), "Depth",
                                          juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f);
    controls->addChild(std::unique_ptr<juce::AudioParameterFloat>(depth));

    bipolar = new juce::AudioParameterBool(juce::ParameterID("bipolar", 1), "Pan", false);
    controls->addChild(std::unique_ptr<juce::AudioParameterBool>(bipolar));

    addParameterGroup(std::move(pattern));
    addParameterGroup(std::move(controls));
}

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

void PluginProcessor::setCurrentProgram(int)
{
}

const juce::String PluginProcessor::getProgramName(int)
{
    // Steinberg's VST3 validator fails plugins whose single default program has no name.
    return "Default";
}

void PluginProcessor::changeProgramName(int, const juce::String&)
{
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    this->sampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    dt = 1.0 / this->sampleRate;
    // Start transparent (identity gain) so the first block never dips from silence.
    gain.fill(1.0);
    phase = 0.0;
}

void PluginProcessor::releaseResources()
{
    gain.fill(0.0);
    phase = 0.0;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == layouts.getMainInputChannelSet()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    using Finish = BasePluginEditor::Finish;
    using Type = BasePluginEditor::Type;
    // One finish per quarter of the step row, so the latch bank reads as four beats.
    constexpr Finish colours[] { Finish::Ivory, Finish::Ochre, Finish::Sage, Finish::Brick };
    juce::StringArray faders;
    std::vector<BasePluginEditor::SwitchSpec> switches;
    for (int i = 0; i < kSteps; ++i)
    {
        const auto nn = juce::String(i + 1).paddedLeft('0', 2);
        faders.add("level_" + nn);
        switches.push_back({ "step_" + nn, Type::Latch, colours[i / 4] });
    }
    switches.push_back({ "bipolar", Type::Toggle });
    return new BasePluginEditor(*this, faders, switches, &runningStep);
}

void PluginProcessor::snapshot()
{
    rateBeats = kRateBeats[static_cast<std::size_t>(
        juce::jlimit(0, static_cast<int>(kRateBeats.size()) - 1, rate->getIndex()))];

    effBpm = bpm->get();
    if (auto* host = getPlayHead())
    {
        if (const auto position = host->getPosition())
        {
            if (const auto hostBpm = position->getBpm())
            {
                if (finiteD(*hostBpm) && *hostBpm > 0.0 && *hostBpm < 100000.0)
                    effBpm = juce::jlimit(20.0, 999.0, *hostBpm);
            }
        }
    }

    swingAmt = juce::jlimit(0.0, 100.0, static_cast<double>(swing->get())) * 0.006; // 0..100 % -> 0..0.6
    shapeIdx = juce::jlimit(0, static_cast<int>(kShapeNames.size()) - 1, shape->getIndex());

    // Smooth = equal-power-ish de-click crossfade time, 0..40 ms with a 0.5 ms floor.
    const double ms = juce::jlimit(0.0, 100.0, static_cast<double>(smooth->get())) / 100.0 * 40.0;
    const double tau = juce::jmax(0.0005, ms / 1000.0);
    smoothCoef = 1.0 - std::exp(-dt / tau);

    stereoMode = juce::jlimit(0, 2, stereo->getIndex());
    depthVal = juce::jlimit(0.0, 1.0, depth->get() * 0.01);
    bipolarOn = bipolar->get();

    for (int i = 0; i < kSteps; ++i)
        stepGain[i] = stepOn[i]->get()
            ? juce::jlimit(0.0, 1.0, stepLevel[i]->get() * 0.01)
            : 0.0;
}

double PluginProcessor::swingWarp(double position, double amount) noexcept
{
    const double base = std::floor(position);
    const double f = position - base;
    const bool even = std::fmod(base, 2.0) < 1.0;
    // Even steps stretch, odd steps compress, so a pair still spans exactly two
    // steps: continuous, monotonic, and period-preserving (loops seamlessly).
    return even ? (base + f * (1.0 + amount))
                : (base + (1.0 + amount) + f * (1.0 - amount));
}

double PluginProcessor::envAt(double position, int sh) const noexcept
{
    position = std::fmod(position, static_cast<double>(kSteps));
    if (position < 0.0)
        position += static_cast<double>(kSteps);
    const int step = static_cast<int>(std::floor(position));
    const int prev = step == 0 ? kSteps - 1 : step - 1;
    const double f = position - static_cast<double>(step);

    double a = stepGain[prev];
    double b = stepGain[step];
    double w = 1.0; // Hold: hold the current step's level for the whole step.
    switch (sh)
    {
        case 1: w = f; break;                                                          // Tri
        case 2: w = 0.5 - 0.5 * std::cos(kPi * f); break;                             // Sine
        case 3: w = f * f; break;                                                      // Saw
        case 4: w = (f < 0.5) ? 0.0 : 1.0; break;                                     // Square
        case 5: a *= hash01(prev); b *= hash01(step); w = 1.0; break;                  // Noise
        default: w = 1.0; break;
    }
    return a + (b - a) * w;
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    auto* inBus = getBus(true, 0);
    auto* outBus = getBus(false, 0);
    if (!inBus || !outBus || !inBus->isEnabled() || !outBus->isEnabled()
        || buffer.getNumChannels() == 0)
    {
        buffer.clear();
        runningStep.store(-1, std::memory_order_relaxed);
        return;
    }

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    snapshot();

    auto* left = buffer.getWritePointer(0);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

    // Phase offset (in steps) applied to the right channel per the Stereo mode.
    const int offset = stereoMode == 1 ? 4 : (stereoMode == 2 ? 8 : 0);
    int lastStep = -1;

    const double halfPi = kPi * 0.5;

    for (int n = 0; n < numSamples; ++n)
    {
        // Linear phase accumulator: advanced once per sample so the pattern ticks
        // at the same absolute sample whatever the host's block size (B1).
        phase += rateBeats * effBpm * dt / 60.0;
        if (phase >= static_cast<double>(kSteps))
            phase -= static_cast<double>(kSteps) * std::floor(phase / static_cast<double>(kSteps));

        const double sp = swingWarp(phase, swingAmt);
        const int step = static_cast<int>(std::floor(sp)) % kSteps; // sp >= 0 here
        lastStep = step;

        const double eL = envAt(sp, shapeIdx);
        const double eR = envAt(sp + static_cast<double>(offset), shapeIdx);

        double gL, gR;
        if (bipolarOn)
        {
            // Auto-pan: map the envelope to a [-depth, depth] pan position and
            // place it on the equal-power arc. Gains stay in [1-depth, 1].
            const double pL = depthVal * (2.0 * eL - 1.0);
            const double pR = depthVal * (2.0 * eR - 1.0);
            gL = 1.0 - depthVal * (1.0 - std::cos((pL + 1.0) * 0.5 * halfPi));
            gR = 1.0 - depthVal * (1.0 - std::sin((pR + 1.0) * 0.5 * halfPi));
        }
        else
        {
            // Tremolo: attenuate by depth*(1 - envelope). Gain in [0, 1].
            gL = 1.0 - depthVal * (1.0 - eL);
            gR = 1.0 - depthVal * (1.0 - eR);
        }

        // One shared one-pole de-click ramp, advanced once per sample (not per
        // channel), so both channels track the same control clock.
        gain[0] += (gL - gain[0]) * smoothCoef;
        if (right)
            gain[1] += (gR - gain[1]) * smoothCoef;
        // Safety net: the ramp is a convex blend of two [0,1] values, so it
        // stays in [0,1]; clamp guards against any /fp:fast drift.
        gain[0] = juce::jlimit(0.0, 1.0, gain[0]);
        if (right)
            gain[1] = juce::jlimit(0.0, 1.0, gain[1]);

        // Hostile input (NaN/Inf from a misbehaving upstream) must not poison
        // the output. There is no feedback path, so zeroing the sample is enough.
        const double inL = finiteD(static_cast<double>(left[n])) ? static_cast<double>(left[n]) : 0.0;
        double outL = inL * gain[0];
        outL = juce::jlimit(-2.0, 2.0, outL);
        left[n] = static_cast<T>(outL);

        if (right)
        {
            const double inR = finiteD(static_cast<double>(right[n])) ? static_cast<double>(right[n]) : 0.0;
            double outR = inR * gain[1];
            outR = juce::jlimit(-2.0, 2.0, outR);
            right[n] = static_cast<T>(outR);
        }
    }

    runningStep.store(lastStep, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    render(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    render(buffer, midiMessages);
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("pulsar");
    for (auto* param : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(withId->paramID, static_cast<double>(withId->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("pulsar"))
        return;
    for (auto* param : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param);
        if (!withId || !xml->hasAttribute(withId->paramID))
            continue;
        const double value = xml->getDoubleAttribute(withId->paramID);
        if (finiteD(value))
            withId->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
