#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kPi = 3.14159265358979323846;

inline double sanitizeSample(double v) noexcept
{
    return (v >= -100.0 && v <= 100.0) ? v : 0.0;
}

inline double polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0)
        return 0.0;
    if (t < dt)
    {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt)
    {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}

inline double renderMorphedOsc(double phase, double dt, double morph) noexcept
{
    const double sine = std::sin(kTwoPi * phase);
    const double tri = 1.0 - 4.0 * std::abs(phase - 0.5);
    double saw = 2.0 * phase - 1.0;
    saw -= polyBlep(phase, dt);

    if (morph < 0.5)
    {
        const double t = morph * 2.0;
        return sine * (1.0 - t) + tri * t;
    }
    const double t = (morph - 0.5) * 2.0;
    return tri * (1.0 - t) + saw * t;
}

inline juce::String formatPercent(float v, int)
{
    return juce::String(juce::roundToInt(v)) + " %";
}

inline juce::String formatFreq(float v, int)
{
    if (v >= 1000.0f)
        return juce::String(v / 1000.0f, 2) + " kHz";
    return juce::String(juce::roundToInt(v)) + " Hz";
}

inline juce::String formatTimeMs(float v, int)
{
    if (v >= 1000.0f)
        return juce::String(v / 1000.0f, 2) + " s";
    return juce::String(juce::roundToInt(v)) + " ms";
}

inline juce::String formatDb(float v, int)
{
    return juce::String(v, 1) + " dB";
}

inline juce::String formatQ(float v, int)
{
    return juce::String(v, 2) + " Q";
}

inline juce::NormalisableRange<float> makeLogRange(float minVal, float maxVal)
{
    juce::NormalisableRange<float> r(minVal, maxVal, 0.0f);
    r.setSkewForCentre(std::sqrt(minVal * maxVal));
    return r;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto voiceGroup = std::make_unique<juce::AudioProcessorParameterGroup>("voice", "Voice", "|");
    morphParam = new juce::AudioParameterFloat(
        juce::ParameterID("morph", 1), "Morph",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 35.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    shimmerParam = new juce::AudioParameterFloat(
        juce::ParameterID("shimmer", 1), "Shimmer",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 40.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    detuneParam = new juce::AudioParameterFloat(
        juce::ParameterID("detune", 1), "Detune",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 22.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    airParam = new juce::AudioParameterFloat(
        juce::ParameterID("air", 1), "Air",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 18.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    voiceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(morphParam));
    voiceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(shimmerParam));
    voiceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(detuneParam));
    voiceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(airParam));
    addParameterGroup(std::move(voiceGroup));

    auto filterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("filter", "Filter", "|");
    cutoffParam = new juce::AudioParameterFloat(
        juce::ParameterID("cutoff", 1), "Cutoff",
        makeLogRange(20.0f, 18000.0f), 3800.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatFreq));
    juce::NormalisableRange<float> resoRange(0.71f, 8.0f, 0.01f);
    resoRange.setSkewForCentre(2.0f);
    resoParam = new juce::AudioParameterFloat(
        juce::ParameterID("reso", 1), "Reso",
        resoRange, 1.25f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatQ));
    envAmtParam = new juce::AudioParameterFloat(
        juce::ParameterID("envAmt", 1), "Env Amt",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 45.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    filterGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(cutoffParam));
    filterGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(resoParam));
    filterGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(envAmtParam));
    addParameterGroup(std::move(filterGroup));

    auto envGroup = std::make_unique<juce::AudioProcessorParameterGroup>("envelope", "Envelope", "|");
    attackParam = new juce::AudioParameterFloat(
        juce::ParameterID("attack", 1), "Attack",
        makeLogRange(1.0f, 3000.0f), 65.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatTimeMs));
    decayParam = new juce::AudioParameterFloat(
        juce::ParameterID("decay", 1), "Decay",
        makeLogRange(10.0f, 4000.0f), 420.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatTimeMs));
    sustainParam = new juce::AudioParameterFloat(
        juce::ParameterID("sustain", 1), "Sustain",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 68.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    releaseParam = new juce::AudioParameterFloat(
        juce::ParameterID("release", 1), "Release",
        makeLogRange(15.0f, 6000.0f), 950.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatTimeMs));
    envGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(attackParam));
    envGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(decayParam));
    envGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(sustainParam));
    envGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(releaseParam));
    addParameterGroup(std::move(envGroup));

    auto spaceGroup = std::make_unique<juce::AudioProcessorParameterGroup>("spaceGroup", "Space", "|");
    motionParam = new juce::AudioParameterFloat(
        juce::ParameterID("motion", 1), "Motion",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 30.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    spaceParam = new juce::AudioParameterFloat(
        juce::ParameterID("space", 1), "Space",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 38.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    driveParam = new juce::AudioParameterFloat(
        juce::ParameterID("drive", 1), "Drive",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 12.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatPercent));
    levelParam = new juce::AudioParameterFloat(
        juce::ParameterID("level", 1), "Level",
        juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), -6.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(formatDb));
    spaceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(motionParam));
    spaceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(spaceParam));
    spaceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(driveParam));
    spaceGroup->addChild(std::unique_ptr<juce::AudioParameterFloat>(levelParam));
    addParameterGroup(std::move(spaceGroup));

    resetDspState();
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::resetDspState() noexcept
{
    for (auto& v : voices)
        v.reset();

    pitchBendSemis = 0.0;
    sustainPedalDown = false;
    lfoPhase = 0.0;
    delayWritePos = 0;
    delayDampL = 0.0;
    delayDampR = 0.0;
    std::fill(delayBufL.begin(), delayBufL.end(), 0.0);
    std::fill(delayBufR.begin(), delayBufR.end(), 0.0);
    delayDcL.reset();
    delayDcR.reset();
    outDcL.reset();
    outDcR.reset();
}

void PluginProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = (sampleRate >= 8000.0 && sampleRate <= 384000.0) ? sampleRate : 44100.0;
    const size_t maxDelaySamples = static_cast<size_t>(std::ceil(currentSampleRate * (kMaxDelayMs * 0.001))) + 8;
    delayBufL.assign(maxDelaySamples, 0.0);
    delayBufR.assign(maxDelaySamples, 0.0);
    delayDcL.prepare(currentSampleRate);
    delayDcR.prepare(currentSampleRate);
    outDcL.prepare(currentSampleRate);
    outDcR.prepare(currentSampleRate);
    resetDspState();
}

void PluginProcessor::releaseResources()
{
    resetDspState();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet().isDisabled();
}

double PluginProcessor::nextNoise() noexcept
{
    // xorshift32: fast, deterministic, allocation-free, no rand()
    uint32_t x = rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState = x;
    return static_cast<double>(static_cast<int32_t>(x)) * (1.0 / 2147483648.0);
}

PluginProcessor::BlockParams PluginProcessor::readParams() const noexcept
{
    BlockParams p;
    p.morph = std::clamp(static_cast<double>(morphParam->get()) * 0.01, 0.0, 1.0);
    p.shimmer = std::clamp(static_cast<double>(shimmerParam->get()) * 0.01, 0.0, 1.0);
    p.detune = std::clamp(static_cast<double>(detuneParam->get()) * 0.01, 0.0, 1.0);
    p.air = std::clamp(static_cast<double>(airParam->get()) * 0.01, 0.0, 1.0);
    p.cutoffHz = std::clamp(static_cast<double>(cutoffParam->get()), 20.0, 18000.0);
    p.resoQ = std::clamp(static_cast<double>(resoParam->get()), 0.71, 8.0);
    p.envAmt = std::clamp(static_cast<double>(envAmtParam->get()) * 0.01, 0.0, 1.0);
    p.attackMs = std::clamp(static_cast<double>(attackParam->get()), 1.0, 3000.0);
    p.decayMs = std::clamp(static_cast<double>(decayParam->get()), 10.0, 4000.0);
    p.sustain = std::clamp(static_cast<double>(sustainParam->get()) * 0.01, 0.0, 1.0);
    p.releaseMs = std::clamp(static_cast<double>(releaseParam->get()), 15.0, 6000.0);
    p.motion = std::clamp(static_cast<double>(motionParam->get()) * 0.01, 0.0, 1.0);
    p.space = std::clamp(static_cast<double>(spaceParam->get()) * 0.01, 0.0, 1.0);
    p.drive = std::clamp(static_cast<double>(driveParam->get()) * 0.01, 0.0, 1.0);
    p.levelDb = std::clamp(static_cast<double>(levelParam->get()), -24.0, 6.0);
    return p;
}

