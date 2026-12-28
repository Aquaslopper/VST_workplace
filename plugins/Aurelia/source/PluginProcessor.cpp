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
constexpr int maxVoices = 8;
constexpr int tableSize = 2048;
constexpr int tableBands = 13;
constexpr int tableShapes = 4;
constexpr int maxHarmonic = 1 << (tableBands - 1);
constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double butterworthQ = 0.707106781186547524400844362104849039;
constexpr double voiceGain = 1.0 / static_cast<double>(maxVoices);

bool finiteValue(double value) noexcept
{
    return (std::bit_cast<std::uint64_t>(value) & 0x7ff0000000000000ULL)
           != 0x7ff0000000000000ULL;
}

double clampFinite(double value, double low, double high, double fallback) noexcept
{
    return finiteValue(value) ? juce::jlimit(low, high, value) : fallback;
}

double gainFromDb(double db) noexcept
{
    if (db == 0.0)
        return 1.0;

    const double gain = juce::Decibels::decibelsToGain(db);
    return finiteValue(gain) ? juce::jlimit(0.0, 2.0, gain) : 1.0;
}

float numberFromText(const juce::String& text) noexcept
{
    return text.trim().getFloatValue();
}

float frequencyFromText(const juce::String& text) noexcept
{
    auto value = text.trim().toLowerCase();
    if (value.endsWith("khz"))
        return value.substring(0, value.length() - 3).trim().getFloatValue() * 1000.0f;
    if (value.endsWith("hz"))
        return value.substring(0, value.length() - 2).trim().getFloatValue();
    return numberFromText(value);
}

float timeFromText(const juce::String& text) noexcept
{
    auto value = text.trim().toLowerCase();
    if (value.endsWith("ms"))
        return value.substring(0, value.length() - 2).trim().getFloatValue();
    if (value.endsWith("s"))
        return value.substring(0, value.length() - 1).trim().getFloatValue() * 1000.0f;
    return numberFromText(value);
}

float scaledFromText(const juce::String& text, const char* suffix) noexcept
{
    auto value = text.trim().toLowerCase();
    const auto suffixLength = static_cast<int>(std::char_traits<char>::length(suffix));
    if (suffixLength > 0 && value.endsWith(suffix))
        value = value.substring(0, value.length() - suffixLength).trim();
    return numberFromText(value);
}

juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(juce::roundToInt(value)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return scaledFromText(text, "%");
        });
}

juce::AudioParameterFloatAttributes frequencyAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction([](float value, int)
        {
            return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " kHz"
                                    : juce::String(value, 0) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return frequencyFromText(text);
        });
}

juce::AudioParameterFloatAttributes smallFrequencyAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(value, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return frequencyFromText(text);
        });
}

juce::AudioParameterFloatAttributes timeAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("ms")
        .withStringFromValueFunction([](float value, int)
        {
            return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " s"
                                    : juce::String(value, 0) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return timeFromText(text);
        });
}

juce::AudioParameterFloatAttributes dbAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("dB")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(value, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return scaledFromText(text, "db");
        });
}

juce::AudioParameterFloatAttributes centsAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("cents")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(value, 1) + " cents";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return scaledFromText(text, "cents");
        });
}

juce::AudioParameterFloatAttributes qAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withLabel("Q")
        .withStringFromValueFunction([](float value, int)
        {
            return juce::String(value, 3);
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return numberFromText(text);
        });
}

juce::NormalisableRange<float> skewedRange(float low, float high, float centre) noexcept
{
    juce::NormalisableRange<float> range(low, high);
    range.setSkewForCentre(centre);
    return range;
}

class AureliaWavetableBank
{
public:
    AureliaWavetableBank()
    {
        constexpr double sinQuarter[4] { 0.0, 1.0, 0.0, -1.0 };
        constexpr double cosQuarter[4] { 1.0, 0.0, -1.0, 0.0 };

        for (int sample = 0; sample < tableSize; ++sample)
        {
            const double angle = 2.0 * pi * static_cast<double>(sample) / static_cast<double>(tableSize);
            const double sine = std::sin(angle);
            const double cosine = std::cos(angle);
            double sn = 0.0;
            double cn = 1.0;
            double saw = 0.0;
            double square = 0.0;
            double triangle = 0.0;
            double pulse = 0.0;
            int band = 0;

            for (int harmonic = 1; harmonic <= maxHarmonic; ++harmonic)
            {
                const double nextSn = sn * cosine + cn * sine;
                cn = cn * cosine - sn * sine;
                sn = nextSn;
                const double n = static_cast<double>(harmonic);

                saw += -2.0 / pi * sn / n;
                if ((harmonic & 1) != 0)
                {
                    square += 4.0 / pi * sn / n;
                    triangle += 8.0 / (pi * pi) * (((harmonic & 3) == 1) ? 1.0 : -1.0)
                                * sn / (n * n);
                }
                pulse += 2.0 / (pi * n) * (sinQuarter[harmonic & 3] * cn
                                           + (1.0 - cosQuarter[harmonic & 3]) * sn);

                if ((harmonic & (harmonic - 1)) == 0 && band < tableBands)
                {
                    const auto b = static_cast<std::size_t>(band++);
                    const auto i = static_cast<std::size_t>(sample);
                    table[0][b][i] = static_cast<float>(saw);
                    table[1][b][i] = static_cast<float>(square);
                    table[2][b][i] = static_cast<float>(triangle);
                    table[3][b][i] = static_cast<float>(pulse);
                }
            }
        }

        for (auto& shape : table)
            for (auto& band : shape)
                band[tableSize] = band[0];
    }

    double sample(int shape, int band, double phase) const noexcept
    {
        shape = juce::jlimit(0, 4, shape);
        if (shape == 0)
            return std::sin(phase);

        band = juce::jlimit(0, tableBands - 1, band);
        const auto& values = table[static_cast<std::size_t>(shape - 1)][static_cast<std::size_t>(band)];
        const double position = (phase + pi) * (static_cast<double>(tableSize) / (2.0 * pi));
        int index = static_cast<int>(position);
        index = juce::jlimit(0, tableSize - 1, index);
        const double fraction = juce::jlimit(0.0, 1.0, position - static_cast<double>(index));
        return static_cast<double>(values[static_cast<std::size_t>(index)])
               + fraction * static_cast<double>(values[static_cast<std::size_t>(index) + 1]
                                                - values[static_cast<std::size_t>(index)]);
    }

