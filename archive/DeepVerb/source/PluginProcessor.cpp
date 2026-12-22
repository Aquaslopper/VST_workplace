#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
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

// EMT 240 staggered low-mid dispersion allpasses (Hz): L1, L2, R1, R2
constexpr std::array<double, 4> kDispersionHz { 320.0, 690.0, 245.0, 530.0 };

// Slow plate modulation frequencies (Hz)
constexpr std::array<double, 4> kLfoRatesHz { 0.29, 0.41, 0.53, 0.67 };

// Loop saturator: exactly linear up to +18 dBFS, then bends towards a +24 dBFS ceiling
constexpr double kLoopLinear = 8.0;
constexpr double kLoopKnee = 8.0;

// §7: bitwise exponent test (safe under /fp:fast): false for NaN, Inf and magnitudes >= 128
inline bool isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000 }) < std::uint64_t { 0x4060000000000000 };
}

inline double saturateLoop(double x) noexcept
{
    if (! isSane(x))
        return 0.0;

    const double magnitude = std::abs(x);
    if (magnitude <= kLoopLinear)
        return x;

    // §7: runaway protection inside the feedback loops only, transparent at normal levels
    return std::copysign(kLoopLinear + kLoopKnee * std::tanh((magnitude - kLoopLinear) / kLoopKnee), x);
}

inline double safetyGuard(double x) noexcept
{
    if (! isSane(x))
        return 0.0;

    // §7: mandatory final +/-2.0 (+6 dBFS) hearing and equipment safety guard
    return juce::jlimit(-2.0, 2.0, x);
}
} // namespace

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

    tankDamping.setType(juce::dsp::FirstOrderTPTFilterType::lowpass);
    wetLowCut.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    wetHighCut.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    for (auto& filter : dispersion)
        filter.setType(juce::dsp::FirstOrderTPTFilterType::allpass);

    // Sine/cosine pairs per rate, each pair staggered by a further quarter cycle
    for (size_t k = 0; k < lfos.size(); ++k)
    {
        const double offset = kPi * (1.0 + 0.5 * static_cast<double>(k / 2 + k % 2));
        lfos[k].initialise([offset](double x) { return std::sin(x + offset); }, 1024);
        lfos[k].setFrequency(kLfoRatesHz[k / 2], true);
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
    for (auto* line : { &preDelayLine, &earlyReflections, &inputDiffusers, &tankDiffusers, &tank })
        line->reset();

    tankDamping.reset();
    wetLowCut.reset();
    wetHighCut.reset();
    duckingSplit.reset();
    lowMonoSplit.reset();
    duckingEnvelope.reset();

    for (auto& filter : dispersion)
        filter.reset();
    for (auto& lfo : lfos)
        lfo.reset();

    snapToTargets = true; // The next block starts at the current parameter values
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    const double rateScale = currentSampleRate / 44100.0;
    glideCoef = 1.0 - std::exp(-1.0 / (0.030 * currentSampleRate));

    const auto specFor = [this, samplesPerBlock](int channels)
    {
        return juce::dsp::ProcessSpec { currentSampleRate,
                                        static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)),
                                        static_cast<juce::uint32>(channels) };
    };
    const auto prepareDelay = [&specFor](Delay& line, int channels, double maxDelay)
    {
        line.setMaximumDelayInSamples(static_cast<int>(std::ceil(maxDelay)) + 16);
        line.prepare(specFor(channels));
    };

    // Capacities cover Room Size 999 plus LFO excursion
    prepareDelay(preDelayLine, maxChannels, maxPreDelaySeconds * currentSampleRate);
    prepareDelay(earlyReflections, maxChannels, 2200.0 * 3.5 * rateScale);
    prepareDelay(inputDiffusers, numInputDiffusers * maxChannels, kBaseInputDiffuserLengths.back() * 2.8 * rateScale);
    prepareDelay(tankDiffusers, numTankDiffusers, kBaseTankDiffuserLengths.back() * 3.2 * rateScale);
    prepareDelay(tank, numFdnLines, kBaseFdnDelays.back() * 8.8 * rateScale);

    tankDamping.prepare(specFor(numFdnLines));
    wetLowCut.prepare(specFor(maxChannels));
    wetHighCut.prepare(specFor(maxChannels));
    duckingSplit.prepare(specFor(maxChannels));
    lowMonoSplit.prepare(specFor(maxChannels));
    duckingEnvelope.prepare(specFor(1));
    duckingSplit.setCutoffFrequency(std::min(500.0, currentSampleRate * 0.45));

    for (size_t k = 0; k < dispersion.size(); ++k)
    {
        dispersion[k].prepare(specFor(1));
        dispersion[k].setCutoffFrequency(std::min(kDispersionHz[k], currentSampleRate * 0.45));
    }
    for (auto& lfo : lfos)
        lfo.prepare(specFor(1));

    for (auto* value : { &dryLevel, &wetLevel, &earlyLevel, &widthAmount, &sidechainAmount, &duckingAmount,
                         &diffusionAmount, &outputGain, &dampingHz, &dampingMix, &lowCutHz, &highCutHz,
                         &lowMonoHz, &lowMonoMix })
        value->reset(currentSampleRate, 0.02);
    for (auto& gain : decayGains)
        gain.reset(currentSampleRate, 0.02);

    resetReverbState();
    prepared = true;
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