void PluginProcessor::noteOn(int midiNote, float velocity) noexcept
{
    int chosen = -1;

    // 1) Reuse an idle voice
    for (int i = 0; i < kNumVoices; ++i)
    {
        if (!voices[static_cast<size_t>(i)].active)
        {
            chosen = i;
            break;
        }
    }

    // 2) Otherwise steal the quietest/oldest releasing voice, or oldest voice
    if (chosen < 0)
    {
        uint64_t oldestAge = UINT64_MAX;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const auto& v = voices[static_cast<size_t>(i)];
            if (v.envStage == EnvStage::Release && v.age < oldestAge)
            {
                oldestAge = v.age;
                chosen = i;
            }
        }
    }
    if (chosen < 0)
    {
        uint64_t oldestAge = UINT64_MAX;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const auto& v = voices[static_cast<size_t>(i)];
            if (v.age < oldestAge)
            {
                oldestAge = v.age;
                chosen = i;
            }
        }
    }

    auto& v = voices[static_cast<size_t>(chosen)];
    v.active = true;
    v.held = true;
    v.sustained = false;
    v.midiNote = std::clamp(midiNote, 0, 127);
    v.age = ++noteCounter;
    v.baseFreq = 440.0 * std::pow(2.0, (static_cast<double>(v.midiNote) - 69.0) / 12.0);
    v.velocity = std::clamp(static_cast<double>(velocity), 0.05, 1.0);

    // Subtle keyboard-spread stereo panning
    const double pan = std::clamp((static_cast<double>(v.midiNote) - 60.0) / 48.0, -0.55, 0.55);
    const double angle = (pan + 1.0) * 0.25 * kPi;
    v.panL = std::cos(angle);
    v.panR = std::sin(angle);

    v.phaseA = 0.0;
    v.phaseB = 0.25;
    v.phaseShimmer = 0.0;
    v.airEnv = 1.0;
    v.envStage = EnvStage::Attack;
}

void PluginProcessor::noteOff(int midiNote) noexcept
{
    for (auto& v : voices)
    {
        if (v.active && v.midiNote == midiNote && v.held)
        {
            v.held = false;
            if (sustainPedalDown)
            {
                v.sustained = true;
            }
            else
            {
                v.envStage = EnvStage::Release;
                v.releaseStart = v.envValue;
            }
        }
    }
}

void PluginProcessor::allNotesOff() noexcept
{
    sustainPedalDown = false;
    for (auto& v : voices)
    {
        if (v.active)
        {
            v.held = false;
            v.sustained = false;
            v.envStage = EnvStage::Release;
            v.releaseStart = v.envValue;
        }
    }
}

void PluginProcessor::handleMidiMessage(const juce::MidiMessage& msg) noexcept
{
    if (msg.isNoteOn())
    {
        noteOn(msg.getNoteNumber(), msg.getFloatVelocity());
    }
    else if (msg.isNoteOff())
    {
        noteOff(msg.getNoteNumber());
    }
    else if (msg.isPitchWheel())
    {
        pitchBendSemis = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0 * 2.0;
    }
    else if (msg.isController())
    {
        const int cc = msg.getControllerNumber();
        const int val = msg.getControllerValue();
        if (cc == 64)
        {
            const bool down = val >= 64;
            if (sustainPedalDown && !down)
            {
                for (auto& v : voices)
                {
                    if (v.active && v.sustained)
                    {
                        v.sustained = false;
                        v.envStage = EnvStage::Release;
                        v.releaseStart = v.envValue;
                    }
                }
            }
            sustainPedalDown = down;
        }
        else if (cc == 120 || cc == 123)
        {
            allNotesOff();
        }
    }
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        allNotesOff();
    }
}