    int bandFor(double sampleRate, double frequency) const noexcept
    {
        const double allowed = std::min(sampleRate * 0.45, 18000.0) / juce::jmax(1.0, frequency);
        int band = 0;
        while (band < tableBands - 1 && (1u << (band + 1)) <= allowed)
            ++band;
        return band;
    }

private:
    std::array<std::array<std::array<float, tableSize + 1>, tableBands>, tableShapes> table {};
};

const AureliaWavetableBank& aureliaTables()
{
    static const AureliaWavetableBank bank;
    return bank;
}

} // namespace

struct PluginProcessor::Impl
{
    struct BlockParameters
    {
        int waveA = 1;
        int octaveA = 0;
        int waveB = 3;
        int octaveB = 0;
        int lfoWave = 0;
        double tuneA = 0.0;
        double tuneB = 0.0;
        double mix = 50.0;
        double detune = 7.0;
        double drive = 0.0;
        double width = 100.0;
        double cutoff = 4000.0;
        double resonance = butterworthQ;
        double filterEnv = 0.0;
        double attackMs = 10.0;
        double decayMs = 300.0;
        double sustain = 0.7;
        double releaseMs = 500.0;
        double lfoRate = 2.0;
        double lfoPitch = 0.0;
        double lfoCutoff = 0.0;
        double glideMs = 0.0;
        double volumeDb = 0.0;
    };

    struct OscillatorState
    {
        Impl* owner = nullptr;
        int slot = 0;
        juce::dsp::Oscillator<double> source;
        int wave = 1;
        int previousWave = 1;
        int band = 0;
        int previousBand = 0;
        juce::SmoothedValue<double> waveFade { 1.0 };
        juce::SmoothedValue<double> bandFade { 1.0 };

        void initialise(Impl* ownerRef, int slotIndex);
    };

    struct Voice
    {
        bool active = false;
        bool held = false;
        bool sustained = false;
        bool retiring = false;
        bool pending = false;
        bool glideActive = false;
        int note = -1;
        int channel = 0;
        int pendingNote = -1;
        int pendingChannel = 0;
        int retireCountdown = 0;
        float velocity = 0.0f;
        float pendingVelocity = 0.0f;
        std::uint64_t age = 0;
        std::uint64_t pendingAge = 0;
        double pendingFromA = 0.0;
        double pendingFromB = 0.0;
        double pendingGlideMs = 0.0;
        juce::ADSR adsr;
        juce::dsp::Gain<double> gain;
        juce::dsp::StateVariableTPTFilter<double> filter;
        OscillatorState oscA;
        OscillatorState oscB;
        juce::SmoothedValue<double> frequencyA { 261.63 };
        juce::SmoothedValue<double> frequencyB { 261.63 };
        double lastCutoff = -1.0;
        double lastQ = -1.0;
    };

    explicit Impl(PluginProcessor& processorRef);

    PluginProcessor& processor;
    const AureliaWavetableBank* tables = nullptr;
    std::array<Voice, maxVoices> voices {};
    juce::dsp::Oscillator<double> lfo;
    int lfoWave = 0;
    double sampleRate = 44100.0;
    bool prepared = false;
    double lfoValue = 0.0;
    double lfoCoefficient = 0.0;
    double pitchBend = 0.0;
    double pitchBendTarget = 0.0;
    double pitchBendCoefficient = 0.0;
    int fadeSamples = 1;
    int lastChannelCount = 0;
    std::uint64_t ageCounter = 0;
    std::array<bool, 16> sustainDown {};
    std::array<int, 16> lastNote {};
    std::array<double, 16> lastBaseA {};
    std::array<double, 16> lastBaseB {};

    juce::SmoothedValue<double> mixSmooth { 0.5 };
    juce::SmoothedValue<double> detuneSmooth { 7.0 };
    juce::SmoothedValue<double> driveSmooth { 0.0 };
    juce::SmoothedValue<double> widthSmooth { 100.0 };
    juce::SmoothedValue<double> cutoffSmooth { 4000.0 };
    juce::SmoothedValue<double> resonanceSmooth { butterworthQ };
    juce::SmoothedValue<double> filterEnvSmooth { 0.0 };
    juce::SmoothedValue<double> lfoPitchSmooth { 0.0 };
    juce::SmoothedValue<double> lfoCutoffSmooth { 0.0 };
    juce::SmoothedValue<double> glideSmooth { 0.0 };
    juce::SmoothedValue<double> volumeGain { 1.0 };
    std::array<juce::dsp::StateVariableTPTFilter<double>, 2> dcBlockers;

    BlockParameters readParameters() const noexcept;
    double noteFrequency(int note, int octave, double tune) const noexcept;
    double safeCutoff(double frequency) const noexcept;
    double safeFrequency(double frequency) const noexcept;
    juce::ADSR::Parameters envelopeParameters(const BlockParameters& parameters) const noexcept;
    double lfoSample(double phase) const noexcept;
    double renderOscillator(OscillatorState& oscillator, double phase) const noexcept;

    void prepare(double rate, int samplesPerBlock);
    void reset();
    void resetVoice(Voice& voice, const BlockParameters& parameters);
    void updateBlock(const BlockParameters& parameters);
    void setWave(OscillatorState& oscillator, int wave);
    void setBand(OscillatorState& oscillator, double frequency);
    void updateFrequency(Voice& voice, const BlockParameters& parameters);
    void updateEnvelope(Voice& voice, const BlockParameters& parameters);

    void handleMidi(const juce::MidiMessageMetadata& event, const BlockParameters& parameters);
    void noteOn(int note, float velocity, int channel, const BlockParameters& parameters);
    void noteOff(int note, int channel);
    void allNotesOff(int channel);
    void releaseSustained(int channel);
    void startVoice(Voice& voice, int note, float velocity, int channel,
                    const BlockParameters& parameters, double fromA, double fromB, double glideMs);
    void retireVoice(Voice& voice, int note, float velocity, int channel,
                     double fromA, double fromB, double glideMs);

    template <typename SampleType>
    void render(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);
};

void PluginProcessor::Impl::OscillatorState::initialise(Impl* ownerRef, int slotIndex)
{
    owner = ownerRef;
    slot = slotIndex;
    source.initialise([this](double phase) { return owner->renderOscillator(*this, phase); });
}

