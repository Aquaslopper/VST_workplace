#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr double kTwoPi = 6.283185307179586;

// Cabinet crossover and rotor geometry. These are design values, recorded in
// docs/wirbel.md; they are physical units and therefore rate independent.
constexpr float kCrossoverHz = 800.0f;      // Leslie-style horn/drum split.
constexpr float kCrossoverQ = 0.70710678f;  // JUCE's 12 dB/oct Butterworth Q.
constexpr double kBaseDelayMs = 3.0;        // Shared by both bands: no comb at neutral.
constexpr double kHornSwingMs = 0.55;       // ~2.4 % peak pitch shift at 6.8 Hz.
constexpr double kDrumSwingMs = 0.30;
constexpr double kHornChoraleHz = 0.80;
constexpr double kHornTremoloHz = 6.80;
constexpr double kDrumChoraleHz = 0.70;
constexpr double kDrumTremoloHz = 5.70;
constexpr double kHornAccelSec = 0.9;
constexpr double kHornDecelSec = 1.8;
constexpr double kDrumAccelSec = 1.4;
constexpr double kDrumDecelSec = 2.6;
constexpr double kBrakeDecelFactor = 2.0;
constexpr double kHornAmDepth = 0.8;
constexpr double kDrumAmDepth = 0.35;
constexpr double kRampSeconds = 0.02;
constexpr double kMaxRotorRateHz = 10.0;
constexpr double kMaxLevelGain = 15.848932;  // +24 dB.
constexpr int kMaxDelayMs = 16;

// Hostile input and numeric blowups (NaN/Inf under /fp:fast) are folded to
// silence; the final guard is the repo's [-2, 2] safety clamp.
constexpr float kInputLimit = 16.0f;
constexpr float kOutputLimit = 2.0f;

const char* const kStateTag = "wirbel";

float sanitiseInput(float x) noexcept
{
    return (x >= -kInputLimit && x <= kInputLimit) ? x : 0.0f;
}

float safetyGuard(float x) noexcept
{
    if (x >= kOutputLimit) return kOutputLimit;
    if (x <= -kOutputLimit) return -kOutputLimit;
    return (x >= -kOutputLimit) ? x : 0.0f;  // also catches NaN
}

double rateCoefficient(double tauSeconds, double sampleRate) noexcept
{
    return 1.0 - std::exp(-1.0 / (tauSeconds * sampleRate));
}

juce::String percentText(float value, int)
{
    return juce::String(juce::roundToInt(value)) + "%";
}

juce::String decibelText(float value, int)
{
    return (value > 0.0f ? "+" : "") + juce::String(value, 1) + " dB";
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto percentRange = juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f);
    const auto widthRange = juce::NormalisableRange<float>(0.0f, 200.0f, 0.1f);
    const auto levelRange = juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f);
    const auto percentAttributes = juce::AudioParameterFloatAttributes().withStringFromValueFunction(percentText);

    const auto addFloat = [](juce::AudioProcessorParameterGroup& group,
                             std::unique_ptr<juce::AudioParameterFloat> parameter)
    {
        auto* raw = parameter.get();
        group.addChild(std::move(parameter));
        return raw;
    };

    {
        auto rotorGroup = std::make_unique<juce::AudioProcessorParameterGroup>("rotor", "Rotor", " | ");

        auto speeds = std::make_unique<juce::AudioProcessorParameterGroup>("speeds", "Speeds", " | ");
        auto hornFastParam = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("horn_fast", 1), "Horn Fast", false);
        hornFastP = hornFastParam.get();
        speeds->addChild(std::move(hornFastParam));

        auto drumFastParam = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("drum_fast", 1), "Drum Fast", false);
        drumFastP = drumFastParam.get();
        speeds->addChild(std::move(drumFastParam));

        auto brakeParam = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("brake", 1), "Brake", false);
        brakeP = brakeParam.get();
        speeds->addChild(std::move(brakeParam));

        rotorGroup->addChild(std::move(speeds));
        balanceP = addFloat(*rotorGroup, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("balance", 1), "Balance", percentRange, 50.0f, percentAttributes));
        addParameterGroup(std::move(rotorGroup));
    }

    {
        auto cabinetGroup = std::make_unique<juce::AudioProcessorParameterGroup>("cabinet", "Cabinet", " | ");
        depthP = addFloat(*cabinetGroup, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("depth", 1), "Depth", percentRange, 70.0f, percentAttributes));
        widthP = addFloat(*cabinetGroup, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("width", 1), "Width", widthRange, 100.0f, percentAttributes));
        driveP = addFloat(*cabinetGroup, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("drive", 1), "Drive", percentRange, 0.0f, percentAttributes));
        addParameterGroup(std::move(cabinetGroup));
    }

    {
        auto outputGroup = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Output", " | ");
        mixP = addFloat(*outputGroup, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mix", 1), "Mix", percentRange, 100.0f, percentAttributes));
        levelP = addFloat(*outputGroup, std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("level", 1), "Level", levelRange, 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(decibelText)));
        addParameterGroup(std::move(outputGroup));
    }

    snapSmoothersToParameters();
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::Rotor::prepare(double sampleRate, int blockSize, double maxDelayMs)
{
    const auto maxDelaySamples = juce::jmax(8, static_cast<int>(std::ceil(maxDelayMs * 0.001 * sampleRate)));

    juce::dsp::ProcessSpec spec;
    spec.sampleRate = sampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32>(juce::jmax(1, blockSize));
    spec.numChannels = 1;

    for (auto& delayLine : line)
    {
        delayLine.setMaximumDelayInSamples(maxDelaySamples);
        delayLine.prepare(spec);
        delayLine.reset();
    }

    phase = 0.0;
    rate = 0.0;
}

