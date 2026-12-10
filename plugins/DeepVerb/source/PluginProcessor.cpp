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

// Prime diffuser lengths at 44.1 kHz (Jon Dattorro / classic plate spacing)
constexpr std::array<int, 4> kBaseDiffuserLengths { 142, 107, 379, 277 };

// Mutually prime FDN line lengths at 44.1 kHz (29.7 ms - 72.4 ms)
constexpr std::array<double, 8> kBaseFdnDelays {
    1310.0, 1523.0, 1759.0, 2017.0, 2293.0, 2579.0, 2879.0, 3191.0
};

// Prime-spaced stereo early reflection tap offsets at 44.1 kHz
constexpr std::array<double, 8> kErTapDelaysL { 199.0, 353.0, 541.0, 773.0, 1019.0, 1289.0, 1601.0, 1931.0 };
constexpr std::array<double, 8> kErTapDelaysR { 223.0, 389.0, 587.0, 821.0, 1069.0, 1361.0, 1667.0, 2003.0 };
constexpr std::array<double, 8> kErTapGains   { 0.32, -0.27, 0.23, -0.19, 0.16, -0.13, 0.11, -0.09 };

// Slow plate modulation frequencies (Hz)
constexpr std::array<double, 4> kLfoRatesHz { 0.31, 0.43, 0.57, 0.71 };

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
            juce::NormalisableRange<float>(1.0f, 999.0f, 1.0f, 0.7f), 280.0f, space999Attrs);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay",
            juce::NormalisableRange<float>(1.0f, 999.0f, 1.0f, 0.65f), 340.0f, space999Attrs);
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

    // Column 3: DeepVerb
    auto deepGroup = std::make_unique<juce::AudioProcessorParameterGroup>("deepverb", "DeepVerb", "|");
    {
        auto lowMono = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lowmono", 1), "Low Mono",
            juce::NormalisableRange<float>(0.0f, 200.0f, 0.0f, 0.8f), 120.0f, freqAttrs);
        auto sidechain = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("sidechain", 1), "Sidechain",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.25f, pctAttrs);
        auto dry = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dry", 1), "Dry",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 1.0f, pctAttrs);
        auto wet = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wet", 1), "Wet",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);

        lowMonoParam = lowMono.get();
        sidechainParam = sidechain.get();
        dryParam = dry.get();
        wetParam = wet.get();

        deepGroup->addChild(std::move(lowMono));
        deepGroup->addChild(std::move(sidechain));
        deepGroup->addChild(std::move(dry));
        deepGroup->addChild(std::move(wet));
        addParameterGroup(std::move(deepGroup));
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
    fdnBuffer.clear();

    for (auto& buf : diffuserBuffers)
        buf.clear();

    preDelayWritePos = 0;
    erWritePos = 0;
    fdnWritePos = 0;
    diffuserWritePos.fill(0);
    fdnDampState.fill(0.0);
    lfoPhases = { 0.0, 0.25, 0.5, 0.75 };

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
    diffusionA = static_cast<double>(diffusionParam->get());
    currentPreDelaySamples = 0.0;
    currentFdnDelaySamples.fill(1000.0);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);

    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    const double overallscale = currentSampleRate / 44100.0;

    delaySmoothCoef = 1.0 - std::exp(-1.0 / (0.030 * currentSampleRate));
    fdnDampCoef = 1.0 - std::exp(-2.0 * kPi * std::min(7800.0, 0.42 * currentSampleRate) / currentSampleRate);
    scAttackCoef = 1.0 - std::exp(-1.0 / (0.008 * currentSampleRate));
    scReleaseCoef = 1.0 - std::exp(-1.0 / (0.140 * currentSampleRate));

    preDelayBufferSize = std::max(8, static_cast<int>(std::ceil(maxPreDelaySeconds * currentSampleRate)) + 8);
    preDelayBuffer.setSize(maxChannels, preDelayBufferSize, false, true, false);

    erBufferSize = std::max(16, static_cast<int>(std::ceil(2200.0 * 2.5 * overallscale)) + 16);
    erBuffer.setSize(maxChannels, erBufferSize, false, true, false);

    for (int d = 0; d < numInputDiffusers; ++d)
    {
        diffuserLengths[static_cast<size_t>(d)] = std::max(8, static_cast<int>(std::round(static_cast<double>(kBaseDiffuserLengths[static_cast<size_t>(d)]) * overallscale)));
        diffuserBuffers[d].setSize(maxChannels, diffuserLengths[static_cast<size_t>(d)] + 4, false, true, false);
    }

    // Room Size 999 reaches 3.2x base delay + modulation headroom
    fdnBufferSize = std::max(64, static_cast<int>(std::ceil(kBaseFdnDelays.back() * 3.35 * overallscale)) + 32);
    fdnBuffer.setSize(numFdnLines, fdnBufferSize, false, true, false);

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

    // Room Size 1..999 -> smooth tank scale 0.35x .. 3.20x (280 ~ 1.0x)
    const double roomNorm = std::clamp((static_cast<double>(roomSizeParam->get()) - 1.0) / 998.0, 0.0, 1.0);
    const double sizeScale = 0.35 + 2.85 * std::pow(roomNorm, 1.18);
    const double erScale = 0.45 + 1.85 * roomNorm;

    // Decay 1..999 -> perceptual RT60 from 0.16 s up to 42.0 s space tail
    const double decayNorm = std::clamp((static_cast<double>(decayParam->get()) - 1.0) / 998.0, 0.0, 1.0);
    const double rt60 = 0.16 * std::pow(262.5, decayNorm);

    const double targetPreDelaySamples = std::clamp(
        static_cast<double>(preDelayParam->get()) * 0.001 * currentSampleRate,
        0.0, static_cast<double>(preDelayBufferSize - 4));

    std::array<double, numFdnLines> targetFdnDelays {};
    std::array<double, numFdnLines> fdnGains {};
    const double maxFdnDelay = static_cast<double>(fdnBufferSize - 16);
    const double lfoExcursion = 0.00035 * currentSampleRate;

    for (int l = 0; l < numFdnLines; ++l)
    {
        const double dSamples = std::clamp(kBaseFdnDelays[static_cast<size_t>(l)] * overallscale * sizeScale,
                                           16.0, maxFdnDelay - lfoExcursion - 2.0);
        targetFdnDelays[static_cast<size_t>(l)] = dSamples;

        const double delaySec = dSamples / currentSampleRate;
        fdnGains[static_cast<size_t>(l)] = std::clamp(std::pow(10.0, -3.0 * delaySec / rt60), 0.0, 0.9992);
    }

    if (!stateInitialized)
    {
        currentPreDelaySamples = targetPreDelaySamples;
        currentFdnDelaySamples = targetFdnDelays;
        stateInitialized = true;
    }

    const double dryB = static_cast<double>(dryParam->get());
    const double wetB = static_cast<double>(wetParam->get());
    const double erB = static_cast<double>(earlyReflParam->get());
    const double widthB = static_cast<double>(widthParam->get());
    const double sidechainB = static_cast<double>(sidechainParam->get());
    const double diffusionB = static_cast<double>(diffusionParam->get());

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
        const double sidechainAmt = sidechainA + (sidechainB - sidechainA) * ramp;
        const double diffusion = diffusionA + (diffusionB - diffusionA) * ramp;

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

        // 2. Stereo Early Reflections (8 prime taps scaled by Room Size)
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

        // 3. 4-Stage Cascaded Input Allpass Diffusers
        double diffL = pdL;
        double diffR = pdR;
        const double diffGain1 = 0.72 * diffusion;
        const double diffGain2 = 0.60 * diffusion;

        for (int d = 0; d < numInputDiffusers; ++d)
        {
            const double g = (d < 2) ? diffGain1 : diffGain2;
            const int len = diffuserLengths[static_cast<size_t>(d)];
            int pos = diffuserWritePos[static_cast<size_t>(d)];
            double* dBufL = diffuserBuffers[d].getWritePointer(0);
            double* dBufR = diffuserBuffers[d].getWritePointer(1);

            const double delL = dBufL[pos];
            const double vL = diffL + delL * (-g);
            dBufL[pos] = vL;
            diffL = delL + vL * g;

            const double delR = dBufR[pos];
            const double vR = diffR + delR * (-g);
            dBufR[pos] = vR;
            diffR = delR + vR * g;

            if (++pos >= len)
                pos = 0;
            diffuserWritePos[static_cast<size_t>(d)] = pos;
        }

        // 4. 8-Channel Modulated Gold-Plate Hadamard FDN Tank
        std::array<double, 8> lfoValues {};
        for (int k = 0; k < 4; ++k)
        {
            const double phase = lfoPhases[static_cast<size_t>(k)] * 2.0 * kPi;
            lfoValues[static_cast<size_t>(k * 2)] = std::sin(phase) * lfoExcursion;
            lfoValues[static_cast<size_t>(k * 2 + 1)] = std::cos(phase) * lfoExcursion;
            lfoPhases[static_cast<size_t>(k)] += lfoInc[static_cast<size_t>(k)];
            if (lfoPhases[static_cast<size_t>(k)] >= 1.0)
                lfoPhases[static_cast<size_t>(k)] -= 1.0;
        }

        std::array<double, numFdnLines> lineOut {};
        for (int l = 0; l < numFdnLines; ++l)
        {
            const size_t idx = static_cast<size_t>(l);
            currentFdnDelaySamples[idx] += (targetFdnDelays[idx] - currentFdnDelaySamples[idx]) * delaySmoothCoef;
            const double readDelay = std::max(4.0, currentFdnDelaySamples[idx] + lfoValues[idx]);
            const double rawSample = readCircularLinear(fdnPtrs[idx], fdnBufferSize, fdnWritePos, readDelay);

            // Gentle gold-plate HF damping inside the feedback loop
            fdnDampState[idx] += fdnDampCoef * (rawSample - fdnDampState[idx]);
            lineOut[idx] = (0.72 * fdnDampState[idx] + 0.28 * rawSample) * fdnGains[idx];
        }

        // Fast orthonormal 8x8 Walsh-Hadamard feedback mixing
        std::array<double, numFdnLines> h {};
        h[0] = lineOut[0] + lineOut[1]; h[1] = lineOut[0] - lineOut[1];
        h[2] = lineOut[2] + lineOut[3]; h[3] = lineOut[2] - lineOut[3];
        h[4] = lineOut[4] + lineOut[5]; h[5] = lineOut[4] - lineOut[5];
        h[6] = lineOut[6] + lineOut[7]; h[7] = lineOut[6] - lineOut[7];

        std::array<double, numFdnLines> h2 {};
        h2[0] = h[0] + h[2]; h2[1] = h[1] + h[3]; h2[2] = h[0] - h[2]; h2[3] = h[1] - h[3];
        h2[4] = h[4] + h[6]; h2[5] = h[5] + h[7]; h2[6] = h[4] - h[6]; h2[7] = h[5] - h[7];

        std::array<double, numFdnLines> mixed {};
        mixed[0] = (h2[0] + h2[4]) * kInvSqrt8;
        mixed[1] = (h2[1] + h2[5]) * kInvSqrt8;
        mixed[2] = (h2[2] + h2[6]) * kInvSqrt8;
        mixed[3] = (h2[3] + h2[7]) * kInvSqrt8;
        mixed[4] = (h2[0] - h2[4]) * kInvSqrt8;
        mixed[5] = (h2[1] - h2[5]) * kInvSqrt8;
        mixed[6] = (h2[2] - h2[6]) * kInvSqrt8;
        mixed[7] = (h2[3] - h2[7]) * kInvSqrt8;

        // Stereo-decorrelated injection into all 8 modes
        const std::array<double, numFdnLines> inputInj {
            ( 0.85 * diffL + 0.15 * diffR) * kInvSqrt8,
            ( 0.85 * diffR + 0.15 * diffL) * kInvSqrt8,
            ( 0.70 * diffL - 0.30 * diffR) * kInvSqrt8,
            ( 0.70 * diffR - 0.30 * diffL) * kInvSqrt8,
            (-0.85 * diffL + 0.15 * diffR) * kInvSqrt8,
            (-0.85 * diffR + 0.15 * diffL) * kInvSqrt8,
            ( 0.60 * diffL + 0.40 * diffR) * kInvSqrt8,
            (-0.60 * diffR - 0.40 * diffL) * kInvSqrt8
        };

        for (int l = 0; l < numFdnLines; ++l)
            fdnPtrs[static_cast<size_t>(l)][fdnWritePos] = mixed[static_cast<size_t>(l)] + inputInj[static_cast<size_t>(l)];

        if (++fdnWritePos >= fdnBufferSize)
            fdnWritePos = 0;

        // Orthogonal stereo tank tap readout
        const double lateL = (lineOut[0] + lineOut[2] - lineOut[4] + lineOut[6] + 0.5 * (lineOut[1] - lineOut[5])) * 0.42;
        const double lateR = (lineOut[1] - lineOut[3] + lineOut[5] + lineOut[7] + 0.5 * (lineOut[0] - lineOut[4])) * 0.42;

        double wetL = lateL + earlyL * erMix;
        double wetR = lateR + earlyR * erMix;

        // 5. Wet Low Cut & High Cut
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

        // 6. DeepVerb Sidechain: Wet > 500 Hz ducks Wet <= 500 Hz
        if (sidechainAmt > 0.0001)
        {
            double low500L = 0.0, high500L = 0.0;
            double low500R = 0.0, high500R = 0.0;
            split500Hz[0].process(wetL, low500L, high500L);
            split500Hz[1].process(wetR, low500R, high500R);

            const double detector = 0.5 * (std::abs(high500L) + std::abs(high500R));
            const double envCoef = (detector > scEnvelope) ? scAttackCoef : scReleaseCoef;
            scEnvelope += envCoef * (detector - scEnvelope);

            const double duckGain = 1.0 / (1.0 + sidechainAmt * scEnvelope * 14.0);
            wetL = low500L * duckGain + high500L;
            wetR = low500R * duckGain + high500R;
        }
        else
        {
            scEnvelope *= (1.0 - scReleaseCoef);
        }

        // 7. DeepVerb Low Mono (0-200 Hz -> Mid) + Width above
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

        const double mixedL = drySampleL * dryMix + finalWetL * wetMix;
        const double mixedR = drySampleR * dryMix + finalWetR * wetMix;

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
    diffusionA = diffusionB;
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