PluginProcessor::Impl::Impl(PluginProcessor& processorRef)
    : processor(processorRef), tables(&aureliaTables())
{
    lastNote.fill(-1);
    lastBaseA.fill(261.63);
    lastBaseB.fill(261.63);
    for (std::size_t i = 0; i < voices.size(); ++i)
    {
        voices[i].oscA.initialise(this, static_cast<int>(i * 2));
        voices[i].oscB.initialise(this, static_cast<int>(i * 2 + 1));
    }
    lfo.initialise([this](double phase) { return lfoSample(phase); });
}

PluginProcessor::Impl::BlockParameters PluginProcessor::Impl::readParameters() const noexcept
{
    BlockParameters p;
    p.waveA = processor.readChoice(oscAWave);
    p.octaveA = processor.readChoice(oscAOctave) - 2;
    p.waveB = processor.readChoice(oscBWave);
    p.octaveB = processor.readChoice(oscBOctave) - 2;
    p.lfoWave = processor.readChoice(PluginProcessor::lfoWave);
    p.tuneA = processor.readFloat(oscATune);
    p.tuneB = processor.readFloat(oscBTune);
    p.mix = clampFinite(processor.readFloat(oscMix), 0.0, 100.0, 50.0);
    p.detune = clampFinite(processor.readFloat(detune), 0.0, 50.0, 7.0);
    p.drive = clampFinite(processor.readFloat(drive), 0.0, 100.0, 0.0);
    p.width = clampFinite(processor.readFloat(width), 0.0, 200.0, 100.0);
    p.cutoff = clampFinite(processor.readFloat(filterCutoff), 20.0, 18000.0, 4000.0);
    p.resonance = clampFinite(processor.readFloat(filterResonance), butterworthQ, 2.0, butterworthQ);
    p.filterEnv = clampFinite(processor.readFloat(filterEnv), -100.0, 100.0, 0.0);
    p.attackMs = clampFinite(processor.readFloat(attack), 1.0, 5000.0, 10.0);
    p.decayMs = clampFinite(processor.readFloat(decay), 1.0, 5000.0, 300.0);
    p.sustain = clampFinite(processor.readFloat(sustain), 0.0, 100.0, 70.0) / 100.0;
    p.releaseMs = clampFinite(processor.readFloat(release), 10.0, 8000.0, 500.0);
    p.lfoRate = clampFinite(processor.readFloat(lfoRate), 0.05, 20.0, 2.0);
    p.lfoPitch = clampFinite(processor.readFloat(lfoPitch), -100.0, 100.0, 0.0);
    p.lfoCutoff = clampFinite(processor.readFloat(lfoCutoff), -100.0, 100.0, 0.0);
    p.glideMs = clampFinite(processor.readFloat(glide), 0.0, 2000.0, 0.0);
    p.volumeDb = clampFinite(processor.readFloat(volume), -24.0, 6.0, 0.0);
    return p;
}

double PluginProcessor::Impl::noteFrequency(int note, int octave, double tune) const noexcept
{
    const double semitones = static_cast<double>(note + octave * 12 - 69);
    const double frequency = 440.0 * std::exp2(semitones / 12.0 + tune / 1200.0);
    return safeFrequency(frequency);
}

double PluginProcessor::Impl::safeCutoff(double frequency) const noexcept
{
    const double maximum = std::min(18000.0, sampleRate * 0.449);
    return clampFinite(frequency, 20.0, maximum, 4000.0);
}

double PluginProcessor::Impl::safeFrequency(double frequency) const noexcept
{
    const double maximum = sampleRate * 0.449;
    return clampFinite(frequency, 20.0, maximum, 261.63);
}

juce::ADSR::Parameters PluginProcessor::Impl::envelopeParameters(const BlockParameters& p) const noexcept
{
    return { static_cast<float>(p.attackMs * 0.001),
             static_cast<float>(p.decayMs * 0.001),
             static_cast<float>(p.sustain),
             static_cast<float>(p.releaseMs * 0.001) };
}

double PluginProcessor::Impl::lfoSample(double phase) const noexcept
{
    switch (lfoWave)
    {
        case 1: return 2.0 / pi * std::asin(std::sin(phase));
        case 2: return phase / pi;
        case 3: return phase < 0.0 ? -1.0 : 1.0;
        default: return std::sin(phase);
    }
}

double PluginProcessor::Impl::renderOscillator(OscillatorState& oscillator, double phase) const noexcept
{
    const double wavePosition = oscillator.waveFade.getCurrentValue();
    const double bandPosition = oscillator.bandFade.getCurrentValue();
    if (wavePosition >= 1.0 && bandPosition >= 1.0)
        return tables->sample(oscillator.wave, oscillator.band, phase);

    const double oldOld = tables->sample(oscillator.previousWave, oscillator.previousBand, phase);
    const double newOld = tables->sample(oscillator.wave, oscillator.previousBand, phase);
    const double oldNew = tables->sample(oscillator.previousWave, oscillator.band, phase);
    const double newNew = tables->sample(oscillator.wave, oscillator.band, phase);
    const double oldBand = oldOld + (newOld - oldOld) * wavePosition;
    const double newBand = oldNew + (newNew - oldNew) * wavePosition;
    return oldBand + (newBand - oldBand) * bandPosition;
}

void PluginProcessor::Impl::prepare(double rate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRate = clampFinite(rate, 8000.0, 384000.0, 44100.0);
    fadeSamples = juce::jmax(1, juce::roundToInt(0.005 * sampleRate));
    lfoCoefficient = 1.0 - std::exp(-2.0 * pi * 20.0 / sampleRate);
    pitchBendCoefficient = 1.0 - std::exp(-2.0 * pi * 20.0 / sampleRate);

    // Sample-by-sample rendering needs only one ramp slot, even for oversized host blocks.
    const juce::dsp::ProcessSpec spec { sampleRate, 1, 2 };
    for (auto& voice : voices)
    {
        voice.gain.setRampDurationSeconds(0.005);
        voice.gain.prepare(spec);
        voice.filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        voice.filter.setResonance(butterworthQ);
        voice.filter.prepare(spec);
        voice.oscA.source.prepare(spec);
        voice.oscB.source.prepare(spec);
        voice.frequencyA.reset(sampleRate, 0.02);
        voice.frequencyB.reset(sampleRate, 0.02);
        voice.oscA.waveFade.reset(sampleRate, 0.02);
        voice.oscA.bandFade.reset(sampleRate, 0.02);
        voice.oscB.waveFade.reset(sampleRate, 0.02);
        voice.oscB.bandFade.reset(sampleRate, 0.02);
    }

    lfo.prepare(spec);
    for (auto& blocker : dcBlockers)
    {
        blocker.setType(juce::dsp::StateVariableTPTFilterType::highpass);
        blocker.setResonance(butterworthQ);
        blocker.prepare(spec);
        blocker.setCutoffFrequency(10.0);
    }
    reset();
    prepared = true;
}