template <typename SampleType>
void PluginProcessor::processBuffer(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const auto* outBus = getBus(false, 0);
    if (outBus == nullptr || !outBus->isEnabled())
    {
        buffer.clear();
        return;
    }

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    if (numSamples <= 0 || numChannels <= 0)
        return;

    buffer.clear();

    const BlockParams p = readParams();
    const double sr = (currentSampleRate >= 8000.0) ? currentSampleRate : 44100.0;
    const double nyquistLimit = sr * 0.45;
    const double invSr = 1.0 / sr;

    const double attackStep = 1.0 / std::max(1.0, p.attackMs * 0.001 * sr);
    const double decayCoeff = std::exp(-1.0 / std::max(1.0, p.decayMs * 0.001 * sr));
    const double releaseCoeff = std::exp(-1.0 / std::max(1.0, p.releaseMs * 0.001 * sr));
    const double airDecayCoeff = std::exp(-1.0 / std::max(1.0, 0.045 * sr));

    const double detuneRatio = std::pow(2.0, (p.detune * 18.0) / 1200.0);
    const double shimmerRatio = 2.0 + p.shimmer * 0.756; // 2.0 (octave) up to ~2.756 (glass harmonic)
    const double driveGain = 1.0 + p.drive * 2.5;
    const double driveComp = 1.0 / std::sqrt(driveGain);
    const double levelGain = std::pow(10.0, p.levelDb / 20.0);
    const double k = 1.0 / p.resoQ;

    const size_t delaySize = delayBufL.size();
    const double delaySamplesL = std::clamp(sr * 0.215, 1.0, static_cast<double>(delaySize > 4 ? delaySize - 3 : 1));
    const double delaySamplesR = std::clamp(sr * 0.318, 1.0, static_cast<double>(delaySize > 4 ? delaySize - 3 : 1));
    const double feedback = p.space * 0.68; // strictly < 0.72
    const double wetMix = p.space * 0.55;
    const double lfoInc = (0.35 + p.motion * 1.45) * invSr;
    const double bendRatio = std::pow(2.0, pitchBendSemis / 12.0);
    const double dampCoeff = 0.28; // LPF damping inside halo feedback loop

    auto midiIt = midiMessages.cbegin();
    const auto midiEnd = midiMessages.cend();

    SampleType* outL = buffer.getWritePointer(0);
    SampleType* outR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

    for (int s = 0; s < numSamples; ++s)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= s)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        const double lfo = std::sin(kTwoPi * lfoPhase);
        lfoPhase += lfoInc;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;

        const double lfoPitch = 1.0 + lfo * p.motion * 0.0045;
        const double lfoCutoff = 1.0 + lfo * p.motion * 0.18;

        double mixL = 0.0;
        double mixR = 0.0;

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            // Advance ADSR envelope
            switch (v.envStage)
            {
                case EnvStage::Attack:
                    v.envValue += attackStep;
                    if (v.envValue >= 1.0)
                    {
                        v.envValue = 1.0;
                        v.envStage = EnvStage::Decay;
                    }
                    break;
                case EnvStage::Decay:
                    v.envValue = p.sustain + (v.envValue - p.sustain) * decayCoeff;
                    if (std::abs(v.envValue - p.sustain) < 1.0e-4)
                    {
                        v.envValue = p.sustain;
                        v.envStage = EnvStage::Sustain;
                    }
                    break;
                case EnvStage::Sustain:
                    v.envValue = p.sustain;
                    break;
                case EnvStage::Release:
                    v.envValue *= releaseCoeff;
                    if (v.envValue < 1.0e-5)
                    {
                        v.reset();
                        continue;
                    }
                    break;
                case EnvStage::Idle:
                default:
                    v.reset();
                    continue;
            }

            const double baseFreq = std::clamp(v.baseFreq * bendRatio * lfoPitch, 20.0, nyquistLimit);
            const double freqA = std::clamp(baseFreq * detuneRatio, 20.0, nyquistLimit);
            const double freqB = std::clamp(baseFreq / detuneRatio, 20.0, nyquistLimit);
            const double freqS = std::clamp(baseFreq * shimmerRatio, 20.0, nyquistLimit);

            const double dtA = freqA * invSr;
            const double dtB = freqB * invSr;
            const double dtS = freqS * invSr;

            const double oscA = renderMorphedOsc(v.phaseA, dtA, p.morph);
            const double oscB = renderMorphedOsc(v.phaseB, dtB, p.morph);
            const double shimmerOsc = std::sin(kTwoPi * v.phaseShimmer) * (p.shimmer * 0.42);

            v.phaseA += dtA;
            if (v.phaseA >= 1.0)
                v.phaseA -= 1.0;
            v.phaseB += dtB;
            if (v.phaseB >= 1.0)
                v.phaseB -= 1.0;
            v.phaseShimmer += dtS;
            if (v.phaseShimmer >= 1.0)
                v.phaseShimmer -= 1.0;

            // Band-limited bow/mallet air transient
            v.airFilter = v.airFilter * 0.72 + nextNoise() * 0.28;
            const double airSig = v.airFilter * v.airEnv * p.air * 0.35;
            v.airEnv *= airDecayCoeff;

            const double dryVoiceL = (oscA * 0.6 + oscB * 0.4 + shimmerOsc + airSig) * v.panL;
            const double dryVoiceR = (oscB * 0.6 + oscA * 0.4 + shimmerOsc + airSig) * v.panR;

            const double envMod = 1.0 + p.envAmt * v.envValue * 2.5;
            const double cutoff = std::clamp(p.cutoffHz * envMod * lfoCutoff, 20.0, nyquistLimit);
            const double g = std::tan(kPi * cutoff * invSr);

            const double voiceGain = v.envValue * v.velocity * 0.24;
            mixL += v.filterL.processLP(dryVoiceL, g, k) * voiceGain;
            mixR += v.filterR.processLP(dryVoiceR, g, k) * voiceGain;
        }

        // Gentle musical drive (explicit control, gain-compensated)
        if (p.drive > 0.001)
        {
            mixL = std::tanh(mixL * driveGain) * driveComp;
            mixR = std::tanh(mixR * driveGain) * driveComp;
        }

        // Stereo sympathetic halo delay with in-loop DC blocker, damping LPF, and soft clipper
        if (delaySize > 4)
        {
            auto readLinear = [delaySize](const std::vector<double>& buf, size_t writePos, double delaySamples) noexcept -> double
            {
                double readPos = static_cast<double>(writePos) - delaySamples;
                while (readPos < 0.0)
                    readPos += static_cast<double>(delaySize);
                const size_t i0 = static_cast<size_t>(readPos) % delaySize;
                const size_t i1 = (i0 + 1) % delaySize;
                const double frac = readPos - std::floor(readPos);
                const double s0 = sanitizeSample(buf[i0]);
                const double s1 = sanitizeSample(buf[i1]);
                return s0 * (1.0 - frac) + s1 * frac;
            };

            const double delL = readLinear(delayBufL, delayWritePos, delaySamplesL);
            const double delR = readLinear(delayBufR, delayWritePos, delaySamplesR);

            delayDampL += (delL - delayDampL) * dampCoeff;
            delayDampR += (delR - delayDampR) * dampCoeff;

            const double fbL = delayDcL.process(std::tanh(delayDampR * feedback));
            const double fbR = delayDcR.process(std::tanh(delayDampL * feedback));

            delayBufL[delayWritePos] = std::clamp(sanitizeSample(mixL + fbL), -2.0, 2.0);
            delayBufR[delayWritePos] = std::clamp(sanitizeSample(mixR + fbR), -2.0, 2.0);
            delayWritePos = (delayWritePos + 1) % delaySize;

            mixL += delL * wetMix;
            mixR += delR * wetMix;
        }

        // Final DC blocker, level trim, and mandatory [-2.0, 2.0] hard safety clamp
        double finalL = outDcL.process(mixL) * levelGain;
        double finalR = outDcR.process(mixR) * levelGain;
        finalL = std::clamp(sanitizeSample(finalL), -2.0, 2.0);
        finalR = std::clamp(sanitizeSample(finalR), -2.0, 2.0);

        if (outR != nullptr)
        {
            outL[s] = static_cast<SampleType>(finalL);
            outR[s] = static_cast<SampleType>(finalR);
        }
        else
        {
            outL[s] = static_cast<SampleType>((finalL + finalR) * 0.5);
        }
    }

    // Drain any MIDI events timestamped past the end of the block
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processBuffer(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    processBuffer(buffer, midiMessages);
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

const juce::String PluginProcessor::getName() const
{
    return "Glassline";
}

bool PluginProcessor::acceptsMidi() const
{
    return true;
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
    return 6.0;
}

int PluginProcessor::getNumPrograms()
{
    return 1;
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram(int /*index*/)
{
}

const juce::String PluginProcessor::getProgramName(int /*index*/)
{
    return "Default";
}

void PluginProcessor::changeProgramName(int /*index*/, const juce::String& /*newName*/)
{
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("GlasslineState");
    for (auto* param : getParameters())
    {
        if (auto* ranged = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(ranged->paramID, static_cast<double>(ranged->getValue()));
    }
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("GlasslineState"))
        return;

    for (auto* param : getParameters())
    {
        if (auto* ranged = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
        {
            if (xml->hasAttribute(ranged->paramID))
            {
                const float norm = static_cast<float>(xml->getDoubleAttribute(ranged->paramID, static_cast<double>(ranged->getValue())));
                ranged->setValueNotifyingHost(std::clamp(norm, 0.0f, 1.0f));
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
