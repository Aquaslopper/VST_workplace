#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <type_traits>

// Simple lofi synth engine: one band-limited (PolyBLEP) oscillator per voice
// through a JUCE TPT lowpass filter, a JUCE ADSR, and a tape-flavoured master
// stage (wow/flutter pitch wobble, tape hiss, bitcrush + sample-and-hold).
// No allocations, locks or UI access happen in here; the processor snapshots
// parameters once per block and calls update() before rendering.

namespace crystal_lofi
{

// Waveform order is saved state (the AudioParameterChoice list in the
// processor uses the same order) -- never reorder.
enum WaveIndex
{
    waveTriangle = 0,
    waveSquare,
    waveSaw,
    waveSine,
    numWaves
};

struct Settings
{
    int wave = waveTriangle;
    float cutoffHz = 2400.0f;
    float resonanceQ = 0.8f; // already mapped from the Resonance % parameter
    float attack = 0.03f;    // seconds
    float decay = 0.20f;     // seconds
    float sustain = 0.70f;   // 0..1
    float release = 0.50f;   // seconds
    float wowAmount = 0.30f;   // 0..1, 0 = exactly no wobble
    float crushAmount = 0.25f; // 0..1, 0 = exactly clean
    float noiseAmount = 0.08f; // 0..1 tape hiss
    float masterGain = 0.5f;   // linear, converted from dB by the processor
};

template <typename Sample>
class Engine
{
public:
    static constexpr int voiceCount = 8;

    Engine() = default;

    void prepare(double newSampleRate) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        ageCounter = 0;
        settingsKnown = false;
        wowPhase = 0.0;
        flutterPhase = 0.0;
        noiseState = 0x2545F491u;
        holdCounter = 0;
        holdPrimed = false;
        heldLeft = heldRight = Sample(0);
        pitchBend.fill(0.0f);
        currentSettings = Settings {};

        const juce::dsp::ProcessSpec spec { sampleRate, 1, 1 };
        for (auto& voice : voices)
        {
            voice.filter.prepare(spec);
            voice.filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
            voice.filter.setCutoffFrequency(static_cast<Sample>(currentSettings.cutoffHz));
            voice.filter.setResonance(static_cast<Sample>(currentSettings.resonanceQ));
            voice.filter.reset();
            voice.envelope.setSampleRate(sampleRate);
            voice.envelope.reset();
            voice.note = -1;
            voice.channel = 0;
            voice.phase = 0.0;
            voice.wave = waveTriangle;
            voice.previousWave = waveTriangle;
            voice.waveBlend = Sample(1);
            voice.lastCutoffSet = -1.0f;
            voice.lastResonanceSet = -1.0f;
        }

        cutoffSmoothed.reset(sampleRate, 0.03);
        cutoffSmoothed.setCurrentAndTargetValue(static_cast<Sample>(currentSettings.cutoffHz));
        resonanceSmoothed.reset(sampleRate, 0.03);
        resonanceSmoothed.setCurrentAndTargetValue(static_cast<Sample>(currentSettings.resonanceQ));
        masterSmoothed.reset(sampleRate, 0.02);
        masterSmoothed.setCurrentAndTargetValue(Sample(0));
    }

