#pragma once

// Prism's small, allocation-free additive voice core. Each discontinuous
// waveform is represented by its Fourier series and truncated below Nyquist;
// unlike a naive saw/square oscillator, this does not alias harmonics above
// the output rate. The JUCE processor supplies filtering and effects.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace Prism
{
inline constexpr double pi = 3.1415926535897932384626433832795;
inline constexpr int maxHarmonics = 48;
inline constexpr int voiceCount = 8;

enum class EnvelopeStage : uint8_t { idle, attack, decay, sustain, release };

struct Envelope
{
    EnvelopeStage stage = EnvelopeStage::idle;
    double level = 0.0;

    void reset() noexcept { stage = EnvelopeStage::idle; level = 0.0; }
    void noteOn() noexcept { stage = EnvelopeStage::attack; }
    void noteOff() noexcept
    {
        if (stage != EnvelopeStage::idle)
            stage = EnvelopeStage::release;
    }

    double process(double sampleRate, double attack, double decay,
                   double sustain, double release) noexcept
    {
        const double dt = 1.0 / std::max(8000.0, sampleRate);
        switch (stage)
        {
            case EnvelopeStage::idle: return 0.0;
            case EnvelopeStage::attack:
                level += dt / std::max(0.001, attack);
                if (level >= 1.0) { level = 1.0; stage = EnvelopeStage::decay; }
                break;
            case EnvelopeStage::decay:
            {
                const double coefficient = 1.0 - std::exp(-5.0 * dt / std::max(0.001, decay));
                level += (sustain - level) * coefficient;
                if (std::abs(level - sustain) < 1.0e-5)
                { level = sustain; stage = EnvelopeStage::sustain; }
                break;
            }
            case EnvelopeStage::sustain: level = sustain; break;
            case EnvelopeStage::release:
            {
                const double coefficient = 1.0 - std::exp(-5.0 * dt / std::max(0.001, release));
                level += (0.0 - level) * coefficient;
                if (level < 1.0e-5) reset();
                break;
            }
        }
        return level;
    }
};

struct Voice
{
    bool active = false;
    bool keyDown = false;
    bool sustained = false;
    int note = -1;
    uint64_t age = 0;
    double velocity = 0.0;
    double frequency = 440.0;
    double targetFrequency = 440.0;
    double phaseA = 0.0;
    double phaseB = 0.0;
    double phaseSub = 0.0;
    double fade = 1.0;
    Envelope ampEnv;
    Envelope filterEnv;

    void reset() noexcept
    {
        active = keyDown = sustained = false;
        note = -1;
        age = 0;
        velocity = 0.0;
        frequency = targetFrequency = 440.0;
        phaseA = phaseB = phaseSub = 0.0;
        fade = 1.0;
        ampEnv.reset();
        filterEnv.reset();
    }

    void start(int midiNote, double noteVelocity, double hz, bool glide) noexcept
    {
        const bool wasActive = active;
        note = midiNote;
        velocity = std::clamp(noteVelocity, 0.0, 1.0);
        targetFrequency = hz;
        if (!wasActive || !glide)
            frequency = hz;
        active = keyDown = true;
        sustained = false;
        fade = 0.0;
        ampEnv.noteOn();
        filterEnv.noteOn();
    }

    void release() noexcept
    {
        keyDown = sustained = false;
        ampEnv.noteOff();
        filterEnv.noteOff();
    }
};

inline double midiToHz(double note) noexcept
{
    return 440.0 * std::exp2((note - 69.0) / 12.0);
}

inline double wrapPhase(double phase) noexcept
{
    phase -= std::floor(phase);
    return phase < 0.0 ? phase + 1.0 : phase;
}

inline uint32_t nextNoise(uint32_t& state) noexcept
{
    if (state == 0) state = 0xA341316Cu;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// Wave ids: 0 sine, 1 triangle, 2 saw, 3 pulse. Harmonics above Nyquist or
// the fixed CPU ceiling are omitted. Output is normalized to a useful level.
inline double oscillator(int wave, double phase, double frequency,
                         double sampleRate, double pulseWidth) noexcept
{
    phase = wrapPhase(phase);
    if (wave == 0)
        return std::sin(2.0 * pi * phase);

    const int nyquistLimit = std::max(1, static_cast<int>(0.45 * sampleRate /
                                                         std::max(1.0, frequency)));
    const int harmonics = std::min(maxHarmonics, nyquistLimit);
    double output = 0.0;
    const double pw = std::clamp(pulseWidth, 0.05, 0.95);
    const double fundamental = 2.0 * pi * phase;
    const double recurrence = 2.0 * std::cos(fundamental);
    double sineNm2 = 0.0;
    double sineNm1 = std::sin(fundamental);
    double cosineNm2 = 0.0;
    double cosineNm1 = std::cos(fundamental);

    for (int n = 1; n <= harmonics; ++n)
    {
        const double harmonicSine = sineNm1;
        const double harmonicCosine = cosineNm1;
        const double nextSine = recurrence * sineNm1 - sineNm2;
        const double nextCosine = recurrence * cosineNm1 - cosineNm2;
        sineNm2 = sineNm1;
        sineNm1 = nextSine;
        cosineNm2 = cosineNm1;
        cosineNm1 = nextCosine;

        const double harmonicNyquistRatio = n * frequency / (0.5 * sampleRate);
        if (harmonicNyquistRatio >= 0.45)
            continue;
        const double edge = harmonicNyquistRatio <= 0.36 ? 1.0
            : 0.5 + 0.5 * std::cos(pi * (harmonicNyquistRatio - 0.36) / 0.09);

        double sineAmplitude = 0.0;
        double cosineAmplitude = 0.0;
        switch (wave)
        {
            case 1: // Triangle: odd harmonics, alternating 1/n^2
                if ((n & 1) == 0) continue;
                sineAmplitude = 8.0 / (pi * pi * n * n) * (((n - 1) / 2) & 1 ? -1.0 : 1.0);
                break;
            case 2: // Saw: alternating 1/n
                sineAmplitude = 2.0 / (pi * n) * ((n & 1) ? 1.0 : -1.0);
                break;
            default: // Variable-width bipolar pulse; the DC term is excluded.
                cosineAmplitude = 2.0 * std::sin(2.0 * pi * n * pw) / (pi * n);
                sineAmplitude = 2.0 * (1.0 - std::cos(2.0 * pi * n * pw)) / (pi * n);
                break;
        }
        output += edge * (sineAmplitude * harmonicSine + cosineAmplitude * harmonicCosine);
    }

    // Fourier-series amplitudes have different RMS values; compensate gently
    // so oscillator level remains predictable when changing the wave selector.
    return output * (wave == 1 ? 1.72 : 1.18);
}

struct OscillatorParams
{
    int waveA = 2;
    int waveB = 1;
    double tuneA = 0.0;
    double tuneB = 7.0;
    double fineB = -4.0;
    double levelA = 0.72;
    double levelB = 0.45;
    double subLevel = 0.12;
    int subOctaves = 1;
    double pulseWidth = 0.5;
    bool ring = false;
    double ampAttack = 0.008;
    double ampDecay = 0.28;
    double ampSustain = 0.72;
    double ampRelease = 0.24;
    double filterAttack = 0.015;
    double filterDecay = 0.45;
    double filterSustain = 0.3;
    double filterRelease = 0.3;
};

struct VoiceOutput
{
    double sample = 0.0;
    double filterEnvelope = 0.0;
};

inline VoiceOutput renderVoice(Voice& voice, const OscillatorParams& p,
                               double sampleRate, double pitchBendSemitones,
                               double lfoPitchSemitones, double pulseModulation,
                               double portamentoSeconds) noexcept
{
    if (!voice.active)
        return {};

    const double sr = std::max(8000.0, sampleRate);
    const double glideSeconds = std::clamp(portamentoSeconds, 0.0, 2.0);
    if (glideSeconds <= 0.0)
        voice.frequency = voice.targetFrequency;
    else
    {
        const double coefficient = 1.0 - std::exp(-1.0 / (sr * glideSeconds));
        voice.frequency += (voice.targetFrequency - voice.frequency) * coefficient;
    }
    const double baseHz = std::clamp(voice.frequency * std::exp2(pitchBendSemitones / 12.0), 1.0, sr * 0.4);
    const double hzA = std::clamp(baseHz * std::exp2((p.tuneA + lfoPitchSemitones) / 12.0), 1.0, sr * 0.4);
    const double hzB = std::clamp(baseHz * std::exp2((p.tuneB + p.fineB / 100.0 + lfoPitchSemitones) / 12.0), 1.0, sr * 0.4);
    const double pulse = std::clamp(p.pulseWidth + pulseModulation, 0.05, 0.95);

    const double a = oscillator(p.waveA, voice.phaseA, hzA, sr, pulse);
    const double b = oscillator(p.waveB, voice.phaseB, hzB, sr, pulse);
    const int subShift = std::clamp(p.subOctaves, 1, 3) * 12;
    const double subHz = std::clamp(baseHz * std::exp2(-subShift / 12.0), 1.0, sr * 0.4);
    const double sub = std::sin(2.0 * pi * voice.phaseSub);
    const double mixed = p.ring ? a * b * 1.4 : a * p.levelA + b * p.levelB;

    const double amp = voice.ampEnv.process(sr, p.ampAttack, p.ampDecay,
                                             p.ampSustain, p.ampRelease);
    const double filterEnv = voice.filterEnv.process(sr, p.filterAttack, p.filterDecay,
                                                      p.filterSustain, p.filterRelease);
    const double fadeStep = 1.0 / std::max(1.0, sr * 0.004);
    voice.fade = std::min(1.0, voice.fade + fadeStep);
    const double sample = (mixed + sub * p.subLevel) * amp * voice.velocity * voice.fade;

    voice.phaseA = wrapPhase(voice.phaseA + hzA / sr);
    voice.phaseB = wrapPhase(voice.phaseB + hzB / sr);
    voice.phaseSub = wrapPhase(voice.phaseSub + subHz / sr);
    if (voice.ampEnv.stage == EnvelopeStage::idle)
        voice.active = false;
    return { sample, filterEnv };
}
} // namespace Prism