void PluginProcessor::updateParameterTargets()
{
    const bool snap = snapToTargets;
    snapToTargets = false;

    const auto setSmoothed = [snap](Smoothed& smoothed, double value)
    {
        if (snap)
            smoothed.setCurrentAndTargetValue(value);
        else
            smoothed.setTargetValue(value);
    };
    const auto setGlide = [snap](Glide& glide, double value)
    {
        glide.target = value;
        if (snap)
            glide.current = value;
    };

    const double rateScale = currentSampleRate / 44100.0;

    // Room Size 1..999: 0.18x (tight small foil) -> 1.0x (~220 studio plate) -> 8.50x (999 monumental space)
    const double roomNorm = (static_cast<double>(roomSizeParam->get()) - 1.0) / 998.0;
    const double sizeScale = 0.18 * std::pow(8.50 / 0.18, roomNorm);
    setGlide(preDelayGlide, static_cast<double>(preDelayParam->get()) * 0.001 * currentSampleRate);
    setGlide(earlyGlide, rateScale * (0.35 + 2.65 * roomNorm));
    setGlide(diffuserGlide, rateScale * (0.45 + 2.05 * roomNorm));
    setGlide(tankDiffuserGlide, rateScale * (0.55 + 2.15 * roomNorm));
    setGlide(tankGlide, rateScale * sizeScale);

    // Decay 1..999: 0.12 s -> ~2.0 s (~280) -> ~240 s near-infinite space tail (999)
    const double decayNorm = (static_cast<double>(decayParam->get()) - 1.0) / 998.0;
    const double rt60 = 0.12 * std::pow(2000.0, decayNorm);
    for (size_t k = 0; k < decayGains.size(); ++k)
        setSmoothed(decayGains[k], std::pow(10.0, -3.0 * kBaseFdnDelays[k] * sizeScale / (44100.0 * rt60)));

    // EMT 240 HF absorption: plate absorbs highs faster on normal decay, opens luminously for 700..999 space tails.
    // The TPT cutoff and blend are mapped so the response equals the plate's one-pole exp(-2*pi*f/fs) damping.
    const double plateDampHz = std::min(6200.0 * std::pow(2.5, decayNorm), 0.42 * currentSampleRate);
    const double pole = std::exp(-2.0 * kPi * plateDampHz / currentSampleRate);
    const double warped = (1.0 - pole) / (1.0 + pole);
    setSmoothed(dampingHz, std::atan(warped) * currentSampleRate / kPi);
    setSmoothed(dampingMix, (0.68 - 0.42 * std::pow(decayNorm, 1.6)) * (1.0 - warped));

    setSmoothed(dryLevel, static_cast<double>(dryParam->get()));
    setSmoothed(wetLevel, static_cast<double>(wetParam->get()));
    setSmoothed(earlyLevel, static_cast<double>(earlyReflParam->get()));
    setSmoothed(widthAmount, static_cast<double>(widthParam->get()));
    setSmoothed(sidechainAmount, static_cast<double>(sidechainParam->get()));
    setSmoothed(duckingAmount, static_cast<double>(scDuckingParam->get()));
    setSmoothed(diffusionAmount, static_cast<double>(diffusionParam->get()));
    setSmoothed(outputGain, std::pow(10.0, static_cast<double>(volParam->get()) / 20.0));

    const double lowMono = static_cast<double>(lowMonoParam->get());
    setSmoothed(lowCutHz, static_cast<double>(lowCutParam->get()));
    setSmoothed(highCutHz, static_cast<double>(highCutParam->get()));
    setSmoothed(lowMonoHz, std::max(15.0, lowMono));
    setSmoothed(lowMonoMix, lowMono <= 0.1 ? 0.0 : std::min(1.0, lowMono / 15.0));

    // BallisticsFilter uses exp(-2*pi/(t*fs)); scale by 2*pi so the knobs stay true time constants
    duckingEnvelope.setAttackTime(2.0 * kPi * static_cast<double>(scAttackParam->get()));
    duckingEnvelope.setReleaseTime(2.0 * kPi * static_cast<double>(scReleaseParam->get()));
}