void PluginProcessor::Rotor::reset(double startRate) noexcept
{
    phase = 0.0;
    rate = juce::jlimit(0.0, kMaxRotorRateHz, startRate);
    for (auto& delayLine : line)
        delayLine.reset();
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    maxBlockSize = juce::jmax(1, samplesPerBlock);

    for (auto* scratch : { &dryBuffer, &lowBuffer, &highBuffer, &convertedIn, &convertedOut })
    {
        scratch->setSize(2, maxBlockSize, false, false, false);
        scratch->clear();
    }

    juce::dsp::ProcessSpec filterSpec;
    filterSpec.sampleRate = currentSampleRate;
    filterSpec.maximumBlockSize = static_cast<juce::uint32>(maxBlockSize);
    filterSpec.numChannels = 1;

    const auto crossover = juce::jmin(kCrossoverHz, static_cast<float>(currentSampleRate * 0.45));

    const auto prepareSections = [&](auto& sections, juce::dsp::StateVariableTPTFilterType type)
    {
        for (auto& filter : sections)
        {
            filter.setType(type);
            filter.setCutoffFrequency(crossover);
            filter.setResonance(kCrossoverQ);
            filter.prepare(filterSpec);
            filter.reset();
        }
    };
    prepareSections(lowSectionA, juce::dsp::StateVariableTPTFilterType::lowpass);
    prepareSections(lowSectionB, juce::dsp::StateVariableTPTFilterType::lowpass);
    prepareSections(highSectionA, juce::dsp::StateVariableTPTFilterType::highpass);
    prepareSections(highSectionB, juce::dsp::StateVariableTPTFilterType::highpass);

    horn.prepare(currentSampleRate, maxBlockSize, kMaxDelayMs);
    drum.prepare(currentSampleRate, maxBlockSize, kMaxDelayMs);

    for (auto* smoother : { &balanceSm, &depthSm, &widthSm, &driveSm, &mixSm, &levelSm })
        smoother->reset(currentSampleRate, kRampSeconds);

    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    for (auto& filter : lowSectionA) filter.reset();
    for (auto& filter : lowSectionB) filter.reset();
    for (auto& filter : highSectionA) filter.reset();
    for (auto& filter : highSectionB) filter.reset();

    horn.reset(hornFastP != nullptr && hornFastP->get() ? kHornTremoloHz : kHornChoraleHz);
    drum.reset(drumFastP != nullptr && drumFastP->get() ? kDrumTremoloHz : kDrumChoraleHz);

    for (auto* scratch : { &dryBuffer, &lowBuffer, &highBuffer, &convertedIn, &convertedOut })
        scratch->clear();

    snapSmoothersToParameters();
}