void PluginProcessor::Impl::resetVoice(Voice& voice, const BlockParameters& p)
{
    voice.active = voice.held = voice.sustained = voice.retiring = voice.pending = voice.glideActive = false;
    voice.note = voice.pendingNote = -1;
    voice.channel = voice.pendingChannel = 0;
    voice.retireCountdown = 0;
    voice.velocity = voice.pendingVelocity = 0.0f;
    voice.age = voice.pendingAge = 0;
    voice.pendingFromA = voice.pendingFromB = voice.pendingGlideMs = 0.0;
    voice.lastCutoff = voice.lastQ = -1.0;

    voice.adsr.setSampleRate(sampleRate);
    voice.adsr.setParameters(envelopeParameters(p));
    voice.adsr.reset();
    voice.filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    voice.filter.setCutoffFrequency(safeCutoff(p.cutoff));
    voice.filter.setResonance(p.resonance);
    voice.filter.reset();
    voice.gain.setGainLinear(0.0);
    voice.gain.reset();

    const double initialA = noteFrequency(60, p.octaveA, p.tuneA);
    const double initialB = noteFrequency(60, p.octaveB, p.tuneB);
    voice.frequencyA.reset(sampleRate, 0.02);
    voice.frequencyB.reset(sampleRate, 0.02);
    voice.frequencyA.setCurrentAndTargetValue(initialA);
    voice.frequencyB.setCurrentAndTargetValue(initialB);

    voice.oscA.source.reset();
    voice.oscB.source.reset();
    voice.oscA.wave = voice.oscA.previousWave = p.waveA;
    voice.oscB.wave = voice.oscB.previousWave = p.waveB;
    voice.oscA.band = voice.oscA.previousBand = tables->bandFor(sampleRate, initialA);
    voice.oscB.band = voice.oscB.previousBand = tables->bandFor(sampleRate, initialB);
    voice.oscA.waveFade.reset(sampleRate, 0.02);
    voice.oscA.bandFade.reset(sampleRate, 0.02);
    voice.oscB.waveFade.reset(sampleRate, 0.02);
    voice.oscB.bandFade.reset(sampleRate, 0.02);
    voice.oscA.waveFade.setCurrentAndTargetValue(1.0);
    voice.oscA.bandFade.setCurrentAndTargetValue(1.0);
    voice.oscB.waveFade.setCurrentAndTargetValue(1.0);
    voice.oscB.bandFade.setCurrentAndTargetValue(1.0);
}

void PluginProcessor::Impl::reset()
{
    const auto p = readParameters();
    for (auto& voice : voices)
        resetVoice(voice, p);

    ageCounter = 0;
    sustainDown.fill(false);
    pitchBend = pitchBendTarget = 0.0;
    lastNote.fill(-1);
    lastBaseA.fill(261.63);
    lastBaseB.fill(261.63);
    lastChannelCount = 0;
    lfoWave = p.lfoWave;
    lfoValue = 0.0;
    lfo.reset();
    lfo.setFrequency(p.lfoRate, true);

    const auto initialise = [this](auto& smoother, double value)
    {
        smoother.reset(sampleRate, 0.02);
        smoother.setCurrentAndTargetValue(value);
    };
    initialise(mixSmooth, p.mix / 100.0);
    initialise(detuneSmooth, p.detune);
    initialise(driveSmooth, p.drive / 100.0);
    initialise(widthSmooth, p.width);
    initialise(cutoffSmooth, p.cutoff);
    initialise(resonanceSmooth, p.resonance);
    initialise(filterEnvSmooth, p.filterEnv / 100.0);
    initialise(lfoPitchSmooth, p.lfoPitch / 100.0);
    initialise(lfoCutoffSmooth, p.lfoCutoff / 100.0);
    initialise(glideSmooth, p.glideMs);
    volumeGain.reset(sampleRate, 0.02);
    volumeGain.setCurrentAndTargetValue(gainFromDb(p.volumeDb));
    for (auto& blocker : dcBlockers)
        blocker.reset();
}

void PluginProcessor::Impl::setWave(OscillatorState& oscillator, int wave)
{
    wave = juce::jlimit(0, 4, wave);
    if (wave == oscillator.wave)
        return;
    oscillator.previousWave = oscillator.wave;
    oscillator.wave = wave;
    oscillator.waveFade.setCurrentAndTargetValue(0.0);
    oscillator.waveFade.setTargetValue(1.0);
}

void PluginProcessor::Impl::setBand(OscillatorState& oscillator, double frequency)
{
    const int next = tables->bandFor(sampleRate, safeFrequency(frequency));
    if (next == oscillator.band)
        return;
    oscillator.previousBand = oscillator.band;
    oscillator.band = next;
    oscillator.bandFade.setCurrentAndTargetValue(0.0);
    oscillator.bandFade.setTargetValue(1.0);
}

void PluginProcessor::Impl::updateFrequency(Voice& voice, const BlockParameters& p)
{
    if (voice.note < 0)
        return;
    const double targetA = noteFrequency(voice.note, p.octaveA, p.tuneA);
    const double targetB = noteFrequency(voice.note, p.octaveB, p.tuneB);
    voice.frequencyA.setTargetValue(targetA);
    voice.frequencyB.setTargetValue(targetB);
    setBand(voice.oscA, targetA);
    setBand(voice.oscB, targetB);
}

void PluginProcessor::Impl::updateEnvelope(Voice& voice, const BlockParameters& p)
{
    const auto next = envelopeParameters(p);
    const auto& current = voice.adsr.getParameters();
    if (current.attack != next.attack || current.decay != next.decay
        || current.sustain != next.sustain || current.release != next.release)
        voice.adsr.setParameters(next);
}

