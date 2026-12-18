#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kButterworthQ = 0.70710678118654752440;
constexpr double kInvSqrt8 = 0.35355339059327376220;

// Prime diffuser lengths at 44.1 kHz (longer spacing for clear 0%->100% diffusion sweep)
constexpr std::array<double, 4> kBaseInputDiffuserLengths { 149.0, 223.0, 379.0, 563.0 };
constexpr std::array<double, 4> kBaseTankDiffuserLengths  { 241.0, 353.0, 467.0, 613.0 };

// Mutually prime FDN line lengths at 44.1 kHz (29.7 ms - 72.4 ms base plate)
constexpr std::array<double, 8> kBaseFdnDelays {
    1310.0, 1523.0, 1759.0, 2017.0, 2293.0, 2579.0, 2879.0, 3191.0
};

// Prime-spaced stereo early reflection taps at 44.1 kHz (staggered L/R pickups)
constexpr std::array<double, 8> kErTapDelaysL { 173.0, 331.0, 521.0, 757.0, 1013.0, 1289.0, 1601.0, 1931.0 };
constexpr std::array<double, 8> kErTapDelaysR { 211.0, 389.0, 587.0, 823.0, 1069.0, 1361.0, 1667.0, 2003.0 };
constexpr std::array<double, 8> kErTapGains   { 0.38, -0.32, 0.27, -0.22, 0.18, -0.15, 0.12, -0.09 };

// Slow plate modulation frequencies (Hz)
constexpr std::array<double, 4> kLfoRatesHz { 0.29, 0.41, 0.53, 0.67 };

inline double readCircularLinear(const double* buf, int bufferSize, int writePos, double delaySamples) noexcept
{
    double readPos = static_cast<double>(writePos) - delaySamples;
    while (readPos < 0.0)
        readPos += static_cast<double>(bufferSize);
    while (readPos >= static_cast<double>(bufferSize))
        readPos -= static_cast<double>(bufferSize);

    const int i0 = static_cast<int>(readPos);
    int i1 = i0 + 1;
    if (i1 >= bufferSize)
        i1 = 0;

    const double frac = readPos - static_cast<double>(i0);
    return buf[i0] + frac * (buf[i1] - buf[i0]);
}
} // namespace

void PluginProcessor::Biquad::setLowpass(double freq, double q, double sampleRate) noexcept
{
    const double clampedFreq = std::clamp(freq, 10.0, 0.45 * sampleRate);
    const double k = std::tan(kPi * clampedFreq / sampleRate);
    const double norm = 1.0 / (1.0 + k / q + k * k);
    a0 = k * k * norm;
    a1 = 2.0 * a0;
    a2 = a0;
    b1 = 2.0 * (k * k - 1.0) * norm;
    b2 = (1.0 - k / q + k * k) * norm;
}

void PluginProcessor::Biquad::setHighpass(double freq, double q, double sampleRate) noexcept
{
    const double clampedFreq = std::clamp(freq, 10.0, 0.45 * sampleRate);
    const double k = std::tan(kPi * clampedFreq / sampleRate);
    const double norm = 1.0 / (1.0 + k / q + k * k);
    a0 = norm;
    a1 = -2.0 * a0;
    a2 = a0;
    b1 = 2.0 * (k * k - 1.0) * norm;
    b2 = (1.0 - k / q + k * k) * norm;
}

void PluginProcessor::Biquad::setFirstOrderAllpass(double freq, double sampleRate) noexcept
{
    const double clampedFreq = std::clamp(freq, 20.0, 0.42 * sampleRate);
    const double t = std::tan(kPi * clampedFreq / sampleRate);
    const double c = (t - 1.0) / (t + 1.0);
    a0 = c;
    a1 = 1.0;
    a2 = 0.0;
    b1 = c;
    b2 = 0.0;
}