    void update(const Settings& newSettings) noexcept
    {
        const bool waveChanged = !settingsKnown || newSettings.wave != currentSettings.wave;
        currentSettings = newSettings;
        currentSettings.wave = juce::jlimit(0, numWaves - 1, newSettings.wave);
        currentSettings.sustain = juce::jlimit(0.0f, 1.0f, newSettings.sustain);

        if (waveChanged)
        {
            for (auto& voice : voices)
            {
                if (voice.note >= 0 && voice.wave != currentSettings.wave)
                {
                    voice.previousWave = voice.wave;
                    voice.wave = currentSettings.wave;
                    voice.waveBlend = Sample(0);
                }
                else
                {
                    voice.wave = voice.previousWave = currentSettings.wave;
                    voice.waveBlend = Sample(1);
                }
            }
        }

        const juce::ADSR::Parameters envParams { currentSettings.attack, currentSettings.decay,
                                                 currentSettings.sustain, currentSettings.release };
        const auto& last = lastEnvelopeParameters;
        if (!settingsKnown || envParams.attack != last.attack || envParams.decay != last.decay
            || envParams.sustain != last.sustain || envParams.release != last.release)
        {
            for (auto& voice : voices)
                voice.envelope.setParameters(envParams);
            lastEnvelopeParameters = envParams;
        }

        const auto maxCutoff = static_cast<float>(sampleRate * 0.45);
        cutoffSmoothed.setTargetValue(
            static_cast<Sample>(juce::jlimit(20.0f, maxCutoff, currentSettings.cutoffHz)));
        resonanceSmoothed.setTargetValue(
            static_cast<Sample>(juce::jlimit(0.70710678f, 6.0f, currentSettings.resonanceQ)));
        masterSmoothed.setTargetValue(static_cast<Sample>(currentSettings.masterGain));

        // Wow depth: 100% = +/-20 cents from the slow wow() plus a smaller
        // flutter component, both summed once per sample in render().
        wowCents = juce::jlimit(0.0, 1.0, static_cast<double>(currentSettings.wowAmount)) * 20.0;

        // Crush is bypassed by branch at exactly 0% (bit-exact clean path).
        const float crushAmount = juce::jlimit(0.0f, 1.0f, currentSettings.crushAmount);
        crushEnabled = crushAmount > 0.0f;
        if (crushEnabled)
        {
            const int bits = juce::jlimit(5, 12,
                                          static_cast<int>(std::round(12.0 - 7.0 * crushAmount)));
            const double halfLevels = static_cast<double>(((1 << bits) - 1) / 2);
            quantiseHalfLevels = static_cast<Sample>(halfLevels);
            // Sample-and-hold period is defined in seconds so the effect is
            // the same physical duration at every sample rate.
            const double holdSeconds = static_cast<double>(crushAmount) * crushAmount * 0.00015;
            holdSamples = juce::jmax(1, static_cast<int>(std::round(sampleRate * holdSeconds)));
        }
        else
        {
            holdPrimed = false;
            holdCounter = 0;
        }

        noiseGain = static_cast<Sample>(juce::jlimit(0.0f, 1.0f, currentSettings.noiseAmount) * 0.0158f);
        settingsKnown = true;
    }

    void noteOn(int channel, int noteNumber, float velocity) noexcept
    {
        if (noteNumber < 0 || noteNumber > 127)
            return;
        channel = juce::jlimit(1, 16, channel);
        velocity = juce::jlimit(0.0f, 1.0f, velocity);

        Voice* selected = nullptr;
        Voice* oldest = nullptr;
        for (auto& voice : voices)
        {
            if (voice.note < 0)
            {
                if (selected == nullptr)
                    selected = &voice;
            }
            else if (oldest == nullptr || voice.age < oldest->age)
            {
                oldest = &voice;
            }
        }
        const bool fresh = selected != nullptr;
        if (!fresh)
            selected = oldest;
        jassert(selected != nullptr);
        if (selected == nullptr)
            return;

        if (fresh)
        {
            selected->filter.reset();
            selected->envelope.reset();
            selected->phase = 0.0;
            selected->lastCutoffSet = -1.0f;
            selected->lastResonanceSet = -1.0f;
        }
        selected->note = noteNumber;
        selected->channel = channel;
        selected->velocity = velocity;
        selected->age = ++ageCounter;
        selected->frequency = 440.0 * std::exp2(static_cast<double>(noteNumber - 69) / 12.0);
        selected->wave = selected->previousWave = currentSettings.wave;
        selected->waveBlend = Sample(1);

        // Gentle keyboard spread: low notes lean left, high notes right.
        const double pan = juce::jlimit(-1.0, 1.0, (noteNumber - 60) / 36.0) * 0.25;
        const double angle = (pan + 1.0) * juce::MathConstants<double>::pi * 0.25;
        selected->panLeft = std::cos(angle);
        selected->panRight = std::sin(angle);

        selected->envelope.noteOn();
    }

    void noteOff(int channel, int noteNumber) noexcept
    {
        for (auto& voice : voices)
            if (voice.note == noteNumber && voice.channel == channel)
                voice.envelope.noteOff();
    }

    void allNotesOff(int channel, bool immediate) noexcept
    {
        for (auto& voice : voices)
        {
            if (voice.channel != channel || voice.note < 0)
                continue;
            if (immediate)
            {
                voice.envelope.reset();
                voice.note = -1;
            }
            else
            {
                voice.envelope.noteOff();
            }
        }
    }

    void setPitchBend(int channel, int value) noexcept
    {
        if (channel < 1 || channel > 16)
            return;
        // Fixed +/-2 semitones, the usual simple-synth default; a design
        // constant here because there is no bend-range parameter.
        pitchBend[static_cast<size_t>(channel - 1)] =
            juce::jlimit(-8192, 8192, value - 8192) / 8192.0f * 2.0f;
    }