void PluginProcessor::Impl::updateBlock(const BlockParameters& p)
{
    mixSmooth.setTargetValue(p.mix / 100.0);
    detuneSmooth.setTargetValue(p.detune);
    driveSmooth.setTargetValue(p.drive / 100.0);
    widthSmooth.setTargetValue(p.width);
    cutoffSmooth.setTargetValue(p.cutoff);
    resonanceSmooth.setTargetValue(p.resonance);
    filterEnvSmooth.setTargetValue(p.filterEnv / 100.0);
    lfoPitchSmooth.setTargetValue(p.lfoPitch / 100.0);
    lfoCutoffSmooth.setTargetValue(p.lfoCutoff / 100.0);
    glideSmooth.setTargetValue(p.glideMs);
    volumeGain.setTargetValue(gainFromDb(p.volumeDb));
    lfo.setFrequency(p.lfoRate);
    lfoWave = p.lfoWave;

    for (auto& voice : voices)
    {
        if (!voice.active)
            continue;
        setWave(voice.oscA, p.waveA);
        setWave(voice.oscB, p.waveB);
        updateFrequency(voice, p);
        updateEnvelope(voice, p);
    }
}

void PluginProcessor::Impl::startVoice(Voice& voice, int note, float velocity, int channel,
                                       const BlockParameters& p, double fromA, double fromB, double glideMs)
{
    voice.active = true;
    voice.held = true;
    voice.sustained = false;
    voice.retiring = false;
    voice.pending = false;
    voice.glideActive = false;
    voice.note = note;
    voice.channel = channel;
    voice.pendingNote = -1;
    voice.pendingChannel = 0;
    voice.retireCountdown = 0;
    voice.velocity = clampFinite(velocity, 0.0, 1.0, 0.0);
    voice.pendingVelocity = 0.0f;
    voice.age = ++ageCounter;
    voice.pendingAge = 0;
    voice.lastCutoff = voice.lastQ = -1.0;

    const double targetA = noteFrequency(note, p.octaveA, p.tuneA);
    const double targetB = noteFrequency(note, p.octaveB, p.tuneB);
    const bool doGlide = glideMs > 0.0 && finiteValue(fromA) && finiteValue(fromB)
                         && (fromA != targetA || fromB != targetB);
    const double rampSeconds = doGlide ? glideMs * 0.001 : 0.02;
    voice.frequencyA.reset(sampleRate, rampSeconds);
    voice.frequencyB.reset(sampleRate, rampSeconds);
    if (doGlide)
    {
        voice.frequencyA.setCurrentAndTargetValue(fromA);
        voice.frequencyB.setCurrentAndTargetValue(fromB);
        voice.frequencyA.setTargetValue(targetA);
        voice.frequencyB.setTargetValue(targetB);
        voice.glideActive = true;
    }
    else
    {
        voice.frequencyA.setCurrentAndTargetValue(targetA);
        voice.frequencyB.setCurrentAndTargetValue(targetB);
    }

    voice.adsr.setSampleRate(sampleRate);
    voice.adsr.setParameters(envelopeParameters(p));
    voice.adsr.reset();
    voice.adsr.noteOn();
    voice.filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    voice.filter.setCutoffFrequency(safeCutoff(p.cutoff));
    voice.filter.setResonance(p.resonance);
    voice.filter.reset();
    voice.gain.setGainLinear(0.0);
    voice.gain.reset();
    voice.gain.setGainLinear(voice.velocity * voiceGain);

    voice.oscA.source.reset();
    voice.oscB.source.reset();
    voice.oscA.wave = voice.oscA.previousWave = p.waveA;
    voice.oscB.wave = voice.oscB.previousWave = p.waveB;
    voice.oscA.band = voice.oscA.previousBand = tables->bandFor(sampleRate, targetA);
    voice.oscB.band = voice.oscB.previousBand = tables->bandFor(sampleRate, targetB);
    voice.oscA.waveFade.reset(sampleRate, 0.02);
    voice.oscA.bandFade.reset(sampleRate, 0.02);
    voice.oscB.waveFade.reset(sampleRate, 0.02);
    voice.oscB.bandFade.reset(sampleRate, 0.02);
    voice.oscA.waveFade.setCurrentAndTargetValue(1.0);
    voice.oscA.bandFade.setCurrentAndTargetValue(1.0);
    voice.oscB.waveFade.setCurrentAndTargetValue(1.0);
    voice.oscB.bandFade.setCurrentAndTargetValue(1.0);
}

void PluginProcessor::Impl::retireVoice(Voice& voice, int note, float velocity, int channel,
                                        double fromA, double fromB, double glideMs)
{
    voice.pendingNote = note;
    voice.pendingChannel = channel;
    voice.pendingVelocity = clampFinite(velocity, 0.0, 1.0, 0.0);
    voice.pendingFromA = fromA;
    voice.pendingFromB = fromB;
    voice.pendingGlideMs = glideMs;
    voice.pending = true;
    voice.pendingAge = ++ageCounter;

    if (!voice.retiring)
    {
        voice.retiring = true;
        voice.held = false;
        voice.sustained = false;
        voice.adsr.noteOff();
        voice.gain.setGainLinear(0.0);
        voice.retireCountdown = fadeSamples;
    }
}

void PluginProcessor::Impl::noteOn(int note, float velocity, int channel, const BlockParameters& p)
{
    if (note < 0 || note > 127 || channel < 1 || channel > 16)
        return;
    if (!finiteValue(velocity) || velocity <= 0.0f)
    {
        noteOff(note, channel);
        return;
    }

    const auto ch = static_cast<std::size_t>(channel - 1);
    const double targetA = noteFrequency(note, p.octaveA, p.tuneA);
    const double targetB = noteFrequency(note, p.octaveB, p.tuneB);
    double fromA = targetA;
    double fromB = targetB;
    double glideMs = 0.0;
    if (glideSmooth.getCurrentValue() > 0.0 && lastNote[ch] >= 0 && lastNote[ch] != note)
    {
        fromA = lastBaseA[ch];
        fromB = lastBaseB[ch];
        glideMs = glideSmooth.getCurrentValue();
    }
    lastNote[ch] = note;
    lastBaseA[ch] = targetA;
    lastBaseB[ch] = targetB;

    Voice* matching = nullptr;
    Voice* freeVoice = nullptr;
    Voice* oldest = nullptr;
    Voice* oldestRetiring = nullptr;
    for (auto& voice : voices)
    {
        if (voice.active && voice.held && voice.note == note && voice.channel == channel && matching == nullptr)
            matching = &voice;
        if (!voice.active && freeVoice == nullptr)
            freeVoice = &voice;
        if (voice.active && !voice.retiring && (oldest == nullptr || voice.age < oldest->age))
            oldest = &voice;
        if (voice.active && voice.retiring
            && (oldestRetiring == nullptr || voice.pendingAge < oldestRetiring->pendingAge))
            oldestRetiring = &voice;
    }

    if (matching != nullptr)
        retireVoice(*matching, note, velocity, channel, fromA, fromB, glideMs);
    else if (freeVoice != nullptr)
        startVoice(*freeVoice, note, velocity, channel, p, fromA, fromB, glideMs);
    else if (oldest != nullptr)
        retireVoice(*oldest, note, velocity, channel, fromA, fromB, glideMs);
    else if (oldestRetiring != nullptr)
        retireVoice(*oldestRetiring, note, velocity, channel, fromA, fromB, glideMs);
}