void PluginProcessor::snapSmoothersToParameters() noexcept
{
    const auto unit = [](const juce::AudioParameterFloat* parameter, double fallback)
    {
        return parameter != nullptr ? juce::jlimit(0.0, 1.0, static_cast<double>(parameter->get()) * 0.01)
                                    : fallback;
    };

    balanceSm.setCurrentAndTargetValue(unit(balanceP, 0.5));
    depthSm.setCurrentAndTargetValue(unit(depthP, 0.7));
    widthSm.setCurrentAndTargetValue(unit(widthP, 0.5) * 2.0);
    driveSm.setCurrentAndTargetValue(unit(driveP, 0.0));
    mixSm.setCurrentAndTargetValue(unit(mixP, 1.0));
    const auto levelDb = levelP != nullptr ? static_cast<double>(levelP->get()) : 0.0;
    levelSm.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(levelDb, -100.0));
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto numSamples = buffer.getNumSamples();
    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels(), 2);

    if (numSamples <= 0 || numChannels <= 0 || maxBlockSize <= 0 || currentSampleRate <= 0.0)
        return;

    std::array<const float*, 2> inputPointers {};
    std::array<float*, 2> outputPointers {};

    for (int offset = 0; offset < numSamples; offset += maxBlockSize)
    {
        const auto blockLength = juce::jmin(maxBlockSize, numSamples - offset);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            inputPointers[static_cast<size_t>(channel)] = mainInput.getReadPointer(channel) + offset;
            outputPointers[static_cast<size_t>(channel)] = mainOutput.getWritePointer(channel) + offset;
        }

        processRange(inputPointers.data(), outputPointers.data(), numChannels, blockLength);
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto numSamples = buffer.getNumSamples();
    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const auto numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels(), 2);

    if (numSamples <= 0 || numChannels <= 0 || maxBlockSize <= 0 || currentSampleRate <= 0.0)
        return;

    std::array<const float*, 2> inputPointers {};
    std::array<float*, 2> outputPointers {};

    for (int offset = 0; offset < numSamples; offset += maxBlockSize)
    {
        const auto blockLength = juce::jmin(maxBlockSize, numSamples - offset);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* converted = convertedIn.getWritePointer(channel);
            const auto* source = mainInput.getReadPointer(channel);
            for (int i = 0; i < blockLength; ++i)
                converted[i] = static_cast<float>(source[offset + i]);

            inputPointers[static_cast<size_t>(channel)] = converted;
            outputPointers[static_cast<size_t>(channel)] = convertedOut.getWritePointer(channel);
        }

        processRange(inputPointers.data(), outputPointers.data(), numChannels, blockLength);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* destination = mainOutput.getWritePointer(channel);
            const auto* converted = convertedOut.getReadPointer(channel);
            for (int i = 0; i < blockLength; ++i)
                destination[offset + i] = static_cast<double>(converted[i]);
        }
    }
}