void PluginProcessor::LR4Crossover::setFrequency(double freq, double sampleRate) noexcept
{
    lp1.setLowpass(freq, kButterworthQ, sampleRate);
    lp2.setLowpass(freq, kButterworthQ, sampleRate);
    hp1.setHighpass(freq, kButterworthQ, sampleRate);
    hp2.setHighpass(freq, kButterworthQ, sampleRate);
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto pctAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });

    const auto msAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 1) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto space999Attrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v));
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto freqAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 1) + " kHz";
            return juce::String(juce::roundToInt(v)) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("kHz"))
                return trimmed.dropLastCharacters(3).trim().getFloatValue() * 1000.0f;
            return trimmed.getFloatValue();
        });

    // Column 1: Space
    auto spaceGroup = std::make_unique<juce::AudioProcessorParameterGroup>("space", "Space", "|");
    {
        auto preDelay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("predelay", 1), "Pre-Delay",
            juce::NormalisableRange<float>(0.0f, 500.0f, 0.0f, 0.5f), 18.0f, msAttrs);
        auto roomSize = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("roomsize", 1), "Room Size",
            juce::NormalisableRange<float>(1.0f, 999.0f, 1.0f, 0.65f), 220.0f, space999Attrs);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay",
            juce::NormalisableRange<float>(1.0f, 999.0f, 1.0f, 0.6f), 280.0f, space999Attrs);
        auto diffusion = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("diffusion", 1), "Diffusion",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.78f, pctAttrs);

        preDelayParam = preDelay.get();
        roomSizeParam = roomSize.get();
        decayParam = decay.get();
        diffusionParam = diffusion.get();

        spaceGroup->addChild(std::move(preDelay));
        spaceGroup->addChild(std::move(roomSize));
        spaceGroup->addChild(std::move(decay));
        spaceGroup->addChild(std::move(diffusion));
        addParameterGroup(std::move(spaceGroup));
    }

    // Column 2: Tone & Reflections
    auto toneGroup = std::make_unique<juce::AudioProcessorParameterGroup>("tone", "Tone", "|");
    {
        auto earlyRefl = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("earlyrefl", 1), "Early Refl",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);
        auto lowCut = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lowcut", 1), "Low Cut",
            juce::NormalisableRange<float>(20.0f, 2000.0f, 0.0f, 0.35f), 20.0f, freqAttrs);
        auto highCut = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("highcut", 1), "High Cut",
            juce::NormalisableRange<float>(1000.0f, 20000.0f, 0.0f, 0.4f), 16000.0f, freqAttrs);
        auto width = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("width", 1), "Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.0f), 1.0f, pctAttrs);

        earlyReflParam = earlyRefl.get();
        lowCutParam = lowCut.get();
        highCutParam = highCut.get();
        widthParam = width.get();

        toneGroup->addChild(std::move(earlyRefl));
        toneGroup->addChild(std::move(lowCut));
        toneGroup->addChild(std::move(highCut));
        toneGroup->addChild(std::move(width));
        addParameterGroup(std::move(toneGroup));
    }

    // Column 3: DeepVerb (Low Mono + Sidechain + 3 compact sub-knobs Attack, Release, Ducking)
    auto deepGroup = std::make_unique<juce::AudioProcessorParameterGroup>("deepverb", "DeepVerb", "|");
    {
        auto lowMono = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lowmono", 1), "Low Mono",
            juce::NormalisableRange<float>(0.0f, 200.0f, 0.0f, 0.8f), 120.0f, freqAttrs);
        auto sidechain = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("sidechain", 1), "Sidechain",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.40f, pctAttrs);

        auto scSubGroup = std::make_unique<juce::AudioProcessorParameterGroup>("scdetail", "Sidechain Detail", "|");
        auto scAttack = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("attack", 1), "Attack",
            juce::NormalisableRange<float>(0.5f, 100.0f, 0.0f, 0.45f), 8.0f, msAttrs);
        auto scRelease = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("release", 1), "Release",
            juce::NormalisableRange<float>(20.0f, 1000.0f, 0.0f, 0.45f), 140.0f, msAttrs);
        auto scDucking = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("ducking", 1), "Ducking",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.60f, pctAttrs);

        lowMonoParam = lowMono.get();
        sidechainParam = sidechain.get();
        scAttackParam = scAttack.get();
        scReleaseParam = scRelease.get();
        scDuckingParam = scDucking.get();

        scSubGroup->addChild(std::move(scAttack));
        scSubGroup->addChild(std::move(scRelease));
        scSubGroup->addChild(std::move(scDucking));

        deepGroup->addChild(std::move(lowMono));
        deepGroup->addChild(std::move(sidechain));
        deepGroup->addChild(std::move(scSubGroup));
        addParameterGroup(std::move(deepGroup));
    }

    // Column 4: Output (Dry, Wet, Vol)
    auto outGroup = std::make_unique<juce::AudioProcessorParameterGroup>("output", "Output", "|");
    {
        auto dry = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dry", 1), "Dry",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 1.0f, pctAttrs);
        auto wet = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wet", 1), "Wet",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.45f, pctAttrs);
        auto vol = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("vol", 1), "Vol",
            juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f, 1.0f), 0.0f, dbAttrs);

        dryParam = dry.get();
        wetParam = wet.get();
        volParam = vol.get();

        outGroup->addChild(std::move(dry));
        outGroup->addChild(std::move(wet));
        outGroup->addChild(std::move(vol));
        addParameterGroup(std::move(outGroup));
    }

    resetReverbState();
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::producesMidi() const
{
#if JucePlugin_ProducesMidiOutput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::isMidiEffect() const
{
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double PluginProcessor::getTailLengthSeconds() const
{
    return 10.0;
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
    // Steinberg's VST3 validator fails plugins whose single default program has no name
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::resetReverbState()
{
    preDelayBuffer.clear();
    erBuffer.clear();
    tankDiffBuffer.clear();
    fdnBuffer.clear();

    for (auto& buf : diffuserBuffers)
        buf.clear();

    preDelayWritePos = 0;
    erWritePos = 0;
    diffuserWritePos = 0;
    tankDiffWritePos = 0;
    fdnWritePos = 0;
    fdnDampState.fill(0.0);
    lfoPhases = { 0.0, 0.25, 0.5, 0.75 };

    dispL1.reset();
    dispL2.reset();
    dispR1.reset();
    dispR2.reset();

    for (int ch = 0; ch < maxChannels; ++ch)
    {
        wetLowCut[ch].reset();
        wetHighCut[ch].reset();
        split500Hz[ch].reset();
        splitLowMono[ch].reset();
    }

    scEnvelope = 0.0;
    stateInitialized = false;

    dryA = static_cast<double>(dryParam->get());
    wetA = static_cast<double>(wetParam->get());
    erA = static_cast<double>(earlyReflParam->get());
    widthA = static_cast<double>(widthParam->get());
    sidechainA = static_cast<double>(sidechainParam->get());
    duckingA = static_cast<double>(scDuckingParam->get());
    diffusionA = static_cast<double>(diffusionParam->get());
    volGainA = std::pow(10.0, static_cast<double>(volParam->get()) / 20.0);
    currentPreDelaySamples = 0.0;
    currentDiffuserDelays = kBaseInputDiffuserLengths;
    currentTankDiffDelays = kBaseTankDiffuserLengths;
    currentFdnDelaySamples = kBaseFdnDelays;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);

    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    const double overallscale = currentSampleRate / 44100.0;

    delaySmoothCoef = 1.0 - std::exp(-1.0 / (0.030 * currentSampleRate));

    preDelayBufferSize = std::max(8, static_cast<int>(std::ceil(maxPreDelaySeconds * currentSampleRate)) + 8);
    preDelayBuffer.setSize(maxChannels, preDelayBufferSize, false, true, false);

    erBufferSize = std::max(16, static_cast<int>(std::ceil(2200.0 * 3.5 * overallscale)) + 16);
    erBuffer.setSize(maxChannels, erBufferSize, false, true, false);

    diffuserBufferSize = std::max(16, static_cast<int>(std::ceil(kBaseInputDiffuserLengths.back() * 2.8 * overallscale)) + 16);
    for (int d = 0; d < numInputDiffusers; ++d)
        diffuserBuffers[d].setSize(maxChannels, diffuserBufferSize, false, true, false);

    tankDiffBufferSize = std::max(16, static_cast<int>(std::ceil(kBaseTankDiffuserLengths.back() * 3.2 * overallscale)) + 16);
    tankDiffBuffer.setSize(numTankDiffusers, tankDiffBufferSize, false, true, false);

    // Room Size 999 reaches 8.5x base delay + modulation headroom
    fdnBufferSize = std::max(64, static_cast<int>(std::ceil(kBaseFdnDelays.back() * 8.8 * overallscale)) + 32);
    fdnBuffer.setSize(numFdnLines, fdnBufferSize, false, true, false);

    // Subtle EMT 240 staggered L/R low-mid dispersion allpasses (3D behind-speaker depth)
    dispL1.setFirstOrderAllpass(320.0, currentSampleRate);
    dispL2.setFirstOrderAllpass(690.0, currentSampleRate);
    dispR1.setFirstOrderAllpass(245.0, currentSampleRate);
    dispR2.setFirstOrderAllpass(530.0, currentSampleRate);

    for (int ch = 0; ch < maxChannels; ++ch)
        split500Hz[ch].setFrequency(500.0, currentSampleRate);

    resetReverbState();
}

void PluginProcessor::releaseResources()
{
    resetReverbState();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;

    return true;
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0 || fdnBufferSize < 64 || preDelayBufferSize < 8)
        return;

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(maxChannels, juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()));

    if (numChannels <= 0)
        return;

    const double overallscale = currentSampleRate / 44100.0;

    // Room Size 1..999: 0.18x (tight small foil) -> 1.0x (~220 studio plate) -> 8.50x (999 monumental space)
    const double roomNorm = std::clamp((static_cast<double>(roomSizeParam->get()) - 1.0) / 998.0, 0.0, 1.0);
    const double sizeScale = 0.18 * std::pow(8.50 / 0.18, roomNorm);
    const double diffScale = 0.45 + 2.05 * roomNorm;
    const double erScale = 0.35 + 2.65 * roomNorm;

    // Decay 1..999: 0.12 s -> ~2.0 s (~280) -> ~240 s near-infinite space tail (999)
    const double decayNorm = std::clamp((static_cast<double>(decayParam->get()) - 1.0) / 998.0, 0.0, 1.0);
    const double rt60 = 0.12 * std::pow(2000.0, decayNorm);

    // EMT 240 HF absorption: plate absorbs highs faster on normal decay, opens luminously for 700..999 space tails
    const double plateDampHz = std::min(6200.0 * std::pow(2.5, decayNorm), 0.42 * currentSampleRate);
    const double fdnDampCoef = 1.0 - std::exp(-2.0 * kPi * plateDampHz / currentSampleRate);
    const double dampAmount = 0.68 - 0.42 * std::pow(decayNorm, 1.6);

    const double targetPreDelaySamples = std::clamp(
        static_cast<double>(preDelayParam->get()) * 0.001 * currentSampleRate,
        0.0, static_cast<double>(preDelayBufferSize - 4));

    std::array<double, numInputDiffusers> targetInputDiffDelays {};
    for (int d = 0; d < numInputDiffusers; ++d)
    {
        const size_t idx = static_cast<size_t>(d);
        targetInputDiffDelays[idx] = std::clamp(
            kBaseInputDiffuserLengths[idx] * overallscale * diffScale,
            4.0, static_cast<double>(diffuserBufferSize - 4));
    }

    const double lfoExcursion = 0.00042 * currentSampleRate;

    std::array<double, numTankDiffusers> targetTankDiffDelays {};
    for (int d = 0; d < numTankDiffusers; ++d)
    {
        const size_t idx = static_cast<size_t>(d);
        targetTankDiffDelays[idx] = std::clamp(
            kBaseTankDiffuserLengths[idx] * overallscale * (0.55 + 2.15 * roomNorm),
            8.0, static_cast<double>(tankDiffBufferSize - 4) - lfoExcursion);
    }

    std::array<double, numFdnLines> targetFdnDelays {};
    std::array<double, numFdnLines> fdnGains {};
    const double maxFdnDelay = static_cast<double>(fdnBufferSize - 16);

    for (int l = 0; l < numFdnLines; ++l)
    {
        const size_t idx = static_cast<size_t>(l);
        const double dSamples = std::clamp(kBaseFdnDelays[idx] * overallscale * sizeScale,
                                           12.0, maxFdnDelay - lfoExcursion - 2.0);
        targetFdnDelays[idx] = dSamples;

        const double delaySec = dSamples / currentSampleRate;
        fdnGains[idx] = std::clamp(std::pow(10.0, -3.0 * delaySec / rt60), 0.0, 0.99992);
    }

    if (!stateInitialized)
    {
        currentPreDelaySamples = targetPreDelaySamples;
        currentDiffuserDelays = targetInputDiffDelays;
        currentTankDiffDelays = targetTankDiffDelays;
        currentFdnDelaySamples = targetFdnDelays;
        stateInitialized = true;
    }

    const double dryB = static_cast<double>(dryParam->get());
    const double wetB = static_cast<double>(wetParam->get());
    const double erB = static_cast<double>(earlyReflParam->get());
    const double widthB = static_cast<double>(widthParam->get());
    const double sidechainB = static_cast<double>(sidechainParam->get());
    const double duckingB = static_cast<double>(scDuckingParam->get());
    const double diffusionB = static_cast<double>(diffusionParam->get());
    const double volGainB = std::pow(10.0, static_cast<double>(volParam->get()) / 20.0);

    const double attackMs = std::max(0.5, static_cast<double>(scAttackParam->get()));
    const double releaseMs = std::max(5.0, static_cast<double>(scReleaseParam->get()));
    const double scAttackCoef = 1.0 - std::exp(-1.0 / (attackMs * 0.001 * currentSampleRate));
    const double scReleaseCoef = 1.0 - std::exp(-1.0 / (releaseMs * 0.001 * currentSampleRate));

    const double lowCutHz = static_cast<double>(lowCutParam->get());
    const double highCutHz = static_cast<double>(highCutParam->get());
    const bool useLowCut = (lowCutHz > 20.5);
    const bool useHighCut = (highCutHz < 19900.0);

    const double lowMonoHz = static_cast<double>(lowMonoParam->get());
    const double lowMonoBlend = (lowMonoHz <= 0.1) ? 0.0 : std::clamp(lowMonoHz / 15.0, 0.0, 1.0);
    const double lowMonoXoverHz = std::max(15.0, lowMonoHz);

    for (int ch = 0; ch < maxChannels; ++ch)
    {
        if (useLowCut)
            wetLowCut[static_cast<size_t>(ch)].setHighpass(lowCutHz, kButterworthQ, currentSampleRate);
        if (useHighCut)
            wetHighCut[static_cast<size_t>(ch)].setLowpass(highCutHz, kButterworthQ, currentSampleRate);
        if (lowMonoBlend > 0.0)
            splitLowMono[static_cast<size_t>(ch)].setFrequency(lowMonoXoverHz, currentSampleRate);
    }

    std::array<double, 4> lfoInc {};
    for (int k = 0; k < 4; ++k)
        lfoInc[static_cast<size_t>(k)] = kLfoRatesHz[static_cast<size_t>(k)] / currentSampleRate;

    const SampleType* inL = mainInput.getReadPointer(0);
    const SampleType* inR = (numChannels > 1) ? mainInput.getReadPointer(1) : inL;
    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    double* preL = preDelayBuffer.getWritePointer(0);
    double* preR = preDelayBuffer.getWritePointer(1);
    double* erL = erBuffer.getWritePointer(0);
    double* erR = erBuffer.getWritePointer(1);

    std::array<double*, numTankDiffusers> tankDiffPtrs {};
    for (int d = 0; d < numTankDiffusers; ++d)
        tankDiffPtrs[static_cast<size_t>(d)] = tankDiffBuffer.getWritePointer(d);

    std::array<double*, numFdnLines> fdnPtrs {};
    for (int l = 0; l < numFdnLines; ++l)
        fdnPtrs[static_cast<size_t>(l)] = fdnBuffer.getWritePointer(l);

    const double invNumSamples = 1.0 / static_cast<double>(numSamples);

    for (int i = 0; i < numSamples; ++i)
    {
        const double ramp = static_cast<double>(i + 1) * invNumSamples;
        const double dryMix = dryA + (dryB - dryA) * ramp;
        const double wetMix = wetA + (wetB - wetA) * ramp;
        const double erMix = erA + (erB - erA) * ramp;
        const double width = widthA + (widthB - widthA) * ramp;
        const double sidechainSens = sidechainA + (sidechainB - sidechainA) * ramp;
        const double duckDepth = duckingA + (duckingB - duckingA) * ramp;
        const double diffusion = diffusionA + (diffusionB - diffusionA) * ramp;
        const double masterVol = volGainA + (volGainB - volGainA) * ramp;

        const double drySampleL = static_cast<double>(inL[i]);
        const double drySampleR = static_cast<double>(inR[i]);

        // Gentle Airwindows-style anti-denormal noise floor on tank excitation
        double inReverbL = drySampleL;
        double inReverbR = drySampleR;
        if (std::abs(inReverbL) < 1.18e-23)
            inReverbL = static_cast<double>(fpdL) * 1.18e-17;
        if (std::abs(inReverbR) < 1.18e-23)
            inReverbR = static_cast<double>(fpdR) * 1.18e-17;

        // 1. Pre-delay (up to 500 ms, smoothly slewed)
        currentPreDelaySamples += (targetPreDelaySamples - currentPreDelaySamples) * delaySmoothCoef;
        preL[preDelayWritePos] = inReverbL;
        preR[preDelayWritePos] = inReverbR;
        const double pdL = readCircularLinear(preL, preDelayBufferSize, preDelayWritePos, currentPreDelaySamples);
        const double pdR = readCircularLinear(preR, preDelayBufferSize, preDelayWritePos, currentPreDelaySamples);
        if (++preDelayWritePos >= preDelayBufferSize)
            preDelayWritePos = 0;

        // 2. Stereo Early Reflections (8 staggered prime taps scaled by Room Size)
        erL[erWritePos] = pdL;
        erR[erWritePos] = pdR;
        double earlyL = 0.0;
        double earlyR = 0.0;
        for (int t = 0; t < numErTaps; ++t)
        {
            const size_t idx = static_cast<size_t>(t);
            const double dL = std::min(kErTapDelaysL[idx] * overallscale * erScale, static_cast<double>(erBufferSize - 4));
            const double dR = std::min(kErTapDelaysR[idx] * overallscale * erScale, static_cast<double>(erBufferSize - 4));
            earlyL += readCircularLinear(erL, erBufferSize, erWritePos, dL) * kErTapGains[idx];
            earlyR += readCircularLinear(erR, erBufferSize, erWritePos, dR) * kErTapGains[idx];
        }
        if (++erWritePos >= erBufferSize)
            erWritePos = 0;

        // 3. 4-Stage Variable-Length Input Allpass Diffusers
        double diffL = pdL;
        double diffR = pdR;
        const double diffGain1 = 0.74 * diffusion;
        const double diffGain2 = 0.62 * diffusion;

        for (int d = 0; d < numInputDiffusers; ++d)
        {
            const size_t idx = static_cast<size_t>(d);
            currentDiffuserDelays[idx] += (targetInputDiffDelays[idx] - currentDiffuserDelays[idx]) * delaySmoothCoef;

            const double g = (d < 2) ? diffGain1 : diffGain2;
            double* dBufL = diffuserBuffers[d].getWritePointer(0);
            double* dBufR = diffuserBuffers[d].getWritePointer(1);

            const double delL = readCircularLinear(dBufL, diffuserBufferSize, diffuserWritePos, currentDiffuserDelays[idx]);
            const double vL = diffL + delL * (-g);
            dBufL[diffuserWritePos] = vL;
            diffL = delL + vL * g;

            const double delR = readCircularLinear(dBufR, diffuserBufferSize, diffuserWritePos, currentDiffuserDelays[idx]);
            const double vR = diffR + delR * (-g);
            dBufR[diffuserWritePos] = vR;
            diffR = delR + vR * g;
        }
        if (++diffuserWritePos >= diffuserBufferSize)
            diffuserWritePos = 0;

        // 4. Quadrature LFOs for Gold-Plate Shimmer & Mode Breakup
        std::array<double, 8> lfoValues {};
        for (int k = 0; k < 4; ++k)
        {
            const size_t idx = static_cast<size_t>(k);
            const double phase = lfoPhases[idx] * 2.0 * kPi;
            lfoValues[static_cast<size_t>(k * 2)] = std::sin(phase) * lfoExcursion;
            lfoValues[static_cast<size_t>(k * 2 + 1)] = std::cos(phase) * lfoExcursion;
            lfoPhases[idx] += lfoInc[idx];
            if (lfoPhases[idx] >= 1.0)
                lfoPhases[idx] -= 1.0;
        }

        // 5. 8-Channel Gold-Plate Tank with In-Loop Modulated Decay Diffusion
        std::array<double, numFdnLines> lineOut {};
        for (int l = 0; l < numFdnLines; ++l)
        {
            const size_t idx = static_cast<size_t>(l);
            currentFdnDelaySamples[idx] += (targetFdnDelays[idx] - currentFdnDelaySamples[idx]) * delaySmoothCoef;
            const double readDelay = std::max(4.0, currentFdnDelaySamples[idx] + lfoValues[idx]);
            const double rawSample = readCircularLinear(fdnPtrs[idx], fdnBufferSize, fdnWritePos, readDelay);

            // Proportional gold-plate HF damping inside the loop
            fdnDampState[idx] += fdnDampCoef * (rawSample - fdnDampState[idx]);
            const double damped = rawSample + dampAmount * (fdnDampState[idx] - rawSample);
            lineOut[idx] = damped * fdnGains[idx];
        }

        // In-tank decay diffusion allpasses on 4 of the 8 lines (crucial for audible Diffusion sweep)
        const double tankDiffGain = 0.66 * diffusion;
        for (int d = 0; d < numTankDiffusers; ++d)
        {
            const size_t dIdx = static_cast<size_t>(d);
            const size_t lineIdx = static_cast<size_t>(d * 2);
            currentTankDiffDelays[dIdx] += (targetTankDiffDelays[dIdx] - currentTankDiffDelays[dIdx]) * delaySmoothCoef;

            const double readDel = std::max(4.0, currentTankDiffDelays[dIdx] + lfoValues[dIdx] * 0.6);
            const double delayed = readCircularLinear(tankDiffPtrs[dIdx], tankDiffBufferSize, tankDiffWritePos, readDel);
            const double v = lineOut[lineIdx] + delayed * (-tankDiffGain);
            tankDiffPtrs[dIdx][tankDiffWritePos] = v;
            lineOut[lineIdx] = delayed + v * tankDiffGain;
        }
        if (++tankDiffWritePos >= tankDiffBufferSize)
            tankDiffWritePos = 0;

        // Fast orthonormal 8x8 Walsh-Hadamard feedback mixing
        std::array<double, numFdnLines> h {};
        h[0] = lineOut[0] + lineOut[1]; h[1] = lineOut[0] - lineOut[1];
        h[2] = lineOut[2] + lineOut[3]; h[3] = lineOut[2] - lineOut[3];
        h[4] = lineOut[4] + lineOut[5]; h[5] = lineOut[4] - lineOut[5];
        h[6] = lineOut[6] + lineOut[7]; h[7] = lineOut[6] - lineOut[7];

        std::array<double, numFdnLines> h2 {};
        h2[0] = h[0] + h[2]; h2[1] = h[1] + h[3]; h2[2] = h[0] - h[2]; h2[3] = h[1] - h[3];
        h2[4] = h[4] + h[6]; h2[5] = h[5] + h[7]; h2[6] = h[4] - h[6]; h2[7] = h[5] - h[7];

        std::array<double, numFdnLines> hadamard {};
        hadamard[0] = (h2[0] + h2[4]) * kInvSqrt8;
        hadamard[1] = (h2[1] + h2[5]) * kInvSqrt8;
        hadamard[2] = (h2[2] + h2[6]) * kInvSqrt8;
        hadamard[3] = (h2[3] + h2[7]) * kInvSqrt8;
        hadamard[4] = (h2[0] - h2[4]) * kInvSqrt8;
        hadamard[5] = (h2[1] - h2[5]) * kInvSqrt8;
        hadamard[6] = (h2[2] - h2[6]) * kInvSqrt8;
        hadamard[7] = (h2[3] - h2[7]) * kInvSqrt8;

        // Crossfade between discrete plate echo pairs (0% diffusion) and dense Hadamard mixing (100% diffusion)
        const double mixBlend = std::clamp(diffusion * 1.35, 0.0, 1.0);
        std::array<double, numFdnLines> paired {};
        paired[0] =  lineOut[2];
        paired[1] =  lineOut[3];
        paired[2] = -lineOut[0];
        paired[3] = -lineOut[1];
        paired[4] =  lineOut[6];
        paired[5] =  lineOut[7];
        paired[6] = -lineOut[4];
        paired[7] = -lineOut[5];

        // Unity-calibrated stereo injection across all 8 lines
        const std::array<double, numFdnLines> inputInj {
            ( 0.85 * diffL + 0.15 * diffR) * 0.50,
            ( 0.85 * diffR + 0.15 * diffL) * 0.50,
            ( 0.70 * diffL - 0.30 * diffR) * 0.50,
            ( 0.70 * diffR - 0.30 * diffL) * 0.50,
            (-0.85 * diffL + 0.15 * diffR) * 0.50,
            (-0.85 * diffR + 0.15 * diffL) * 0.50,
            ( 0.60 * diffL + 0.40 * diffR) * 0.50,
            (-0.60 * diffR - 0.40 * diffL) * 0.50
        };

        for (int l = 0; l < numFdnLines; ++l)
        {
            const size_t idx = static_cast<size_t>(l);
            const double fbSample = paired[idx] + mixBlend * (hadamard[idx] - paired[idx]);
            fdnPtrs[idx][fdnWritePos] = fbSample + inputInj[idx];
        }

        if (++fdnWritePos >= fdnBufferSize)
            fdnWritePos = 0;

        // Energy-calibrated orthogonal stereo tank tap readout + EMT 240 pickup dispersion
        double lateL = (lineOut[0] + lineOut[2] - lineOut[4] + lineOut[6] + 0.5 * (lineOut[1] - lineOut[5])) * 0.65;
        double lateR = (lineOut[1] - lineOut[3] + lineOut[5] + lineOut[7] + 0.5 * (lineOut[0] - lineOut[4])) * 0.65;
        lateL = dispL2.process(dispL1.process(lateL));
        lateR = dispR2.process(dispR1.process(lateR));

        double wetL = lateL + earlyL * erMix;
        double wetR = lateR + earlyR * erMix;

        // 6. Wet Low Cut & High Cut
        if (useLowCut)
        {
            wetL = wetLowCut[0].process(wetL);
            wetR = wetLowCut[1].process(wetR);
        }
        if (useHighCut)
        {
            wetL = wetHighCut[0].process(wetL);
            wetR = wetHighCut[1].process(wetR);
        }

        // 7. DeepVerb Sidechain: Wet > 500 Hz ducks Wet <= 500 Hz with Attack, Release, Ducking
        if (sidechainSens > 0.0001 && duckDepth > 0.0001)
        {
            double low500L = 0.0, high500L = 0.0;
            double low500R = 0.0, high500R = 0.0;
            split500Hz[0].process(wetL, low500L, high500L);
            split500Hz[1].process(wetR, low500R, high500R);

            const double detector = 0.5 * (std::abs(high500L) + std::abs(high500R));
            const double envCoef = (detector > scEnvelope) ? scAttackCoef : scReleaseCoef;
            scEnvelope += envCoef * (detector - scEnvelope);

            const double sensDrive = 1.0 + sidechainSens * 44.0;
            const double rawReduction = 1.0 / (1.0 + sensDrive * scEnvelope);
            const double duckGain = std::clamp(1.0 - duckDepth * (1.0 - rawReduction), 0.03, 1.0);

            wetL = low500L * duckGain + high500L;
            wetR = low500R * duckGain + high500R;
        }
        else
        {
            scEnvelope *= (1.0 - scReleaseCoef);
        }

        // 8. DeepVerb Low Mono (0-200 Hz -> Mid) + Width above
        double subL = 0.0, upperL = wetL;
        double subR = 0.0, upperR = wetR;
        if (lowMonoBlend > 0.0)
        {
            splitLowMono[0].process(wetL, subL, upperL);
            splitLowMono[1].process(wetR, subR, upperR);

            const double subMono = 0.5 * (subL + subR);
            subL += (subMono - subL) * lowMonoBlend;
            subR += (subMono - subR) * lowMonoBlend;
        }

        const double upperMid = 0.5 * (upperL + upperR);
        const double upperSide = 0.5 * (upperL - upperR) * width;
        const double finalWetL = subL + (upperMid + upperSide);
        const double finalWetR = subR + (upperMid - upperSide);

        const double mixedL = (drySampleL * dryMix + finalWetL * wetMix) * masterVol;
        const double mixedR = (drySampleR * dryMix + finalWetR * wetMix) * masterVol;

        if (numChannels > 1)
        {
            outL[i] = static_cast<SampleType>(mixedL);
            outR[i] = static_cast<SampleType>(mixedR);
        }
        else
        {
            outL[i] = static_cast<SampleType>(0.5 * (mixedL + mixedR));
        }

        fpdL ^= fpdL << 13;
        fpdL ^= fpdL >> 17;
        fpdL ^= fpdL << 5;
        fpdR ^= fpdR << 13;
        fpdR ^= fpdR >> 17;
        fpdR ^= fpdR << 5;
    }

    dryA = dryB;
    wetA = wetB;
    erA = erB;
    widthA = widthB;
    sidechainA = sidechainB;
    duckingA = duckingB;
    diffusionA = diffusionB;
    volGainA = volGainB;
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
    auto xml = std::make_unique<juce::XmlElement>("deepverb");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("deepverb"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    param->setValueNotifyingHost(std::clamp(val, 0.0f, 1.0f));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