void PluginProcessor::Impl::noteOff(int note, int channel)
{
    if (note < 0 || note > 127 || channel < 1 || channel > 16)
        return;

    const bool pedalDown = sustainDown[static_cast<std::size_t>(channel - 1)];
    for (auto& voice : voices)
    {
        if (voice.pending && voice.pendingNote == note && voice.pendingChannel == channel)
            voice.pending = false;
        if (voice.active && voice.held && voice.note == note && voice.channel == channel)
        {
            voice.held = false;
            if (pedalDown)
                voice.sustained = true;
            else
                voice.adsr.noteOff();
        }
    }
}

void PluginProcessor::Impl::allNotesOff(int channel)
{
    if (channel < 1 || channel > 16)
        return;

    for (auto& voice : voices)
    {
        if (voice.pending && voice.pendingChannel == channel)
            voice.pending = false;
        if (voice.active && voice.channel == channel && (voice.held || voice.sustained))
        {
            voice.held = false;
            voice.sustained = false;
            voice.adsr.noteOff();
        }
    }
}

void PluginProcessor::Impl::releaseSustained(int channel)
{
    if (channel < 1 || channel > 16)
        return;

    for (auto& voice : voices)
    {
        if (voice.active && voice.channel == channel && voice.sustained)
        {
            voice.sustained = false;
            if (!voice.held)
                voice.adsr.noteOff();
        }
    }
}

void PluginProcessor::Impl::handleMidi(const juce::MidiMessageMetadata& event, const BlockParameters& p)
{
    // Constructing a MidiMessage from metadata can allocate for long messages.
    // Parse the raw bytes instead so SysEx and other ignored traffic is RT-safe.
    const auto* data = event.data;
    if (data == nullptr || event.numBytes < 3)
        return;

    const int status = static_cast<int>(data[0]);
    if (status < 0x80 || status >= 0xf0)
        return;

    const int type = status & 0xf0;
    const int channel = (status & 0x0f) + 1;
    if (type == 0x80 || type == 0x90)
    {
        const int note = static_cast<int>(data[1] & 0x7f);
        const int velocity = static_cast<int>(data[2] & 0x7f);
        if (type == 0x90 && velocity > 0)
            noteOn(note, static_cast<float>(velocity) / 127.0f, channel, p);
        else
            noteOff(note, channel);
        return;
    }

    if (type == 0xe0)
    {
        const int value = static_cast<int>(data[1] & 0x7f)
                        | (static_cast<int>(data[2] & 0x7f) << 7);
        pitchBendTarget = clampFinite((static_cast<double>(value) - 8192.0) / 8192.0,
                                      -1.0, 1.0, 0.0);
        return;
    }

    if (type != 0xb0)
        return;

    const int controller = static_cast<int>(data[1] & 0x7f);
    const int value = static_cast<int>(data[2] & 0x7f);
    if (controller == 64)
    {
        const auto channelIndex = static_cast<std::size_t>(channel - 1);
        if (value >= 64)
            sustainDown[channelIndex] = true;
        else
        {
            sustainDown[channelIndex] = false;
            releaseSustained(channel);
        }
    }
    else if (controller == 120 || controller == 123)
    {
        allNotesOff(channel);
    }
}

