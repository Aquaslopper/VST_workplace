#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

struct NereidSettings
{
    double fineCents = 0.0;
    double levelPercent = 80.0;
    double modRatio = 2.01;
    double modIndex = 2.0;
    double cutoffHz = 4200.0;
    double q = 0.71;
    double attackMs = 8.0;
    double decayMs = 450.0;
    double sustainPercent = 65.0;
    double releaseMs = 900.0;
    double tideRateHz = 0.18;
    double tideDepthPercent = 25.0;
    double masterDb = -3.0;
    double widthPercent = 100.0;
};

inline bool nereidFinite(double value) noexcept
{
    return (std::bit_cast<std::uint64_t>(value) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

inline double nereidBounded(double value, double minimum, double maximum, double fallback) noexcept
{
    if (!nereidFinite(value))
        return fallback;
    return std::clamp(value, minimum, maximum);
}

inline NereidSettings nereidSanitiseSettings(NereidSettings value) noexcept
{
    const NereidSettings fallback;
    value.fineCents = nereidBounded(value.fineCents, -100.0, 100.0, fallback.fineCents);
    value.levelPercent = nereidBounded(value.levelPercent, 0.0, 100.0, fallback.levelPercent);
    value.modRatio = nereidBounded(value.modRatio, 0.5, 8.0, fallback.modRatio);
    value.modIndex = nereidBounded(value.modIndex, 0.0, 8.0, fallback.modIndex);
    value.cutoffHz = nereidBounded(value.cutoffHz, 80.0, 16000.0, fallback.cutoffHz);
    value.q = nereidBounded(value.q, 0.71, 1.2, fallback.q);
    value.attackMs = nereidBounded(value.attackMs, 1.0, 5000.0, fallback.attackMs);
    value.decayMs = nereidBounded(value.decayMs, 1.0, 5000.0, fallback.decayMs);
    value.sustainPercent = nereidBounded(value.sustainPercent, 0.0, 100.0, fallback.sustainPercent);
    value.releaseMs = nereidBounded(value.releaseMs, 10.0, 8000.0, fallback.releaseMs);
    value.tideRateHz = nereidBounded(value.tideRateHz, 0.05, 8.0, fallback.tideRateHz);
    value.tideDepthPercent = nereidBounded(value.tideDepthPercent, 0.0, 100.0, fallback.tideDepthPercent);
    value.masterDb = nereidBounded(value.masterDb, -48.0, 0.0, fallback.masterDb);
    value.widthPercent = nereidBounded(value.widthPercent, 0.0, 200.0, fallback.widthPercent);
    return value;
}

inline double nereidDbToGain(double db) noexcept
{
    return juce::Decibels::decibelsToGain(db);
}

template <typename Sample>
struct NereidVoice
{
    static constexpr Sample voiceGain = static_cast<Sample>(0.15);

    bool active = false;
    bool held = false;
    int note = 60;
    std::uint64_t age = 0;
    double velocity = 1.0;
    double sampleRate = 44100.0;
    Sample modulatorSample = 0;
    Sample modulationDepth = 0;
    double lastEnvelopeTarget = 0.0;

    juce::dsp::Oscillator<Sample> carrier;
    juce::dsp::Oscillator<Sample> modulator;
    juce::dsp::StateVariableTPTFilter<Sample> filter;
    juce::ADSR envelope;
    juce::SmoothedValue<double> envelopeSmooth { 0.0 };

    static juce::ADSR::Parameters envelopeParameters(const NereidSettings& settings) noexcept
    {
        return {
            static_cast<float>(settings.attackMs * 0.001),
            static_cast<float>(settings.decayMs * 0.001),
            static_cast<float>(settings.sustainPercent * 0.01),
            static_cast<float>(settings.releaseMs * 0.001)
        };
    }

    void prepare(double newSampleRate, int maximumBlockSize)
    {
        sampleRate = newSampleRate;
        const juce::dsp::ProcessSpec spec {
            newSampleRate,
            static_cast<juce::uint32>(std::max(1, maximumBlockSize)),
            1
        };

        // JUCE's oscillator adds its input to the waveform. Feeding the
        // modulator through this waveform function gives true phase FM while
        // retaining JUCE's phase accumulator and frequency smoothing.
        carrier.initialise([this](Sample phase)
        {
            return std::sin(phase + modulatorSample * modulationDepth);
        });
        modulator.initialise([](Sample phase) { return std::sin(phase); });
        carrier.prepare(spec);
        modulator.prepare(spec);

        filter.prepare(spec);
        filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        filter.setCutoffFrequency(static_cast<Sample>(1000.0));
        filter.setResonance(static_cast<Sample>(0.7071067811865476));
        envelope.setSampleRate(newSampleRate);
        envelopeSmooth.reset(newSampleRate, 0.005);
        reset();
    }

    void reset() noexcept
    {
        active = false;
        held = false;
        note = 60;
        age = 0;
        velocity = 1.0;
        modulatorSample = 0;
        modulationDepth = 0;
        lastEnvelopeTarget = 0.0;
        carrier.reset();
        modulator.reset();
        filter.reset();
        envelope.reset();
        envelopeSmooth.setCurrentAndTargetValue(0.0);
    }

    void start(int newNote, double newVelocity, double baseFrequency,
               const NereidSettings& settings) noexcept
    {
        note = juce::jlimit(0, 127, newNote);
        velocity = nereidBounded(newVelocity, 0.0, 1.0, 1.0);
        active = true;
        held = true;
        age = 0;

        envelope.reset();
        envelope.setParameters(envelopeParameters(settings));
        envelope.noteOn();

        const double fineMultiplier = std::exp2(settings.fineCents / 1200.0);
        const double carrierFrequency = boundedFrequency(baseFrequency * fineMultiplier);
        const double modulatorFrequency = boundedFrequency(carrierFrequency * settings.modRatio);
        carrier.setFrequency(static_cast<Sample>(carrierFrequency), true);
        modulator.setFrequency(static_cast<Sample>(modulatorFrequency), true);
        filter.setCutoffFrequency(static_cast<Sample>(boundedCutoff(settings.cutoffHz)));
        filter.setResonance(static_cast<Sample>(settings.q));
        modulationDepth = 0;
        modulatorSample = 0;
    }

    void noteOff() noexcept
    {
        held = false;
        envelope.noteOff();
    }

    void update(double baseFrequency, const NereidSettings& settings) noexcept
    {
        if (!active)
            return;

        envelope.setParameters(envelopeParameters(settings));
        const double fineMultiplier = std::exp2(settings.fineCents / 1200.0);
        const double carrierFrequency = boundedFrequency(baseFrequency * fineMultiplier);
        carrier.setFrequency(static_cast<Sample>(carrierFrequency));
        modulator.setFrequency(static_cast<Sample>(boundedFrequency(carrierFrequency * settings.modRatio)));
        filter.setCutoffFrequency(static_cast<Sample>(boundedCutoff(settings.cutoffHz)));
        filter.setResonance(static_cast<Sample>(settings.q));
    }

    Sample render(Sample baseIndex, Sample tide, Sample depth, Sample level) noexcept
    {
        if (!active)
            return 0;

        ++age;
        modulatorSample = modulator.processSample(Sample {});
        Sample nextDepth = baseIndex * (Sample { 1 } + depth * tide);
        if (!(nextDepth >= Sample { 0 }))
            nextDepth = 0;
        else if (nextDepth > Sample { 8 })
            nextDepth = 8;
        modulationDepth = nextDepth;

        Sample sample = carrier.processSample(Sample {});
        sample = filter.processSample(0, sample);
        if (!(sample >= Sample { -2 } && sample <= Sample { 2 }))
        {
            reset();
            return 0;
        }

        const auto rawEnvelope = static_cast<double>(envelope.getNextSample());
        if (rawEnvelope != lastEnvelopeTarget)
        {
            envelopeSmooth.setTargetValue(rawEnvelope);
            lastEnvelopeTarget = rawEnvelope;
        }
        const auto envelopeValue = envelopeSmooth.getNextValue();
        if (!envelope.isActive() && std::abs(envelopeValue) < 1.0e-5)
        {
            active = false;
            held = false;
            return 0;
        }

        sample *= static_cast<Sample>(envelopeValue * velocity * level * voiceGain);
        if (!(sample >= Sample { -100 } && sample <= Sample { 100 }))
        {
            reset();
            return 0;
        }
        return sample;
    }

private:
    double boundedFrequency(double frequency) const noexcept
    {
        const double maximum = sampleRate * 0.45;
        if (!nereidFinite(frequency) || frequency < 1.0)
            return 1.0;
        return std::min(frequency, maximum);
    }

    double boundedCutoff(double cutoff) const noexcept
    {
        if (!nereidFinite(cutoff))
            return 1000.0;
        return std::clamp(cutoff, 20.0, sampleRate * 0.45);
    }
};

template <typename Sample>
struct NereidEngine
{
    static constexpr int maxVoices = 8;
    static constexpr std::uint64_t controlInterval = 64;

    std::array<NereidVoice<Sample>, maxVoices> voices {};
    std::array<double, 128> noteFrequencies {};
    std::array<std::array<double, 2>, 128> panGains {};
    juce::dsp::Oscillator<Sample> tideOscillator;
    std::array<juce::dsp::StateVariableTPTFilter<Sample>, 2> dcBlockers;

    juce::SmoothedValue<double> fineSmooth { 0.0 };
    juce::SmoothedValue<double> levelSmooth { 80.0 };
    juce::SmoothedValue<double> ratioSmooth { 2.01 };
    juce::SmoothedValue<double> indexSmooth { 2.0 };
    juce::SmoothedValue<double> cutoffSmooth { 4200.0 };
    juce::SmoothedValue<double> qSmooth { 0.71 };
    juce::SmoothedValue<double> attackSmooth { 8.0 };
    juce::SmoothedValue<double> decaySmooth { 450.0 };
    juce::SmoothedValue<double> sustainSmooth { 65.0 };
    juce::SmoothedValue<double> releaseSmooth { 900.0 };
    juce::SmoothedValue<double> tideRateSmooth { 0.18 };
    juce::SmoothedValue<double> tideDepthSmooth { 25.0 };
    juce::SmoothedValue<double> masterGainSmooth { 0.707945784 };
    juce::SmoothedValue<double> widthSmooth { 100.0 };

    NereidSettings currentSettings {};
    NereidSettings controlSettings {};
    double sampleRate = 44100.0;
    std::uint64_t sampleClock = 0;
    bool prepared = false;

    void prepare(double newSampleRate, int maximumBlockSize, const NereidSettings& settings)
    {
        sampleRate = nereidFinite(newSampleRate) && newSampleRate >= 8000.0 && newSampleRate <= 192000.0
                         ? newSampleRate
                         : 44100.0;
        currentSettings = nereidSanitiseSettings(settings);
        prepared = false;

        const juce::dsp::ProcessSpec spec {
            sampleRate,
            static_cast<juce::uint32>(std::max(1, maximumBlockSize)),
            1
        };
        for (auto& voice : voices)
            voice.prepare(sampleRate, maximumBlockSize);

        tideOscillator.initialise([](Sample phase) { return std::sin(phase); });
        tideOscillator.prepare(spec);
        for (auto& blocker : dcBlockers)
        {
            blocker.prepare(spec);
            blocker.setType(juce::dsp::StateVariableTPTFilterType::highpass);
            blocker.setCutoffFrequency(static_cast<Sample>(10.0));
            blocker.setResonance(static_cast<Sample>(0.7071067811865476));
        }

        for (int note = 0; note < 128; ++note)
        {
            noteFrequencies[static_cast<std::size_t>(note)] = 440.0 * std::exp2((note - 69) / 12.0);
            int panStep = (note - 60) % 5;
            if (panStep < 0)
                panStep += 5;
            if (panStep > 2)
                panStep -= 5;
            const double pan = 0.25 * panStep;
            const double angle = (pan + 1.0) * juce::MathConstants<double>::pi * 0.25;
            panGains[static_cast<std::size_t>(note)] = { std::cos(angle), std::sin(angle) };
        }

        prepared = true;
        reset(currentSettings);
    }

    void release() noexcept
    {
        prepared = false;
    }

    void reset(const NereidSettings& settings) noexcept
    {
        currentSettings = nereidSanitiseSettings(settings);
        if (!prepared)
            return;

        for (auto& voice : voices)
            voice.reset();
        tideOscillator.reset();
        tideOscillator.setFrequency(static_cast<Sample>(currentSettings.tideRateHz), true);
        for (auto& blocker : dcBlockers)
            blocker.reset();
        sampleClock = 0;
        resetSmoothers(currentSettings);
        controlSettings = currentSettings;
    }

    void setTargets(const NereidSettings& settings) noexcept
    {
        currentSettings = nereidSanitiseSettings(settings);
        fineSmooth.setTargetValue(currentSettings.fineCents);
        levelSmooth.setTargetValue(currentSettings.levelPercent);
        ratioSmooth.setTargetValue(currentSettings.modRatio);
        indexSmooth.setTargetValue(currentSettings.modIndex);
        cutoffSmooth.setTargetValue(currentSettings.cutoffHz);
        qSmooth.setTargetValue(currentSettings.q);
        attackSmooth.setTargetValue(currentSettings.attackMs);
        decaySmooth.setTargetValue(currentSettings.decayMs);
        sustainSmooth.setTargetValue(currentSettings.sustainPercent);
        releaseSmooth.setTargetValue(currentSettings.releaseMs);
        tideRateSmooth.setTargetValue(currentSettings.tideRateHz);
        tideDepthSmooth.setTargetValue(currentSettings.tideDepthPercent);
        masterGainSmooth.setTargetValue(nereidDbToGain(currentSettings.masterDb));
        widthSmooth.setTargetValue(currentSettings.widthPercent);
    }

    void process(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi,
                 const NereidSettings& settings) noexcept
    {
        if (!prepared || buffer.getNumSamples() == 0 || buffer.getNumChannels() == 0)
            return;

        setTargets(settings);
        const int numSamples = buffer.getNumSamples();
        int position = 0;
        for (const auto event : midi)
        {
            const int eventPosition = juce::jlimit(position, numSamples, event.samplePosition);
            renderRange(buffer, position, eventPosition);
            handleMidi(event);
            position = eventPosition;
        }
        renderRange(buffer, position, numSamples);
    }

private:
    void resetSmoothers(const NereidSettings& settings) noexcept
    {
        fineSmooth.reset(sampleRate, 0.02);
        levelSmooth.reset(sampleRate, 0.02);
        ratioSmooth.reset(sampleRate, 0.02);
        indexSmooth.reset(sampleRate, 0.02);
        cutoffSmooth.reset(sampleRate, 0.02);
        qSmooth.reset(sampleRate, 0.02);
        attackSmooth.reset(sampleRate, 0.02);
        decaySmooth.reset(sampleRate, 0.02);
        sustainSmooth.reset(sampleRate, 0.02);
        releaseSmooth.reset(sampleRate, 0.02);
        tideRateSmooth.reset(sampleRate, 0.02);
        tideDepthSmooth.reset(sampleRate, 0.02);
        masterGainSmooth.reset(sampleRate, 0.02);
        widthSmooth.reset(sampleRate, 0.02);

        fineSmooth.setCurrentAndTargetValue(settings.fineCents);
        levelSmooth.setCurrentAndTargetValue(settings.levelPercent);
        ratioSmooth.setCurrentAndTargetValue(settings.modRatio);
        indexSmooth.setCurrentAndTargetValue(settings.modIndex);
        cutoffSmooth.setCurrentAndTargetValue(settings.cutoffHz);
        qSmooth.setCurrentAndTargetValue(settings.q);
        attackSmooth.setCurrentAndTargetValue(settings.attackMs);
        decaySmooth.setCurrentAndTargetValue(settings.decayMs);
        sustainSmooth.setCurrentAndTargetValue(settings.sustainPercent);
        releaseSmooth.setCurrentAndTargetValue(settings.releaseMs);
        tideRateSmooth.setCurrentAndTargetValue(settings.tideRateHz);
        tideDepthSmooth.setCurrentAndTargetValue(settings.tideDepthPercent);
        masterGainSmooth.setCurrentAndTargetValue(nereidDbToGain(settings.masterDb));
        widthSmooth.setCurrentAndTargetValue(settings.widthPercent);
    }

    void updateControls() noexcept
    {
        controlSettings.fineCents = fineSmooth.getCurrentValue();
        controlSettings.levelPercent = levelSmooth.getCurrentValue();
        controlSettings.modRatio = ratioSmooth.getCurrentValue();
        controlSettings.modIndex = indexSmooth.getCurrentValue();
        controlSettings.cutoffHz = cutoffSmooth.getCurrentValue();
        controlSettings.q = qSmooth.getCurrentValue();
        controlSettings.attackMs = attackSmooth.getCurrentValue();
        controlSettings.decayMs = decaySmooth.getCurrentValue();
        controlSettings.sustainPercent = sustainSmooth.getCurrentValue();
        controlSettings.releaseMs = releaseSmooth.getCurrentValue();
        controlSettings.tideRateHz = tideRateSmooth.getCurrentValue();
        controlSettings.tideDepthPercent = tideDepthSmooth.getCurrentValue();
        controlSettings.masterDb = currentSettings.masterDb;
        controlSettings.widthPercent = widthSmooth.getCurrentValue();

        tideOscillator.setFrequency(static_cast<Sample>(controlSettings.tideRateHz));
        for (auto& voice : voices)
            voice.update(noteFrequencies[static_cast<std::size_t>(voice.note)], controlSettings);
    }

    void handleMidi(const juce::MidiMessageMetadata& event) noexcept
    {
        if (event.numBytes < 2 || event.data == nullptr)
            return;

        const auto status = event.data[0];
        const auto type = status & 0xf0;
        if (type == 0x90 && event.numBytes >= 3)
        {
            const int note = event.data[1];
            const int velocity = event.data[2];
            if (velocity == 0)
                releaseNote(note);
            else
                startVoice(note, velocity / 127.0);
        }
        else if (type == 0x80 && event.numBytes >= 3)
        {
            releaseNote(event.data[1]);
        }
        else if (type == 0xb0 && event.numBytes >= 3)
        {
            const int controller = event.data[1];
            if (controller == 120 || controller == 123)
                releaseAll();
        }
    }

    void startVoice(int note, double velocity) noexcept
    {
        note = juce::jlimit(0, 127, note);
        int selected = -1;
        for (int i = 0; i < maxVoices; ++i)
        {
            if (!voices[static_cast<std::size_t>(i)].active)
            {
                selected = i;
                break;
            }
        }
        if (selected < 0)
        {
            selected = 0;
            for (int i = 1; i < maxVoices; ++i)
                if (voices[static_cast<std::size_t>(i)].age
                    > voices[static_cast<std::size_t>(selected)].age)
                    selected = i;
        }
        voices[static_cast<std::size_t>(selected)].start(
            note, velocity, noteFrequencies[static_cast<std::size_t>(note)], controlSettings);
    }

    void releaseNote(int note) noexcept
    {
        for (auto& voice : voices)
            if (voice.active && voice.held && voice.note == note)
                voice.noteOff();
    }

    void releaseAll() noexcept
    {
        for (auto& voice : voices)
            if (voice.active && voice.held)
                voice.noteOff();
    }

    template <typename BufferSample>
    static BufferSample guard(BufferSample value) noexcept
    {
        if (!(value >= BufferSample { -100 } && value <= BufferSample { 100 }))
            return 0;
        return std::clamp(value, BufferSample { -2 }, BufferSample { 2 });
    }

    void renderRange(juce::AudioBuffer<Sample>& buffer, int start, int end) noexcept
    {
        const int channels = std::min(2, buffer.getNumChannels());
        if (channels == 0)
            return;

        for (int i = start; i < end; ++i)
        {
            if (sampleClock % controlInterval == 0)
                updateControls();

            (void) fineSmooth.getNextValue();
            const auto level = static_cast<Sample>(levelSmooth.getNextValue() * 0.01);
            (void) ratioSmooth.getNextValue();
            const auto baseIndex = static_cast<Sample>(indexSmooth.getNextValue());
            (void) cutoffSmooth.getNextValue();
            (void) qSmooth.getNextValue();
            (void) attackSmooth.getNextValue();
            (void) decaySmooth.getNextValue();
            (void) sustainSmooth.getNextValue();
            (void) releaseSmooth.getNextValue();
            (void) tideRateSmooth.getNextValue();
            const auto depth = static_cast<Sample>(tideDepthSmooth.getNextValue() * 0.01);
            const auto master = masterGainSmooth.getNextValue();
            const auto width = widthSmooth.getNextValue();
            const auto tide = tideOscillator.processSample(Sample {});

            Sample left = 0;
            Sample right = 0;
            for (auto& voice : voices)
            {
                if (!voice.active)
                    continue;
                const auto sample = voice.render(baseIndex, tide, depth, level);
                const auto& pan = panGains[static_cast<std::size_t>(voice.note)];
                left += sample * static_cast<Sample>(pan[0]);
                right += sample * static_cast<Sample>(pan[1]);
            }

            if (!(left >= Sample { -2 } && left <= Sample { 2 }))
            {
                left = 0;
                dcBlockers[0].reset();
            }
            if (!(right >= Sample { -2 } && right <= Sample { 2 }))
            {
                right = 0;
                dcBlockers[1].reset();
            }

            Sample outputLeft = left;
            Sample outputRight = right;
            if (channels == 1 || width <= 0.0)
            {
                const auto mono = static_cast<Sample>((left + right) * Sample { 0.5 });
                outputLeft = mono;
                outputRight = mono;
            }
            else if (width != 100.0)
            {
                const auto safeWidth = nereidBounded(width, 0.0, 200.0, 100.0);
                const auto sideGain = static_cast<Sample>(2.0 * safeWidth / (100.0 + safeWidth));
                const auto mid = static_cast<Sample>((left + right) * Sample { 0.5 });
                const auto side = static_cast<Sample>((left - right) * Sample { 0.5 } * sideGain);
                outputLeft = mid + side;
                outputRight = mid - side;
            }

            outputLeft = static_cast<Sample>(outputLeft * master);
            outputRight = static_cast<Sample>(outputRight * master);
            if (!(outputLeft >= Sample { -2 } && outputLeft <= Sample { 2 }))
            {
                outputLeft = 0;
                dcBlockers[0].reset();
            }
            if (channels == 2 && !(outputRight >= Sample { -2 } && outputRight <= Sample { 2 }))
            {
                outputRight = 0;
                dcBlockers[1].reset();
            }

            outputLeft = dcBlockers[0].processSample(0, outputLeft);
            if (channels == 2)
                outputRight = dcBlockers[1].processSample(0, outputRight);

            if (!(outputLeft >= Sample { -2 } && outputLeft <= Sample { 2 }))
            {
                dcBlockers[0].reset();
                outputLeft = 0;
            }
            if (channels == 2 && !(outputRight >= Sample { -2 } && outputRight <= Sample { 2 }))
            {
                dcBlockers[1].reset();
                outputRight = 0;
            }

            buffer.setSample(0, i, guard(outputLeft));
            if (channels == 2)
                buffer.setSample(1, i, guard(outputRight));
            ++sampleClock;
        }
    }
};

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.1; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    enum Param
    {
        fine,
        level,
        ratio,
        index,
        cutoff,
        q,
        attack,
        decay,
        sustain,
        release,
        tideRate,
        tideDepth,
        master,
        width,
        paramCount
    };

    std::array<juce::AudioParameterFloat*, paramCount> parameters {};
    NereidEngine<float> floatEngine;
    NereidEngine<double> doubleEngine;

    NereidSettings snapshot() const noexcept;
    template <typename Sample>
    void processInternal(juce::AudioBuffer<Sample>&, juce::MidiBuffer&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
