// Reelism — a tape / lo-fi character plugin.
//
// Signal path (per channel): input -> [transport: wow + flutter pitch wobble]
// -> [Drive: symmetric tape saturation] -> [Tone: HF rolloff lowpass]
// -> [Hiss: tape noise] -> dry/wet mix -> Output gain -> safety clamp.
//
// The transport is a feedforward modulated delay line (no feedback), so the
// loop-energy / in-loop DC-blocker rules do not apply; every channel still ends
// in the mandatory per-sample [-2, 2] guard.
#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <bit>
#include <cmath>
#include <juce_dsp/juce_dsp.h>

namespace
{
// IEEE-754 quiet-NaN / Inf test without relying on isnan/isinf (Release uses
// /fp:fast, where those can be unreliable). True iff the value is finite.
bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

constexpr double kTwoPi = 6.28318530717958647692;
} // namespace

// ---------------------------------------------------------------------------
// Engine: all per-channel DSP state and the sample loop. Pre-allocated in
// prepare(); processBlock() performs zero heap allocation and takes no locks.
// ---------------------------------------------------------------------------
struct ReelismEngine
{
    // Fixed LFO rates [Hz] (DESIGN: classic tape wobble; not exposed as knobs).
    static constexpr double wowRate = 0.6;
    static constexpr double flutterRate = 6.5;
    // Peak pitch deviation at 100% knob, as a fraction (wow ~0.3%, flutter ~0.15%).
    static constexpr double wowMaxDev = 0.003;
    static constexpr double flutterMaxDev = 0.0015;
    // Tape saturation pre-gain range: 1 (linear) .. 4 at 100% Drive.
    static constexpr float driveMaxGain = 4.0f;
    // Tape hiss peak amplitude at 100% Hiss (~ -46 dBFS).
    static constexpr float hissMax = 0.005f;
    // Smoother time constant [s] (DESIGN).
    static constexpr double rampSeconds = 0.03;

    struct Channel
    {
        using Line = juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear>;
        Line transport;   // modulated read position (wow + flutter)
        Line dry;         // fixed base delay for latency alignment
        juce::dsp::StateVariableTPTFilter<float> tone;
        uint32_t noiseSeed = 0;
        double phaseWow = 0.0, phaseFlutter = 0.0;
        int maxTransport = 2;
        int basePos = 2;

        void prepare(double sampleRate, int base, int maxT)
        {
            basePos = base;
            maxTransport = maxT;
            transport.setMaximumDelayInSamples(maxTransport);
            dry.setMaximumDelayInSamples(basePos + 4);
            transport.prepare({ sampleRate, 1, 1 });
            dry.prepare({ sampleRate, 1, 1 });
            tone.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
            tone.setResonance(0.70710678f);
            tone.prepare({ sampleRate, 1, 1 });
            reset();
        }

        void reset() noexcept
        {
            transport.reset();
            dry.reset();
            tone.reset();
            phaseWow = 0.0;
            phaseFlutter = 0.0;
        }

        // Read `delay` samples back from a delay line; sanitise the result.
        float readDelay(Line& line, int delay, int maxDelay) noexcept
        {
            const auto safe = juce::jlimit(1.0f, static_cast<float>(maxDelay - 1),
                                           static_cast<float>(delay));
            const float s = line.popSample(0, safe, true);
            return finiteValue(s) && s >= -100.0f && s <= 100.0f ? s : 0.0f;
        }
    };

    Channel ch[2];
    juce::SmoothedValue<double> wowS, flutterS, driveS, toneS, hissS, mixS, outputS;
    double sampleRate = 44100.0;
    int basePos = 2;
    int maxTransport = 2;

    // Cached parameter pointers (address is stable for the processor lifetime).
    // getValue() is called once per block; per-sample smoothing is handled by
    // the SmoothedValue objects below.
    juce::AudioProcessorParameter* pWow = nullptr;
    juce::AudioProcessorParameter* pFlutter = nullptr;
    juce::AudioProcessorParameter* pDrive = nullptr;
    juce::AudioProcessorParameter* pTone = nullptr;
    juce::AudioProcessorParameter* pHiss = nullptr;
    juce::AudioProcessorParameter* pMix = nullptr;
    juce::AudioProcessorParameter* pOutput = nullptr;

    void cache(juce::AudioProcessor& proc)
    {
        for (auto* p : proc.getParameters())
        {
            auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
            if (pid == nullptr)
                continue;
            const auto& id = pid->paramID;
            if (id == "wow") pWow = p;
            else if (id == "flutter") pFlutter = p;
            else if (id == "drive") pDrive = p;
            else if (id == "tone") pTone = p;
            else if (id == "hiss") pHiss = p;
            else if (id == "mix") pMix = p;
            else if (id == "output") pOutput = p;
        }
    }