    int countActiveVoices() const noexcept
    {
        int count = 0;
        for (const auto& voice : voices)
            if (voice.note >= 0)
                ++count;
        return count;
    }

    // Renders into left/right; pass right == nullptr for a mono host, which
    // receives the averaged pair so neither panned side is lost.
    void render(Sample* left, Sample* right, int start, int end) noexcept
    {
        if (left == nullptr || end <= start)
            return;

        const double twoPi = juce::MathConstants<double>::twoPi;

        for (int i = start; i < end; ++i)
        {
            // Wow/flutter advance once per sample, so the wobble phase is
            // identical whatever block size the host delivers.
            wowPhase += 0.6 / sampleRate;
            if (wowPhase >= 1.0)
                wowPhase -= 1.0;
            flutterPhase += 5.3 / sampleRate;
            if (flutterPhase >= 1.0)
                flutterPhase -= 1.0;

            double wowFactor = 1.0;
            if (wowCents != 0.0)
            {
                const double cents = wowCents * (std::sin(twoPi * wowPhase)
                                                 + 0.3 * std::sin(twoPi * flutterPhase));
                wowFactor = std::exp2(cents / 1200.0);
            }

            const float cutoffNow = static_cast<float>(cutoffSmoothed.getNextValue());
            const float resonanceNow = static_cast<float>(resonanceSmoothed.getNextValue());

            double sumLeft = 0.0;
            double sumRight = 0.0;

            for (auto& voice : voices)
            {
                if (voice.note < 0)
                    continue;

                const float envValue = voice.envelope.getNextSample();
                if (!voice.envelope.isActive())
                {
                    voice.note = -1;
                    continue;
                }

                const float bend = pitchBend[static_cast<size_t>(voice.channel - 1)];
                const double bendFactor = bend == 0.0f ? 1.0 : std::exp2(static_cast<double>(bend) / 12.0);
                const double frequency = voice.frequency * wowFactor * bendFactor;
                const double dt = frequency / sampleRate;

                voice.phase += dt;
                if (voice.phase >= 1.0)
                    voice.phase -= std::floor(voice.phase);

                if (voice.waveBlend < Sample(1))
                {
                    voice.waveBlend += Sample(1.0 / 128.0);
                    if (voice.waveBlend > Sample(1))
                        voice.waveBlend = Sample(1);
                }

                Sample osc = static_cast<Sample>(renderWave(voice.wave, voice.phase, dt));
                if (voice.waveBlend < Sample(1))
                {
                    const Sample previous = static_cast<Sample>(renderWave(voice.previousWave, voice.phase, dt));
                    osc = previous + (osc - previous) * voice.waveBlend;
                }

                if (cutoffNow != voice.lastCutoffSet)
                {
                    voice.filter.setCutoffFrequency(static_cast<Sample>(cutoffNow));
                    voice.lastCutoffSet = cutoffNow;
                }
                if (resonanceNow != voice.lastResonanceSet)
                {
                    voice.filter.setResonance(static_cast<Sample>(resonanceNow));
                    voice.lastResonanceSet = resonanceNow;
                }

                Sample filtered = voice.filter.processSample(
                    0, static_cast<Sample>(static_cast<double>(osc) * envValue * voice.velocity));

                if (!finiteSample(filtered))
                {
                    voice.filter.reset();
                    voice.note = -1;
                    continue;
                }
                filtered = juce::jlimit(Sample(-100), Sample(100), filtered);

                sumLeft += static_cast<double>(filtered) * voice.panLeft;
                sumRight += static_cast<double>(filtered) * voice.panRight;
            }

            if (noiseGain > Sample(0))
            {
                const double noiseL = nextNoiseSample();
                const double noiseR = nextNoiseSample();
                sumLeft += noiseL * static_cast<double>(noiseGain);
                sumRight += noiseR * static_cast<double>(noiseGain);
            }

            Sample outLeft = static_cast<Sample>(sumLeft);
            Sample outRight = static_cast<Sample>(sumRight);

            if (crushEnabled)
            {
                if (!holdPrimed)
                {
                    heldLeft = outLeft;
                    heldRight = outRight;
                    holdPrimed = true;
                    holdCounter = 0;
                }
                else if (++holdCounter >= holdSamples)
                {
                    heldLeft = outLeft;
                    heldRight = outRight;
                    holdCounter = 0;
                }
                outLeft = quantise(heldLeft);
                outRight = quantise(heldRight);
            }

            const Sample gain = masterSmoothed.getNextValue();
            outLeft *= gain;
            outRight *= gain;

            // §7: mandatory final +/-2.0 (+6 dBFS) hearing/equipment safety
            // guard, with magnitude sanitation instead of isnan/isinf under
            // /fp:fast. No hidden limiter anywhere else on the master bus.
            const Sample safeLeft = finiteSample(outLeft) ? outLeft : Sample(0);
            const Sample safeRight = finiteSample(outRight) ? outRight : Sample(0);
            if (right != nullptr)
            {
                left[i] = juce::jlimit(Sample(-2), Sample(2), safeLeft);
                right[i] = juce::jlimit(Sample(-2), Sample(2), safeRight);
            }
            else
            {
                left[i] = juce::jlimit(Sample(-2), Sample(2), (safeLeft + safeRight) * Sample(0.5));
            }
        }
    }

private:
    struct Voice
    {
        juce::dsp::StateVariableTPTFilter<Sample> filter;
        juce::ADSR envelope;
        int note = -1;
        int channel = 0;
        double phase = 0.0;
        double frequency = 440.0;
        float velocity = 0.0f;
        double panLeft = 1.0;
        double panRight = 0.0;
        std::uint64_t age = 0;
        int wave = waveTriangle;
        int previousWave = waveTriangle;
        Sample waveBlend = Sample(1);
        float lastCutoffSet = -1.0f;
        float lastResonanceSet = -1.0f;
    };