void PluginProcessor::processRange(const float* const* input, float* const* output,
                                   int numChannels, int numSamples)
{
    const auto n = juce::jmin(numSamples, maxBlockSize);

    if (n <= 0 || numChannels <= 0)
        return;

    const auto sampleRate = currentSampleRate;


    // One parameter snapshot per block; the raw atomics are never read in the
    // per-sample loop.
    const auto unitOf = [](const juce::AudioParameterFloat* parameter, double fallback)
    {
        return parameter != nullptr ? juce::jlimit(0.0, 1.0, static_cast<double>(parameter->get()) * 0.01)
                                    : fallback;
    };

    balanceSm.setTargetValue(unitOf(balanceP, 0.5));
    depthSm.setTargetValue(unitOf(depthP, 0.7));
    widthSm.setTargetValue(unitOf(widthP, 1.0) * 2.0);
    driveSm.setTargetValue(unitOf(driveP, 0.0));
    mixSm.setTargetValue(unitOf(mixP, 1.0));
    levelSm.setTargetValue(static_cast<double>(juce::Decibels::decibelsToGain(
        levelP != nullptr ? levelP->get() : 0.0f, -100.0f)));

    const auto braking = brakeP != nullptr && brakeP->get();
    const auto hornTarget = braking ? 0.0
                                    : (hornFastP != nullptr && hornFastP->get() ? kHornTremoloHz : kHornChoraleHz);
    const auto drumTarget = braking ? 0.0
                                    : (drumFastP != nullptr && drumFastP->get() ? kDrumTremoloHz : kDrumChoraleHz);

    const auto hornCoef = rateCoefficient(
        (hornTarget > horn.rate ? kHornAccelSec : kHornDecelSec) * (braking ? kBrakeDecelFactor : 1.0),
        sampleRate);
    const auto drumCoef = rateCoefficient(
        (drumTarget > drum.rate ? kDrumAccelSec : kDrumDecelSec) * (braking ? kBrakeDecelFactor : 1.0),
        sampleRate);

    std::array<float*, 2> dry {};
    std::array<float*, 2> low {};
    std::array<float*, 2> high {};
    for (int channel = 0; channel < numChannels; ++channel)
    {
        dry[static_cast<size_t>(channel)] = dryBuffer.getWritePointer(channel);
        low[static_cast<size_t>(channel)] = lowBuffer.getWritePointer(channel);
        high[static_cast<size_t>(channel)] = highBuffer.getWritePointer(channel);
    }

    // Dry capture + amp drive. The blend is odd-symmetric and slope-1 at zero,
    // so it saturates without makeup gain and is exactly linear at 0 %.
    for (int i = 0; i < n; ++i)
    {
        const auto driveMix = static_cast<float>(juce::jlimit(0.0, 1.0, driveSm.getNextValue()));

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            const auto drySample = sanitiseInput(input[index][i]);
            dry[index][i] = drySample;

            const auto driven = driveMix <= 0.0f
                ? drySample
                : (1.0f - driveMix) * drySample + driveMix * std::tanh(drySample);

            low[index][i] = driven;
            high[index][i] = driven;
        }
    }

    // LR4 split: two cascaded Butterworth sections per band sum to a flat
    // allpass, so depth = 0 leaves the spectrum untouched.
    for (int channel = 0; channel < numChannels; ++channel)
    {
        const auto index = static_cast<size_t>(channel);

        auto lowBlock = juce::dsp::AudioBlock<float>(lowBuffer)
                            .getSubBlock(0, static_cast<size_t>(n))
                            .getSingleChannelBlock(index);
        juce::dsp::ProcessContextReplacing<float> lowContext(lowBlock);
        lowSectionA[index].process(lowContext);
        lowSectionB[index].process(lowContext);

        auto highBlock = juce::dsp::AudioBlock<float>(highBuffer)
                             .getSubBlock(0, static_cast<size_t>(n))
                             .getSingleChannelBlock(index);
        juce::dsp::ProcessContextReplacing<float> highContext(highBlock);
        highSectionA[index].process(highContext);
        highSectionB[index].process(highContext);
    }

    const auto baseDelaySamples = kBaseDelayMs * 0.001 * sampleRate;
    const auto hornSwingSamples = kHornSwingMs * 0.001 * sampleRate;
    const auto drumSwingSamples = kDrumSwingMs * 0.001 * sampleRate;
    const auto maxDelaySamples = static_cast<double>(horn.line[0].getMaximumDelayInSamples()) - 1.0;
    const auto minDelaySamples = 1.0;

    // Rotors: speed and phase advance once per sample (never per channel),
    // which keeps motion independent of the host block size.
    for (int i = 0; i < n; ++i)
    {
        const auto depthValue = juce::jlimit(0.0, 1.0, depthSm.getNextValue());
        const auto balanceValue = juce::jlimit(0.0, 1.0, balanceSm.getNextValue());
        // Tilt: both rotors at unity in the centre (flat with depth = 0), the
        // opposite rotor fading out toward either end.
        const auto hornGain = juce::jmin(1.0, 2.0 * balanceValue);
        const auto drumGain = juce::jmin(1.0, 2.0 * (1.0 - balanceValue));

        horn.rate += (hornTarget - horn.rate) * hornCoef;
        if (std::abs(hornTarget - horn.rate) < 1.0e-5)
            horn.rate = hornTarget;
        horn.rate = juce::jlimit(0.0, kMaxRotorRateHz, horn.rate);

        drum.rate += (drumTarget - drum.rate) * drumCoef;
        if (std::abs(drumTarget - drum.rate) < 1.0e-5)
            drum.rate = drumTarget;
        drum.rate = juce::jlimit(0.0, kMaxRotorRateHz, drum.rate);

        horn.phase += kTwoPi * horn.rate / sampleRate;
        if (!(horn.phase >= 0.0 && horn.phase < kTwoPi))
            horn.phase = 0.0;

        drum.phase += kTwoPi * drum.rate / sampleRate;
        if (!(drum.phase >= 0.0 && drum.phase < kTwoPi))
            drum.phase = 0.0;

        const auto hornSin = std::sin(horn.phase);
        const auto hornCos = std::cos(horn.phase);
        const auto drumSin = std::sin(drum.phase);
        const auto drumCos = std::cos(drum.phase);

        const auto hornSwing = hornSwingSamples * depthValue;
        const auto drumSwing = drumSwingSamples * depthValue;

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto index = static_cast<size_t>(channel);

            // The second mic sits 90 degrees further around the cabinet.
            const auto hornSinMic = channel == 0 ? hornSin : hornCos;
            const auto hornCosMic = channel == 0 ? hornCos : -hornSin;
            const auto drumSinMic = channel == 0 ? drumSin : drumCos;
            const auto drumCosMic = channel == 0 ? drumCos : -drumSin;

            const auto hornDelay = juce::jlimit(
                minDelaySamples, maxDelaySamples, baseDelaySamples + hornSwing * hornSinMic);
            const auto drumDelay = juce::jlimit(
                minDelaySamples, maxDelaySamples, baseDelaySamples + drumSwing * drumSinMic);

            horn.line[index].pushSample(0, high[index][i]);
            const auto hornSample = horn.line[index].popSample(0, static_cast<float>(hornDelay));

            drum.line[index].pushSample(0, low[index][i]);
            const auto drumSample = drum.line[index].popSample(0, static_cast<float>(drumDelay));

            const auto hornAm = 1.0 - kHornAmDepth * depthValue * (0.5 - 0.5 * hornCosMic);
            const auto drumAm = 1.0 - kDrumAmDepth * depthValue * (0.5 - 0.5 * drumCosMic);

            output[index][i] = static_cast<float>(
                hornGain * static_cast<double>(hornSample) * hornAm
                + drumGain * static_cast<double>(drumSample) * drumAm);

        }
    }

    // Width on the wet stereo pair, then dry/wet, level, and the final guard.
    for (int i = 0; i < n; ++i)
    {
        const auto widthValue = juce::jlimit(0.0, 2.0, widthSm.getNextValue());
        const auto mixValue = juce::jlimit(0.0, 1.0, mixSm.getNextValue());
        const auto levelValue = levelSm.getNextValue();
        const auto levelGain = (levelValue >= 0.0 && levelValue <= kMaxLevelGain) ? levelValue : 1.0;

        if (numChannels == 2)
        {
            const auto mid = 0.5f * (output[0][i] + output[1][i]);
            const auto side = 0.5f * (output[0][i] - output[1][i]) * static_cast<float>(widthValue);
            output[0][i] = mid + side;
            output[1][i] = mid - side;
        }

        for (int channel = 0; channel < numChannels; ++channel)
        {
            const auto index = static_cast<size_t>(channel);
            const auto drySample = static_cast<double>(dry[index][i]);
            const auto wetSample = static_cast<double>(output[index][i]);

            const auto mixed = mixValue <= 0.0 ? drySample
                                               : (mixValue >= 1.0 ? wetSample
                                                                  : drySample * (1.0 - mixValue) + wetSample * mixValue);


            output[index][i] = safetyGuard(static_cast<float>(mixed * levelGain));
        }
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    const std::vector<BasePluginEditor::SwitchSpec> switches {
        { "horn_fast", BasePluginEditor::Type::Toggle },
        { "drum_fast", BasePluginEditor::Type::Toggle },
        { "brake", BasePluginEditor::Type::Toggle },
    };

    const std::vector<BasePluginEditor::KnobSpec> knobs {
        { "balance", HardwareLookAndFeel::Knob::Standard, 104 },
        { "depth", HardwareLookAndFeel::Knob::PointerIvory, 104 },
        { "width", HardwareLookAndFeel::Knob::FlutedSilver, 88 },
        { "drive", HardwareLookAndFeel::Knob::PointerBrown, 88 },
        { "mix", HardwareLookAndFeel::Knob::PointerBlue, 88 },
        { "level", HardwareLookAndFeel::Knob::Standard, 88 },
    };

    return new BasePluginEditor(*this, {}, switches, nullptr, knobs);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml(kStateTag);

    for (auto* parameter : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml.setAttribute(withId->paramID, static_cast<double>(parameter->getValue()));

    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);

    if (xml == nullptr || !xml->hasTagName(kStateTag))
        return;

    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr || !xml->hasAttribute(withId->paramID))
            continue;

        // Corrupt or out-of-range state degrades to the current value, never to a blast.
        const auto stored = xml->getDoubleAttribute(withId->paramID, static_cast<double>(parameter->getValue()));
        if (stored >= 0.0 && stored <= 1.0)
            parameter->setValueNotifyingHost(static_cast<float>(stored));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