    void prepare(juce::AudioProcessor& proc, double sr)
    {
        sampleRate = sr > 0 && finiteValue(sr) ? sr : 44100.0;

        // Base delay must exceed the largest possible modulation swing so the
        // modulated read position always stays strictly positive.
        const double wowAmp = wowMaxDev * sampleRate / (kTwoPi * wowRate);
        const double flAmp = flutterMaxDev * sampleRate / (kTwoPi * flutterRate);
        const double maxMod = wowAmp + 1.5 * flAmp;   // flutter adds a 2nd harmonic
        basePos = static_cast<int>(std::ceil(maxMod * 1.3)) + 8;
        maxTransport = basePos + static_cast<int>(std::ceil(maxMod)) + 16;

        ch[0].prepare(sampleRate, basePos, maxTransport);
        ch[1].prepare(sampleRate, basePos, maxTransport);
        ch[0].noiseSeed = 0x9e3779b9u;
        ch[1].noiseSeed = 0x85ebca6bu;
        ch[1].phaseWow = 2.2;        // decorrelate the two channels
        ch[1].phaseFlutter = 1.1;

        cache(proc);
        const auto init = [&](juce::SmoothedValue<double>& s, juce::AudioProcessorParameter* p)
        {
            s.reset(sampleRate, rampSeconds);
            s.setCurrentAndTargetValue(p ? static_cast<double>(p->getValue()) : 0.0);
        };
        init(wowS, pWow);
        init(flutterS, pFlutter);
        init(driveS, pDrive);
        init(toneS, pTone);
        init(hissS, pHiss);
        init(mixS, pMix);
        init(outputS, pOutput);
    }

    void resetParams() noexcept
    {
        ch[0].reset();
        ch[1].reset();
    }

    // Symmetric tape saturator. Exact linear at 0% Drive (branch, not arithmetic).
    static inline float saturate(float x, float drive) noexcept
    {
        if (drive <= 0.0f)
            return x;
        const float g = 1.0f + drive * (driveMaxGain - 1.0f);
        const float y = std::tanh(x * g) / g;   // unity slope at 0, soft ceiling ~1/g
        return finiteValue(y) ? y : 0.0f;
    }

    // Deterministic, allocation-free uniform noise in [-1, 1] (xorshift32).
    static inline float noise(uint32_t& seed) noexcept
    {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return static_cast<float>(static_cast<int32_t>(seed >> 8)) * (1.0f / 8388607.0f);
    }

    template <typename T>
    void render(juce::AudioBuffer<T>& audio, int frames, int channels)
    {
        wowS.setTargetValue(pWow ? static_cast<double>(pWow->getValue()) : 0.0);
        flutterS.setTargetValue(pFlutter ? static_cast<double>(pFlutter->getValue()) : 0.0);
        driveS.setTargetValue(pDrive ? static_cast<double>(pDrive->getValue()) : 0.0);
        toneS.setTargetValue(pTone ? static_cast<double>(pTone->getValue()) : 0.0);
        hissS.setTargetValue(pHiss ? static_cast<double>(pHiss->getValue()) : 0.0);
        mixS.setTargetValue(pMix ? static_cast<double>(pMix->getValue()) : 0.0);
        outputS.setTargetValue(pOutput ? static_cast<double>(pOutput->getValue()) : 0.0);

        const float nyq = 0.45f * static_cast<float>(sampleRate);
        const double dtWow = kTwoPi * wowRate / sampleRate;
        const double dtFl = kTwoPi * flutterRate / sampleRate;
        const double wowAmp = wowMaxDev * sampleRate / (kTwoPi * wowRate);
        const double flAmp = flutterMaxDev * sampleRate / (kTwoPi * flutterRate);

        for (int n = 0; n < frames; ++n)
        {
            const float wowAmt = static_cast<float>(wowS.getNextValue()) * 0.01f;
            const float flAmt = static_cast<float>(flutterS.getNextValue()) * 0.01f;
            const float drive = static_cast<float>(driveS.getNextValue()) * 0.01f;
            const float hissAmt = static_cast<float>(hissS.getNextValue()) * 0.01f;
            const float mix = static_cast<float>(mixS.getNextValue()) * 0.01f;
            const float outGain = static_cast<float>(
                juce::Decibels::decibelsToGain(outputS.getNextValue(), -100.0));
            const float toneHz = juce::jlimit(20.0f, nyq, static_cast<float>(toneS.getNextValue()));

            for (int c = 0; c < channels; ++c)
            {
                auto& chn = ch[c];

                // LFO phase advances by absolute sample count (block-invariant).
                chn.phaseWow += dtWow;
                if (chn.phaseWow >= kTwoPi) chn.phaseWow -= kTwoPi;
                chn.phaseFlutter += dtFl;
                if (chn.phaseFlutter >= kTwoPi) chn.phaseFlutter -= kTwoPi;

                const double mod = wowAmp * wowAmt * std::sin(chn.phaseWow)
                    + flAmp * flAmt * (std::sin(chn.phaseFlutter)
                                       + 0.5 * std::sin(2.0 * chn.phaseFlutter));
                int readPos = basePos + static_cast<int>(std::llround(mod));
                if (readPos < 1) readPos = 1;
                else if (readPos > maxTransport - 1) readPos = maxTransport - 1;

                const T inT = audio.getSample(c, n);
                const float xin = finiteValue(static_cast<double>(inT)) ? static_cast<float>(inT) : 0.0f;

                chn.transport.pushSample(0, xin);
                chn.dry.pushSample(0, xin);
                const float wetIn = chn.readDelay(chn.transport, readPos, maxTransport);
                const float dry = chn.readDelay(chn.dry, basePos, basePos + 4);

                const float sat = saturate(wetIn, drive);

                chn.tone.setCutoffFrequency(toneHz);
                float wet = chn.tone.processSample(0, sat);
                if (!finiteValue(wet) || wet < -100.0f || wet > 100.0f)
                {
                    chn.tone.reset();
                    wet = 0.0f;
                }

                wet += hissAmt * hissMax * noise(chn.noiseSeed);

                // Linear dry/wet crossfade (DESIGN: law recorded in the design note).
                float out = dry * (1.0f - mix) + wet * mix;
                out *= outGain;

                if (out > 2.0f) out = 2.0f;
                else if (out < -2.0f) out = -2.0f;
                else if (!finiteValue(out)) out = 0.0f;

                audio.setSample(c, n, static_cast<T>(out));
            }
        }
    }
};