    static bool finiteSample(Sample value) noexcept
    {
        // Inspect the IEEE-754 exponent so this works with MSVC /fp:fast too.
        if constexpr (std::is_same_v<Sample, float>)
            return (std::bit_cast<std::uint32_t>(value) & 0x7f800000u) != 0x7f800000u;
        else
            return (std::bit_cast<std::uint64_t>(value) & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
    }

    static double polyBlep(double t, double dt) noexcept
    {
        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0;
        }
        if (t > 1.0 - dt)
        {
            t = (t - 1.0) / dt;
            return t + t + t * t + 1.0;
        }
        return 0.0;
    }

    static double renderWave(int wave, double phase, double dt) noexcept
    {
        switch (wave)
        {
            case waveSquare:
            {
                const double naive = phase < 0.5 ? 1.0 : -1.0;
                const double shifted = phase + 0.5 >= 1.0 ? phase - 0.5 : phase + 0.5;
                return naive + polyBlep(phase, dt) - polyBlep(shifted, dt);
            }
            case waveSaw:
                return 2.0 * phase - 1.0 - polyBlep(phase, dt);
            case waveSine:
                return std::sin(juce::MathConstants<double>::twoPi * phase);
            case waveTriangle:
            default:
                return phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase;
        }
    }

    double nextNoiseSample() noexcept
    {
        // xorshift32 (Marsaglia): fixed seed reset in prepare(), no rand().
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        const auto bits = static_cast<double>((noiseState >> 9) & 0x7FFFFFu);
        return bits / 8388607.0 * 2.0 - 1.0;
    }

    Sample quantise(Sample value) const noexcept
    {
        const Sample scaled = std::round(value * quantiseHalfLevels) / quantiseHalfLevels;
        return finiteSample(scaled) ? scaled : Sample(0);
    }

    std::array<Voice, voiceCount> voices;
    std::array<float, 16> pitchBend {};
    Settings currentSettings;
    juce::ADSR::Parameters lastEnvelopeParameters { 0.0f, 0.0f, 0.0f, 0.0f };
    juce::SmoothedValue<Sample> cutoffSmoothed;
    juce::SmoothedValue<Sample> resonanceSmoothed;
    juce::SmoothedValue<Sample> masterSmoothed;
    double sampleRate = 44100.0;
    double wowPhase = 0.0;
    double flutterPhase = 0.0;
    double wowCents = 0.0;
    std::uint32_t noiseState = 0x2545F491u;
    Sample noiseGain = Sample(0);
    bool crushEnabled = false;
    Sample quantiseHalfLevels = Sample(1);
    int holdSamples = 1;
    int holdCounter = 0;
    bool holdPrimed = false;
    Sample heldLeft = Sample(0);
    Sample heldRight = Sample(0);
    std::uint64_t ageCounter = 0;
    bool settingsKnown = false;
};

} // namespace crystal_lofi