template <typename SampleType>
void PluginProcessor::Impl::render(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages)
{
    buffer.clear();
    if (!prepared)
        return;

    auto* outputBus = processor.getBus(false, 0);
    const int numSamples = buffer.getNumSamples();
    const int numChannels = juce::jmin(2, buffer.getNumChannels());
    if (outputBus == nullptr || !outputBus->isEnabled() || numChannels == 0)
        return;

    const auto p = readParameters();
    updateBlock(p);
    auto midiIt = midiMessages.begin();
    const auto midiEnd = midiMessages.end();
    if (numSamples == 0)
    {
        while (midiIt != midiEnd)
        {
            handleMidi((*midiIt), p);
            ++midiIt;
        }
        return;
    }

    if (lastChannelCount != numChannels)
    {
        for (auto& blocker : dcBlockers)
            blocker.reset();
        lastChannelCount = numChannels;
    }

    auto* left = buffer.getWritePointer(0);
    auto* right = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;

    for (int n = 0; n < numSamples; ++n)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
        {
            handleMidi((*midiIt), p);
            ++midiIt;
        }

        const double mix = mixSmooth.getNextValue();
        const double detuneCents = detuneSmooth.getNextValue();
        const double driveAmount = driveSmooth.getNextValue();
        const double widthValue = widthSmooth.getNextValue();
        const double baseCutoff = cutoffSmooth.getNextValue();
        const double q = resonanceSmooth.getNextValue();
        const double filterEnvAmount = filterEnvSmooth.getNextValue();
        const double lfoPitchAmount = lfoPitchSmooth.getNextValue();
        const double lfoCutoffAmount = lfoCutoffSmooth.getNextValue();
        (void) glideSmooth.getNextValue();
        const double master = volumeGain.getNextValue();

        pitchBend += (pitchBendTarget - pitchBend) * pitchBendCoefficient;
        const double bendRatio = pitchBend == 0.0 ? 1.0 : std::exp2(pitchBend * 2.0 / 12.0);
        const double detuneRatio = detuneCents == 0.0 ? 1.0 : std::exp2(detuneCents / 1200.0);
        const double rawLfo = lfo.processSample(0.0);
        lfoValue += (rawLfo - lfoValue) * lfoCoefficient;
        lfoValue = clampFinite(lfoValue, -1.0, 1.0, 0.0);
        const double pitchRatio = lfoPitchAmount == 0.0 ? 1.0 : std::exp2(lfoValue * lfoPitchAmount);
        const double lfoCutoffRatio = lfoCutoffAmount == 0.0 ? 1.0
            : std::exp2(lfoValue * lfoCutoffAmount * 4.0);

        double monoSum = 0.0;
        double leftSum = 0.0;
        double rightSum = 0.0;
        for (auto& voice : voices)
        {
            if (voice.retiring && voice.retireCountdown > 0)
                --voice.retireCountdown;
            if (voice.retiring && voice.retireCountdown == 0)
            {
                if (voice.pending)
                {
                    startVoice(voice, voice.pendingNote, voice.pendingVelocity, voice.pendingChannel, p,
                               voice.pendingFromA, voice.pendingFromB, voice.pendingGlideMs);
                }
                else
                {
                    voice.retiring = false;
                    voice.active = false;
                    voice.held = false;
                    voice.sustained = false;
                }
            }
            if (!voice.active)
                continue;

            if (voice.glideActive && !voice.frequencyA.isSmoothing() && !voice.frequencyB.isSmoothing())
            {
                const auto restoreRamp = [this](auto& smoother)
                {
                    const double current = smoother.getCurrentValue();
                    const double target = smoother.getTargetValue();
                    smoother.reset(sampleRate, 0.02);
                    smoother.setCurrentAndTargetValue(current);
                    smoother.setTargetValue(target);
                };
                restoreRamp(voice.frequencyA);
                restoreRamp(voice.frequencyB);
                voice.glideActive = false;
            }

            voice.oscA.waveFade.getNextValue();
            voice.oscA.bandFade.getNextValue();
            voice.oscB.waveFade.getNextValue();
            voice.oscB.bandFade.getNextValue();
            const double frequencyA = safeFrequency(voice.frequencyA.getNextValue() * pitchRatio * bendRatio);
            const double frequencyB = safeFrequency(voice.frequencyB.getNextValue() * detuneRatio * pitchRatio * bendRatio);
            voice.oscA.source.setFrequency(frequencyA, true);
            voice.oscB.source.setFrequency(frequencyB, true);
            const double oscA = voice.oscA.source.processSample(0.0);
            const double oscB = voice.oscB.source.processSample(0.0);

            double envelope = voice.adsr.getNextSample();
            if (!finiteValue(envelope))
            {
                voice.adsr.reset();
                envelope = 0.0;
            }
            envelope = juce::jlimit(0.0, 1.0, static_cast<double>(envelope));

            double aWeight = 1.0 - mix;
            double bWeight = mix;
            if (mix <= 0.0)
            {
                aWeight = 1.0;
                bWeight = 0.0;
            }
            else if (mix >= 1.0)
            {
                aWeight = 0.0;
                bWeight = 1.0;
            }
            double input = oscA * aWeight + oscB * bWeight;
            input = clampFinite(input, -4.0, 4.0, 0.0);
            if (driveAmount > 0.0)
            {
                const double d = 8.0 * driveAmount;
                input = std::tanh(d * input) / d;
            }

            const double envRatio = filterEnvAmount == 0.0 ? 1.0
                : std::exp2(envelope * filterEnvAmount * 4.0);
            const double cutoff = safeCutoff(baseCutoff * envRatio * lfoCutoffRatio);
            if (cutoff != voice.lastCutoff || q != voice.lastQ)
            {
                voice.filter.setCutoffFrequency(cutoff);
                voice.filter.setResonance(q);
                voice.lastCutoff = cutoff;
                voice.lastQ = q;
            }
            double filtered = voice.filter.processSample(0, input);
            if (!finiteValue(filtered) || filtered < -100.0 || filtered > 100.0)
            {
                voice.filter.reset();
                filtered = 0.0;
            }
            const double resonanceCompensation = q <= butterworthQ ? 1.0
                : 1.0 / (1.0 + 0.5 * (q - butterworthQ));
            filtered *= resonanceCompensation;
            const double voiceSample = voice.gain.processSample(filtered) * envelope;

            const int pitchClass = ((voice.note % 12) + 12) % 12;
            const double panBase = (static_cast<double>(pitchClass) - 6.0) / 6.0 * 0.35;
            double pan = widthValue <= 0.0 ? 0.0 : juce::jlimit(-1.0, 1.0, panBase * widthValue / 100.0);
            const double leftPan = pan > 0.0 ? 1.0 - pan : 1.0;
            const double rightPan = pan < 0.0 ? 1.0 + pan : 1.0;
            monoSum += voiceSample;
            leftSum += voiceSample * leftPan;
            rightSum += voiceSample * rightPan;

            if (!voice.adsr.isActive() && !voice.held && !voice.pending && !voice.retiring)
                voice.active = false;
        }

        double outLeft = 0.0;
        double outRight = 0.0;
        double outMono = 0.0;
        if (numChannels > 1)
        {
            outLeft = dcBlockers[0].processSample(0, leftSum * master);
            outRight = dcBlockers[1].processSample(1, rightSum * master);
            if (!finiteValue(outLeft))
            {
                dcBlockers[0].reset();
                outLeft = 0.0;
            }
            if (!finiteValue(outRight))
            {
                dcBlockers[1].reset();
                outRight = 0.0;
            }
        }
        else
        {
            outMono = dcBlockers[0].processSample(0, monoSum * master);
            if (!finiteValue(outMono))
            {
                dcBlockers[0].reset();
                outMono = 0.0;
            }
        }

        outLeft = juce::jlimit(-2.0, 2.0, outLeft);
        outRight = juce::jlimit(-2.0, 2.0, outRight);
        outMono = juce::jlimit(-2.0, 2.0, outMono);
        left[n] = static_cast<SampleType>(numChannels > 1 ? outLeft : outMono);
        if (right != nullptr)
            right[n] = static_cast<SampleType>(outRight);
    }

    while (midiIt != midiEnd)
    {
        handleMidi((*midiIt), p);
        ++midiIt;
    }
    for (auto& voice : voices)
        voice.filter.snapToZero();
    for (auto& blocker : dcBlockers)
        blocker.snapToZero();
}

double PluginProcessor::readFloat(Param param) const noexcept
{
    const auto* parameter = floatParams[param];
    if (parameter == nullptr)
        return 0.0;
    const double value = parameter->get();
    return finiteValue(value) ? value : 0.0;
}

