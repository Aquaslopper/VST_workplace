#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace sunset
{
constexpr int stationCount = 6;
constexpr int voiceCount = 8;
constexpr float maxFilterCutoffFactor = 0.45f; // of sample rate (AGENTS.md §7)
constexpr float maxModIndex = 2.0f;            // modulator index depth at 100% Amount, in cycles (DESIGN.md)
constexpr float bendRangeSemitones = 2.0f;     // GM default, fixed (DESIGN.md)
constexpr float voiceTrim = 0.75f;             // headroom for the summed master FX (DESIGN.md gain staging)

// Station kinds: 0/1 are a 2-operator FM pair (DX7 E.PIANO recipe), 2..5 are
// band-limited analog shapes. Chip Square and Sine Lead are single-oscillator
// and ignore the Detune knob (DESIGN.md).
constexpr bool isFmStation(int station) noexcept { return station <= 1; }
constexpr bool isDualOscStation(int station) noexcept { return station == 2 || station == 4; }

// Frequency ratio of the modulator to the carrier, selectable 1:2 .. 14:1.
constexpr std::array<float, 6> fmRatios { 0.5f, 1.0f, 2.0f, 3.0f, 7.0f, 14.0f };

// Mip-mapped band-limited saw / square / triangle, adapted from
// archive/R6Synth/source/BandlimitedWaveforms.h (tables built once off the
// audio thread; each band holds only harmonics below its limit).
class VoiceTables
{
public:
    static constexpr int size = 2048;
    static constexpr int bands = 10; // 1 .. 512 harmonics
    static constexpr int shapes = 3; // saw, square, triangle

    VoiceTables()
    {
        constexpr double pi = std::numbers::pi_v<double>;
        for (int sample = 0; sample < size; ++sample)
        {
            const double angle = 2.0 * pi * sample / size;
            const double sine = std::sin(angle), cosine = std::cos(angle);
            double sn = 0.0, cn = 1.0;
            double saw = 0.0, square = 0.0, triangle = 0.0;
            int band = 0;
            for (int harmonic = 1; harmonic <= 512; ++harmonic)
            {
                const double nextSin = sn * cosine + cn * sine;
                cn = cn * cosine - sn * sine;
                sn = nextSin;
                const double n = static_cast<double>(harmonic);
                saw += -2.0 / pi * sn / n;
                if ((harmonic & 1) != 0)
                {
                    square += 4.0 / pi * sn / n;
                    triangle += 8.0 / (pi * pi) * (((harmonic & 3) == 1) ? 1.0 : -1.0) * sn / (n * n);
                }
                if (harmonic == (1 << band))
                {
                    const auto b = static_cast<size_t>(band++);
                    const auto i = static_cast<size_t>(sample);
                    table[0][b][i] = static_cast<float>(saw);
                    table[1][b][i] = static_cast<float>(square);
                    table[2][b][i] = static_cast<float>(triangle);
                }
            }
        }
        for (auto& shape : table)
            for (auto& band : shape)
                band[size] = band[0];
    }

    template <typename Sample>
    Sample sample(int shape, int band, Sample phase) const noexcept
    {
        const auto position = (phase + Sample(std::numbers::pi_v<double>))
                            * Sample(size / (2.0 * std::numbers::pi_v<double>));
        const auto index = static_cast<int>(position);
        const auto i = static_cast<size_t>(index < 0 ? 0 : (index >= size ? size - 1 : index));
        const auto fraction = std::clamp(position - Sample(i), Sample(0), Sample(1));
        const auto& values = table[static_cast<size_t>(shape)][static_cast<size_t>(band)];
        return Sample(values[i]) + fraction * Sample(values[i + 1] - values[i]);
    }

    static int bandFor(double sampleRate, double frequency) noexcept
    {
        const double allowed = sampleRate * 0.45 / frequency;
        int band = 0;
        while (band < bands - 1 && (1 << (band + 1)) <= allowed) ++band;
        return band;
    }

private:
    std::array<std::array<std::array<float, size + 1>, bands>, shapes> table {};
};

// Per-block parameter snapshot; written by the audio thread, read by voices
// on the same thread. Sources of truth are the cached atomic parameters.
struct Snapshot
{
    int station = 0;
    int fmRatio = 5;
    float fmAmount = 0.45f;   // 0..1 -> modulator index depth 0..maxModIndex
    float fmDecayMs = 240.0f;
    float cutoffHz = 12000.0f;
    float resonance = 0.71f;
    float envAmount = 0.25f;  // 0..1 -> up to +3 octaves with the amp envelope
    float detuneCents = 0.0f;
    float attackMs = 3.0f, decayMs = 400.0f, sustain = 0.7f, releaseMs = 600.0f;
};

class Sound final : public juce::SynthesiserSound
{
public:
    bool appliesToNote(int) override { return true; }
    bool appliesToChannel(int) override { return true; }
};

class Voice final : public juce::SynthesiserVoice
{
public:
    explicit Voice(const VoiceTables& tablesRef) noexcept
        : tables(tablesRef) {}

    void setSnapshot(const Snapshot* s) noexcept { snapshot = s; }

    void prepare(double sampleRate)
    {
        sampleRateHz = sampleRate;
        adsr.setSampleRate(sampleRate);
        filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        filter.prepare({ sampleRate, 512u, 2u });
        filter.reset();
        fmIndexState = 0.0;
        resetOscillators();
    }

    void resetState()
    {
        adsr.reset();
        filter.reset();
        fmIndexState = 0.0;
        resetOscillators();
    }

    bool canPlaySound(juce::SynthesiserSound*) override { return true; }

    void startNote(int midiNoteNumber, float velocity,
                   juce::SynthesiserSound*, int currentPitchWheelPosition) override
    {
        const auto& p = *snapshot;
        station = juce::jlimit(0, stationCount - 1, p.station);
        noteHz = 440.0 * std::pow(2.0, (midiNoteNumber - 69) / 12.0);
        bendSemitones = juce::jlimit(-8192, 8192, currentPitchWheelPosition - 8192)
                        * (bendRangeSemitones / 8192.0);
        updateFrequencies();

        juce::ADSR::Parameters env;
        env.attack = juce::jmax(0.0005f, p.attackMs * 0.001f);
        env.decay = juce::jmax(0.001f, p.decayMs * 0.001f);
        env.sustain = juce::jlimit(0.0f, 1.0f, p.sustain);
        env.release = juce::jmax(0.001f, p.releaseMs * 0.001f);
        adsr.setParameters(env);
        adsr.noteOn();

        // Harder playing = louder everywhere, brighter on FM stations (DX7
        // velocity -> modulator level). The trim leaves headroom for the
        // summed chorus/reverb stages so defaults never reach the output guard.
        ampGain = voiceTrim * (0.4f + 0.6f * juce::jlimit(0.0f, 1.0f, velocity));
        velocityIndexScale = 0.3f + 0.7f * juce::jlimit(0.0f, 1.0f, velocity);
        fmIndexState = 1.0;
        const auto decaySeconds = juce::jlimit(0.01f, 2.0f, p.fmDecayMs * 0.001f);
        fmDecayCoef = std::exp(-1.0 / (decaySeconds * sampleRateHz));
    }

    void stopNote(float, bool allowTailOff) override
    {
        if (allowTailOff)
        {
            adsr.noteOff();
        }
        else
        {
            adsr.reset();
            releaseVoice();
        }
    }

    void pitchWheelMoved(int wheelValue) override
    {
        bendSemitones = juce::jlimit(-8192, 8192, wheelValue - 8192) * (bendRangeSemitones / 8192.0);
        updateFrequencies();
    }

    void controllerMoved(int, int) override {}

    void renderNextBlock(juce::AudioBuffer<float>& output, int startSample, int numSamples) override
    {
        render(output, startSample, numSamples);
    }

    // Double-precision hosts run the same engine, widened at IO.
    void renderNextBlock(juce::AudioBuffer<double>& output, int startSample, int numSamples) override
    {
        render(output, startSample, numSamples);
    }

private:
    template <typename Sample>
    void render(juce::AudioBuffer<Sample>& output, int startSample, int numSamples)
    {
        if (!isVoiceActive() || numSamples <= 0) return;
        const auto& p = *snapshot;
        const bool stereo = output.getNumChannels() > 1;
        auto* outL = output.getWritePointer(0, startSample);
        auto* outR = stereo ? output.getWritePointer(1, startSample) : nullptr;

        const int shape = stationShape();
        const int band = VoiceTables::bandFor(sampleRateHz, noteHz);
        const bool dual = isDualOscStation(station) && p.detuneCents > 0.0f;
        const double cutoffCeiling = sampleRateHz * maxFilterCutoffFactor;
        const double fmDepth = maxModIndex * juce::jlimit(0.0f, 1.0f, p.fmAmount)
                               * velocityIndexScale;
        const double envelopeOctaves = 3.0 * juce::jlimit(0.0f, 1.0f, p.envAmount);
        filter.setResonance(juce::jlimit(0.71, 8.0, static_cast<double>(p.resonance)));

        for (int i = 0; i < numSamples; ++i)
        {
            const Sample env = adsr.getNextSample();
            if (!isSignalBounded(env))
            {
                resetState();
                releaseVoice();
                return;
            }

            Sample l = 0.0, r = 0.0;
            if (isFmStation(station))
            {
                fmIndexState *= fmDecayCoef;
                modPhase = wrap(modPhase + modDeltaPhase);
                const double mod = std::sin(juce::MathConstants<double>::twoPi * modPhase);
                carrierPhase = wrap(carrierPhase
                                    + carrierDeltaPhase * (1.0 + fmDepth * fmIndexState * mod));
                const Sample wave = static_cast<Sample>(
                    std::sin(juce::MathConstants<double>::twoPi * carrierPhase));
                l = r = wave;
            }
            else
            {
                mainPhase = wrap(mainPhase + mainDeltaPhase);
                const Sample wave = tables.sample(shape, band, static_cast<Sample>(mainPhase));
                if (dual)
                {
                    detPhase = wrap(detPhase + detDeltaPhase);
                    const Sample wave2 = tables.sample(shape, band, static_cast<Sample>(detPhase));
                    // The detuned pair leans apart on the stereo stage.
                    l = static_cast<Sample>(0.85) * wave + static_cast<Sample>(0.15) * wave2;
                    r = static_cast<Sample>(0.15) * wave + static_cast<Sample>(0.85) * wave2;
                }
                else
                {
                    l = r = wave;
                }
            }

            // Per-sample envelope-driven low pass: cutoff lifted up to 3 octaves.
            const double cutoff = std::min(
                cutoffCeiling,
                std::max(20.0, static_cast<double>(p.cutoffHz)
                                   * std::exp2(envelopeOctaves * static_cast<double>(env))));
            filter.setCutoffFrequency(cutoff);
            Sample filteredL = static_cast<Sample>(filter.processSample(0, static_cast<double>(l)));
            Sample filteredR = filteredL;
            if (stereo)
                filteredR = static_cast<Sample>(filter.processSample(1, static_cast<double>(r)));
            if (!isSignalBounded(filteredL) || !isSignalBounded(filteredR))
            {
                filter.reset();
                filteredL = filteredR = Sample(0);
            }

            const Sample gain = static_cast<Sample>(ampGain) * env;
            outL[i] += filteredL * gain;
            if (outR != nullptr) outR[i] += filteredR * gain;
        }

        if (!adsr.isActive())
        {
            resetState();
            releaseVoice();
        }
    }

    static bool isSignalBounded(float v) noexcept
    {
        return v >= -100.0f && v <= 100.0f; // magnitude guard (/fp:fast safe, AGENTS §7)
    }

    static bool isSignalBounded(double v) noexcept
    {
        return v >= -100.0 && v <= 100.0;
    }

    static double wrap(double phase) noexcept
    {
        phase -= std::floor(phase);
        return phase;
    }

    int stationShape() const noexcept
    {
        // VoiceTables shapes: 0 saw, 1 square, 2 triangle.
        if (station == 2) return 0; // Brass Saw
        if (station == 3) return 1; // Chip Square
        if (station == 4) return 2; // Glass Tri
        return 0;
    }

    void updateFrequencies()
    {
        const double hz = noteHz * std::exp2(bendSemitones / 12.0);
        const double delta = juce::jlimit(1e-6, 0.5, hz / sampleRateHz);
        if (isFmStation(station))
        {
            carrierDeltaPhase = delta;
            const double ratio = fmRatios[static_cast<size_t>(
                juce::jlimit(0, 5, snapshot->fmRatio))];
            modDeltaPhase = juce::jlimit(1e-6, 0.5, delta * ratio);
        }
        else
        {
            mainDeltaPhase = delta;
            const double detuned = hz * std::exp2(snapshot->detuneCents / 1200.0);
            detDeltaPhase = juce::jlimit(1e-6, 0.5, detuned / sampleRateHz);
        }
    }

    void resetOscillators()
    {
        carrierPhase = modPhase = mainPhase = detPhase = 0.0;
    }

    void releaseVoice() { clearCurrentNote(); }

    const VoiceTables& tables;
    const Snapshot* snapshot = nullptr;
    juce::ADSR adsr;
    juce::dsp::StateVariableTPTFilter<double> filter;

    double sampleRateHz = 44100.0;
    double noteHz = 440.0, bendSemitones = 0.0;
    double carrierPhase = 0.0, modPhase = 0.0, mainPhase = 0.0, detPhase = 0.0;
    double carrierDeltaPhase = 0.0, modDeltaPhase = 0.0, mainDeltaPhase = 0.0, detDeltaPhase = 0.0;
    double fmIndexState = 0.0, fmDecayCoef = 0.0;
    float ampGain = 1.0f, velocityIndexScale = 1.0f;
    int station = 0;
};

// Custom chorus with a tanh soft-clipper on the feedback product inside the
// delay loop (AGENTS.md §7: every feedback path MUST carry an in-loop
// saturator; the stock juce::dsp::Chorus does not expose that point).
// Feedback gain is used as given (a parameter means what it says); the
// static tanh bounds the circulating product so the loop can never run away
// regardless of setting, automation, or sample-rate change.
template <typename SampleType>
class SoftClipChorus : public juce::dsp::ProcessorBase
{
public:
    SoftClipChorus() noexcept
    {
        delayLine.setMaximumDelayInSamples(4096);
    }

    void prepare(const juce::dsp::ProcessSpec& spec) override
    {
        sampleRate = spec.sampleRate;
        const int maxDelaySamples = static_cast<int>(sampleRate * maxDelaySec) + 2;
        delayLine.setMaximumDelayInSamples(maxDelaySamples);
        delayLine.prepare(spec);
        delayLine.reset();
        lfoPhaseL = 0.0;
        lfoPhaseR = 0.25; // quadrature offset for stereo spread
    }

    void reset() override
    {
        delayLine.reset();
    }

    void process(const juce::dsp::ProcessContextReplacing<SampleType>& context) override
    {
        auto& block = context.getOutputBlock();
        const auto numChannels = static_cast<int>(block.getNumChannels());
        const auto numSamples = static_cast<int>(block.getNumSamples());

        const double ratePerSample = lfoFreqHz / sampleRate;
        const double centreSamples = centreDelayMs * 0.001 * sampleRate;
        const double modSamples = depthNorm * maxModDelaySec * sampleRate;
        const int maxDelay = delayLine.getMaximumDelayInSamples();

        double phaseL = lfoPhaseL;
        double phaseR = lfoPhaseR;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            auto* samples = block.getChannelPointer(ch);
            double phase = (ch == 0) ? phaseL : phaseR;

            for (int i = 0; i < numSamples; ++i)
            {
                const SampleType input = samples[i];

                // Sine LFO — cheap and bounded; phase wraps to [0,1).
                const SampleType lfo = static_cast<SampleType>(
                    std::sin(juce::MathConstants<double>::twoPi * phase));
                phase += ratePerSample;
                if (phase >= 1.0) phase -= 1.0;

                // Modulated delay in samples, clamped to legal window.
                int delaySamples = static_cast<int>(centreSamples + static_cast<double>(lfo) * modSamples);
                delaySamples = juce::jlimit(1, maxDelay, delaySamples);

                // Read the circulating (feedback) sample.
                const SampleType delayed = delayLine.popSample(ch, delaySamples, true);

                // === In-loop soft clipper (AGENTS §7 / DSP_RULES §2) ===
                const SampleType feedbackProduct = delayed * static_cast<SampleType>(feedbackGainNorm);
                const SampleType clippedFeedback = std::tanh(feedbackProduct);
                // === end in-loop soft clip ===

                // Write input + clipped feedback back into the delay line.
                delayLine.pushSample(ch, input + clippedFeedback);

                // Dry/wet mix — exact-at-the-ends: mix=0 is bit-exact dry.
                samples[i] = input * (static_cast<SampleType>(1.0) - static_cast<SampleType>(mixNorm))
                           + delayed * static_cast<SampleType>(mixNorm);
            }

            if (ch == 0) phaseL = phase;
            else phaseR = phase;
        }
    }

    // API matches juce::dsp::Chorus so call sites are unchanged.
    void setRate(SampleType hz) noexcept { lfoFreqHz = static_cast<double>(hz); }
    void setDepth(SampleType normalized0to1) noexcept { depthNorm = static_cast<double>(juce::jlimit(SampleType(0.0), SampleType(1.0), normalized0to1)); }
    void setMix(SampleType normalized0to1) noexcept { mixNorm = static_cast<double>(juce::jlimit(SampleType(0.0), SampleType(1.0), normalized0to1)); }
    void setFeedback(SampleType gain0to1) noexcept { feedbackGainNorm = static_cast<double>(juce::jlimit(SampleType(0.0), SampleType(1.0), gain0to1)); }
    void setCentreDelay(SampleType ms) noexcept { centreDelayMs = static_cast<double>(juce::jlimit(SampleType(0.0), SampleType(50.0), ms)); }

private:
    juce::dsp::DelayLine<SampleType, juce::dsp::DelayLineInterpolationTypes::Linear> delayLine;

    double sampleRate = 44100.0;
    double lfoFreqHz = 0.6;
    double lfoPhaseL = 0.0;
    double lfoPhaseR = 0.25;
    double depthNorm = 0.35;
    double mixNorm = 0.4;
    double feedbackGainNorm = 0.15; // hardcoded, well below unity
    double centreDelayMs = 25.0;

    static constexpr double maxDelaySec = 0.05;
    static constexpr double maxModDelaySec = 0.005;
};
} // namespace sunset