// ---------------------------------------------------------------------------
// Parameter layout. Plain parameter groups (no APVTS), so the shared
// BasePluginEditor auto-renders them as hardware columns.
// ---------------------------------------------------------------------------
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;
    using PFF = juce::AudioParameterFloat;
    using PID = juce::ParameterID;

    auto group = std::make_unique<Group>("motion", "Motion", " ");
    group->addChild(std::make_unique<PFF>(PID("wow", 1), "Wow",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 18.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    group->addChild(std::make_unique<PFF>(PID("flutter", 1), "Flutter",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 12.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("tape", "Tape", " ");
    group->addChild(std::make_unique<PFF>(PID("drive", 1), "Drive",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    {
        // Tone: true logarithmic taper between 2 kHz and 18 kHz.
        const float lo = 2000.0f, hi = 18000.0f;
        const auto fromNormalized = [lo, hi](float, float, float normalized) {
            return lo * std::pow(hi / lo, normalized);
        };
        const auto toNormalized = [lo, hi](float, float, float value) {
            return std::log(juce::jlimit(lo, hi, value) / lo) / std::log(hi / lo);
        };
        auto range = juce::NormalisableRange<float>(lo, hi, fromNormalized, toNormalized);
        auto attrs = juce::AudioParameterFloatAttributes()
            .withLabel("Hz")
            .withStringFromValueFunction([lo, hi](float v, int)
            {
                const float f = juce::jlimit(lo, hi, v);
                return f >= 1000.0f ? juce::String(f / 1000.0, 2) + " kHz"
                                    : juce::String(f, 0) + " Hz";
            })
            .withValueFromStringFunction([lo, hi](const juce::String& s)
            {
                const float f = s.getFloatValue();
                return juce::jlimit(lo, hi, s.containsIgnoreCase("k") ? f * 1000.0f : f);
            });
        group->addChild(std::make_unique<PFF>(PID("tone", 1), "Tone",
            std::move(range), 12000.0f, attrs));
    }
    group->addChild(std::make_unique<PFF>(PID("hiss", 1), "Hiss",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("output", "Output", " ");
    group->addChild(std::make_unique<PFF>(PID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    group->addChild(std::make_unique<PFF>(PID("output", 1), "Output",
        juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));
    addParameterGroup(std::move(group));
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
    // A short, bounded transport delay; report it so the host can compensate.
    return engine ? static_cast<double>(engine->basePos) / getSampleRate() : 0.0;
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

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    engine = std::make_unique<ReelismEngine>();
    engine->prepare(*this, sampleRate);
    setLatencySamples(engine->basePos);
}

void PluginProcessor::releaseResources()
{
    engine.reset();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto main = layouts.getMainOutputChannelSet();
    if (layouts.getMainInputChannelSet() != main)
        return false;
    if (main != juce::AudioChannelSet::stereo() && main != juce::AudioChannelSet::mono())
        return false;
    return true;
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio)
{
    juce::ScopedNoDenormals noDenormals;

    auto* inBus = getBus(true, 0);
    auto* outBus = getBus(false, 0);
    if (!engine || !inBus || !outBus || !inBus->isEnabled() || !outBus->isEnabled())
    {
        audio.clear();
        return;
    }

    const int frames = audio.getNumSamples();
    if (frames <= 0)
        return;

    const auto main = getBusBuffer(audio, false, 0);
    const int numCh = main.getNumChannels();
    const int channels = juce::jmin(2, numCh);
    for (int c = 2; c < numCh; ++c)
        audio.clear(c, 0, frames);

    engine->render(audio, frames, channels);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
{
    render(audio);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& audio, juce::MidiBuffer&)
{
    render(audio);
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
    auto xml = std::make_unique<juce::XmlElement>("reelism");
    for (auto* p : getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml->setAttribute(pid->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (!xml || !xml->hasTagName("reelism"))
        return;
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (pid == nullptr || !xml->hasAttribute(pid->paramID))
            continue;
        const double v = xml->getDoubleAttribute(pid->paramID);
        if (finiteValue(v))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, v)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