int PluginProcessor::readChoice(Param param) const noexcept
{
    const auto* parameter = choiceParams[param];
    if (parameter == nullptr)
        return 0;
    return juce::jlimit(0, parameter->choices.size() - 1, parameter->getIndex());
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      impl(std::make_unique<Impl>(*this))
{
    using Group = juce::AudioProcessorParameterGroup;
    auto addFloat = [this](Group& group, Param index, const char* id, const char* name,
                           juce::NormalisableRange<float> range, float initial,
                           juce::AudioParameterFloatAttributes attributes)
    {
        auto parameter = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1),
                                                                     name, range, initial, attributes);
        floatParams[index] = parameter.get();
        group.addChild(std::move(parameter));
    };
    auto addChoice = [this](Group& group, Param index, const char* id, const char* name,
                            const juce::StringArray& choices, int initial)
    {
        auto parameter = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID(id, 1),
                                                                      name, choices, initial);
        choiceParams[index] = parameter.get();
        group.addChild(std::move(parameter));
    };
    auto addGroup = [this](std::unique_ptr<Group> group)
    {
        addParameterGroup(std::move(group));
    };

    const auto waves = juce::StringArray { "Sine", "Saw", "Square", "Triangle", "Pulse" };
    const auto octaves = juce::StringArray { "-2", "-1", "0", "+1", "+2" };
    const auto lfoWaves = juce::StringArray { "Sine", "Triangle", "Saw", "Square" };
    const auto percent = percentAttributes();
    const auto hz = frequencyAttributes();
    const auto smallHz = smallFrequencyAttributes();
    const auto ms = timeAttributes();
    const auto cents = centsAttributes();

    auto oscA = std::make_unique<Group>("osc_a", "Osc A", "|");
    addChoice(*oscA, oscAWave, "osc_a_wave", "Wave", waves, 1);
    addChoice(*oscA, oscAOctave, "osc_a_octave", "Octave", octaves, 2);
    addFloat(*oscA, oscATune, "osc_a_tune", "Tune", { -100.0f, 100.0f, 0.1f }, 0.0f, cents);
    addGroup(std::move(oscA));

    auto oscB = std::make_unique<Group>("osc_b", "Osc B", "|");
    addChoice(*oscB, oscBWave, "osc_b_wave", "Wave", waves, 3);
    addChoice(*oscB, oscBOctave, "osc_b_octave", "Octave", octaves, 2);
    addFloat(*oscB, oscBTune, "osc_b_tune", "Tune", { -100.0f, 100.0f, 0.1f }, 0.0f, cents);
    addGroup(std::move(oscB));

    auto mixer = std::make_unique<Group>("mixer", "Mixer", "|");
    addFloat(*mixer, oscMix, "osc_mix", "Mix", { 0.0f, 100.0f }, 50.0f, percent);
    addFloat(*mixer, detune, "detune", "Detune", { 0.0f, 50.0f, 0.1f }, 7.0f, cents);
    addFloat(*mixer, drive, "drive", "Drive", { 0.0f, 100.0f }, 0.0f, percent);
    addFloat(*mixer, width, "width", "Width", { 0.0f, 200.0f }, 100.0f, percent);
    addGroup(std::move(mixer));

    auto filter = std::make_unique<Group>("filter", "Filter", "|");
    addFloat(*filter, filterCutoff, "filter_cutoff", "Cutoff", skewedRange(20.0f, 18000.0f, 1000.0f),
             4000.0f, hz);
    addFloat(*filter, filterResonance, "filter_resonance", "Resonance",
             { static_cast<float>(butterworthQ), 2.0f }, static_cast<float>(butterworthQ), qAttributes());
    addFloat(*filter, filterEnv, "filter_env", "Env Amount", { -100.0f, 100.0f }, 0.0f, percent);
    addGroup(std::move(filter));

    auto envelope = std::make_unique<Group>("envelope", "Envelope", "|");
    addFloat(*envelope, attack, "attack", "Attack", skewedRange(1.0f, 5000.0f, 100.0f), 10.0f, ms);
    addFloat(*envelope, decay, "decay", "Decay", skewedRange(1.0f, 5000.0f, 100.0f), 300.0f, ms);
    addFloat(*envelope, sustain, "sustain", "Sustain", { 0.0f, 100.0f }, 70.0f, percent);
    addFloat(*envelope, release, "release", "Release", skewedRange(10.0f, 8000.0f, 500.0f), 500.0f, ms);
    addGroup(std::move(envelope));

    auto lfo = std::make_unique<Group>("lfo", "LFO", "|");
    addFloat(*lfo, lfoRate, "lfo_rate", "Rate", skewedRange(0.05f, 20.0f, 2.0f), 2.0f, smallHz);
    addChoice(*lfo, lfoWave, "lfo_wave", "Wave", lfoWaves, 0);
    addFloat(*lfo, lfoPitch, "lfo_pitch", "Pitch Depth", { -100.0f, 100.0f }, 0.0f, percent);
    addFloat(*lfo, lfoCutoff, "lfo_cutoff", "Cutoff Depth", { -100.0f, 100.0f }, 0.0f, percent);
    addGroup(std::move(lfo));

    auto output = std::make_unique<Group>("output", "Output", "|");
    addFloat(*output, glide, "glide", "Glide", { 0.0f, 2000.0f }, 0.0f, ms);
    addFloat(*output, volume, "volume", "Volume", { -24.0f, 6.0f, 0.1f }, 0.0f, dbAttributes());
    addGroup(std::move(output));

    impl->reset();
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    impl->prepare(sampleRate, samplesPerBlock);
}

void PluginProcessor::releaseResources()
{
    impl->prepared = false;
    impl->reset();
}

void PluginProcessor::reset()
{
    impl->reset();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    // A synth has no input bus. Some hosts represent that as an empty array,
    // while others provide one disabled main input bus.
    if (!layouts.inputBuses.isEmpty() && !layouts.getMainInputChannelSet().isDisabled())
        return false;
    if (layouts.outputBuses.isEmpty())
        return false;

    const auto output = layouts.getMainOutputChannelSet();
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

template <typename SampleType>
void PluginProcessor::render(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages)
{
    impl->render(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    render(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    render(buffer, midiMessages);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("aurelia");
    for (auto* parameter : getParameters())
        if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml.setAttribute(withID->paramID, static_cast<double>(parameter->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("aurelia"))
        return;
    for (auto* parameter : getParameters())
    {
        auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withID == nullptr || !xml->hasAttribute(withID->paramID))
            continue;
        const double value = xml->getDoubleAttribute(withID->paramID);
        if (finiteValue(value))
            parameter->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
    impl->reset();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