void PluginProcessor::updateToneFilters()
{
    tankDamping.setCutoffFrequency(std::min(dampingHz.skip(filterUpdateInterval), currentSampleRate * 0.45));
    wetLowCut.setCutoffFrequency(std::min(lowCutHz.skip(filterUpdateInterval), currentSampleRate * 0.45));
    wetHighCut.setCutoffFrequency(std::min(highCutHz.skip(filterUpdateInterval), currentSampleRate * 0.45));
    lowMonoSplit.setCutoffFrequency(std::min(lowMonoHz.skip(filterUpdateInterval), currentSampleRate * 0.45));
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

    if (numSamples <= 0 || ! prepared)
        return;

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(maxChannels, juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()));

    if (numChannels <= 0)
        return;

    updateParameterTargets();

    // Bypassed sections are cleared so they re-enter from silence instead of stale audio
    const auto isActive = [](const Smoothed& amount) { return amount.isSmoothing() || amount.getTargetValue() > 0.0001; };
    const bool useLowCut = lowCutHz.isSmoothing() || lowCutHz.getTargetValue() > 20.5;
    const bool useHighCut = highCutHz.isSmoothing() || highCutHz.getTargetValue() < 19900.0;
    const bool useDucking = isActive(sidechainAmount) && isActive(duckingAmount);
    const bool useLowMono = isActive(lowMonoMix);

    if (! useLowCut)
        wetLowCut.reset();
    if (! useHighCut)
        wetHighCut.reset();
    if (! useDucking)
    {
        duckingSplit.reset();
        duckingEnvelope.reset();
    }
    if (! useLowMono)
        lowMonoSplit.reset();

    const double lfoExcursion = 0.00042 * currentSampleRate;

    const SampleType* inL = mainInput.getReadPointer(0);
    const SampleType* inR = (numChannels > 1) ? mainInput.getReadPointer(1) : inL;
    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        if (i % filterUpdateInterval == 0
            && (i == 0 || dampingHz.isSmoothing() || lowCutHz.isSmoothing() || highCutHz.isSmoothing() || lowMonoHz.isSmoothing()))
            updateToneFilters();

        const double diffusion = diffusionAmount.getNextValue();

        const double hostL = static_cast<double>(inL[i]);
        const double hostR = static_cast<double>(inR[i]);
        const double dryL = isSane(hostL) ? hostL : 0.0;
        const double dryR = isSane(hostR) ? hostR : 0.0;

        // 1. Pre-delay (up to 500 ms, smoothly slewed)
        const double preDelayTime = preDelayGlide.next(glideCoef);
        preDelayLine.pushSample(0, dryL);
        preDelayLine.pushSample(1, dryR);
        const double pdL = preDelayLine.popSample(0, preDelayTime);
        const double pdR = preDelayLine.popSample(1, preDelayTime);

        // 2. Stereo Early Reflections (8 staggered prime taps scaled by Room Size)
        const double earlyScale = earlyGlide.next(glideCoef);
        earlyReflections.pushSample(0, pdL);
        earlyReflections.pushSample(1, pdR);
        double earlyL = 0.0;
        double earlyR = 0.0;
        for (size_t t = 0; t < kErTapGains.size(); ++t)
        {
            const bool advance = (t + 1 == kErTapGains.size());
            earlyL += earlyReflections.popSample(0, kErTapDelaysL[t] * earlyScale, advance) * kErTapGains[t];
            earlyR += earlyReflections.popSample(1, kErTapDelaysR[t] * earlyScale, advance) * kErTapGains[t];
        }

        // 3. 4-Stage Variable-Length Input Allpass Diffusers
        const double diffuserScale = diffuserGlide.next(glideCoef);
        std::array<double, maxChannels> diffused { pdL, pdR };
        for (size_t d = 0; d < kBaseInputDiffuserLengths.size(); ++d)
        {
            const double g = (d < 2 ? 0.74 : 0.62) * diffusion;
            for (size_t side = 0; side < diffused.size(); ++side)
            {
                const int channel = static_cast<int>(d * diffused.size() + side);
                const double delayed = inputDiffusers.popSample(channel, kBaseInputDiffuserLengths[d] * diffuserScale);
                const double v = saturateLoop(diffused[side] - delayed * g);
                inputDiffusers.pushSample(channel, v);
                diffused[side] = delayed + v * g;
            }
        }
        const double diffL = diffused[0];
        const double diffR = diffused[1];

        // 4. Quadrature LFOs for Gold-Plate Shimmer & Mode Breakup
        std::array<double, numFdnLines> lfoValues {};
        for (size_t k = 0; k < lfos.size(); ++k)
            lfoValues[k] = lfos[k].processSample(0.0) * lfoExcursion;

        // 5. 8-Channel Gold-Plate Tank with In-Loop Modulated Decay Diffusion
        const double tankScale = tankGlide.next(glideCoef);
        const double dampMix = dampingMix.getNextValue();
        std::array<double, numFdnLines> lineOut {};
        for (size_t k = 0; k < lineOut.size(); ++k)
        {
            const int channel = static_cast<int>(k);
            const double raw = tank.popSample(channel, kBaseFdnDelays[k] * tankScale + lfoValues[k]);

            // Proportional gold-plate HF damping inside the loop
            const double damped = raw + dampMix * (tankDamping.processSample(channel, raw) - raw);
            lineOut[k] = damped * decayGains[k].getNextValue();
        }

        // In-tank decay diffusion allpasses on 4 of the 8 lines (crucial for audible Diffusion sweep)
        const double tankDiffuserScale = tankDiffuserGlide.next(glideCoef);
        const double tankDiffGain = 0.66 * diffusion;
        for (size_t d = 0; d < kBaseTankDiffuserLengths.size(); ++d)
        {
            const int channel = static_cast<int>(d);
            const double delayed = tankDiffusers.popSample(channel, kBaseTankDiffuserLengths[d] * tankDiffuserScale + lfoValues[d] * 0.6);
            const double v = saturateLoop(lineOut[d * 2] - delayed * tankDiffGain);
            tankDiffusers.pushSample(channel, v);
            lineOut[d * 2] = delayed + v * tankDiffGain;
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
        const double mixBlend = std::min(1.0, diffusion * 1.35);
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

        for (size_t k = 0; k < lineOut.size(); ++k)
        {
            const double feedback = paired[k] + mixBlend * (hadamard[k] - paired[k]);
            tank.pushSample(static_cast<int>(k), saturateLoop(feedback + inputInj[k]));
        }

        // Energy-calibrated orthogonal stereo tank tap readout + EMT 240 pickup dispersion
        double lateL = (lineOut[0] + lineOut[2] - lineOut[4] + lineOut[6] + 0.5 * (lineOut[1] - lineOut[5])) * 0.65;
        double lateR = (lineOut[1] - lineOut[3] + lineOut[5] + lineOut[7] + 0.5 * (lineOut[0] - lineOut[4])) * 0.65;
        lateL = dispersion[1].processSample(0, dispersion[0].processSample(0, lateL));
        lateR = dispersion[3].processSample(0, dispersion[2].processSample(0, lateR));

        const double erMix = earlyLevel.getNextValue();
        double wetL = lateL + earlyL * erMix;
        double wetR = lateR + earlyR * erMix;

        // 6. Wet Low Cut & High Cut
        if (useLowCut)
        {
            wetL = wetLowCut.processSample(0, wetL);
            wetR = wetLowCut.processSample(1, wetR);
        }
        if (useHighCut)
        {
            wetL = wetHighCut.processSample(0, wetL);
            wetR = wetHighCut.processSample(1, wetR);
        }

        // 7. DeepVerb Sidechain: Wet > 500 Hz ducks Wet <= 500 Hz with Attack, Release, Ducking
        const double sidechainSens = sidechainAmount.getNextValue();
        const double duckDepth = duckingAmount.getNextValue();
        if (useDucking)
        {
            double low500L = 0.0, high500L = 0.0;
            double low500R = 0.0, high500R = 0.0;
            duckingSplit.processSample(0, wetL, low500L, high500L);
            duckingSplit.processSample(1, wetR, low500R, high500R);

            const double level = duckingEnvelope.processSample(0, 0.5 * (std::abs(high500L) + std::abs(high500R)));
            const double rawReduction = 1.0 / (1.0 + (1.0 + sidechainSens * 44.0) * level);
            const double duckGain = std::max(0.03, 1.0 - duckDepth * (1.0 - rawReduction));

            wetL = low500L * duckGain + high500L;
            wetR = low500R * duckGain + high500R;
        }

        // 8. DeepVerb Low Mono (0-200 Hz -> Mid) + Width above
        const double lowMonoBlend = lowMonoMix.getNextValue();
        double subL = 0.0, upperL = wetL;
        double subR = 0.0, upperR = wetR;
        if (useLowMono)
        {
            lowMonoSplit.processSample(0, wetL, subL, upperL);
            lowMonoSplit.processSample(1, wetR, subR, upperR);

            const double subMono = 0.5 * (subL + subR);
            subL += (subMono - subL) * lowMonoBlend;
            subR += (subMono - subR) * lowMonoBlend;
        }

        const double upperMid = 0.5 * (upperL + upperR);
        const double upperSide = 0.5 * (upperL - upperR) * widthAmount.getNextValue();
        const double finalWetL = subL + (upperMid + upperSide);
        const double finalWetR = subR + (upperMid - upperSide);

        const double dryMix = dryLevel.getNextValue();
        const double wetMix = wetLevel.getNextValue();
        const double masterVol = outputGain.getNextValue();
        const double mixedL = (dryL * dryMix + finalWetL * wetMix) * masterVol;
        const double mixedR = (dryR * dryMix + finalWetR * wetMix) * masterVol;

        if (numChannels > 1)
        {
            outL[i] = static_cast<SampleType>(safetyGuard(mixedL));
            outR[i] = static_cast<SampleType>(safetyGuard(mixedR));
        }
        else
        {
            outL[i] = static_cast<SampleType>(safetyGuard(0.5 * (mixedL + mixedR)));
        }
    }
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
    if (data == nullptr || sizeInBytes <= 0)
        return;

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
                    if (isSane(static_cast<double>(val)))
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
