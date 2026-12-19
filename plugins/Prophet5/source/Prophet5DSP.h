#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace prophet5
{

inline constexpr int kNumVoices = 5;
inline constexpr int kScopeSize = 128;
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;
inline constexpr double kC4Hz = 261.6255653005986;

struct SynthParams
{
    // Oscillator A
    float oscAFreqSemi = 0.0f;    // -24 .. +24
    bool oscASaw = true;
    bool oscAPulse = false;
    float oscAPW = 0.5f;          // 0.05 .. 0.95
    bool oscASync = false;

    // Oscillator B
    float oscBFreqSemi = 0.0f;    // -24 .. +24
    float oscBFineCents = 6.0f;   // -100 .. +100
    bool oscBSaw = true;
    bool oscBTri = false;
    bool oscBPulse = false;
    float oscBPW = 0.5f;          // 0.05 .. 0.95
    bool oscBLoFreq = false;
    bool oscBKeyTrack = true;

    // Mixer & Glide
    float mixOscA = 0.78f;        // 0 .. 1
    float mixOscB = 0.72f;        // 0 .. 1
    float mixNoise = 0.0f;        // 0 .. 1
    float glideSec = 0.0f;        // 0 .. 2.0

    // Poly-Mod
    float polyModFilEnv = 0.0f;   // 0 .. 1
    float polyModOscB = 0.0f;     // 0 .. 1
    bool polyDestFreqA = false;
    bool polyDestPWA = false;
    bool polyDestFilter = false;

    // LFO / Wheel-Mod
    float lfoFreqHz = 3.5f;       // 0.1 .. 25.0
    int lfoWave = 1;              // 0=Saw, 1=Triangle, 2=Square
    float lfoAmount = 0.0f;       // 0 .. 1
    bool lfoDestFreqA = false;
    bool lfoDestFreqB = false;
    bool lfoDestPWA = false;
    bool lfoDestPWB = false;
    bool lfoDestFilter = false;

    // Filter + Filter Envelope
    float cutoffHz = 2800.0f;     // 20 .. 18000
    float resonance = 0.18f;      // 0 .. 1
    float filterEnvAmt = 0.35f;   // -1 .. +1
    float filterKeyTrack = 0.5f;  // 0 .. 1
    float filAttack = 0.015f;     // 0.002 .. 5.0
    float filDecay = 0.45f;       // 0.005 .. 8.0
    float filSustain = 0.35f;     // 0 .. 1
    float filRelease = 0.35f;     // 0.005 .. 8.0

    // Amplifier Envelope
    float ampAttack = 0.008f;     // 0.002 .. 5.0
    float ampDecay = 0.35f;       // 0.005 .. 8.0
    float ampSustain = 0.78f;     // 0 .. 1
    float ampRelease = 0.32f;     // 0.005 .. 8.0
    float velocitySens = 0.35f;   // 0 .. 1

    // Master & Voice Mode
    bool unison = false;
    float unisonDetune = 0.22f;   // 0 .. 1
    float vintageDrift = 0.25f;   // 0 .. 1
    float masterTuneCents = 0.0f; // -100 .. +100
    float masterVolume = 0.75f;   // 0 .. 1
};

// Bitwise finite check: unlike std::isfinite, this is not optimised away by
// MSVC's /fp:fast release setting.
inline bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

inline double sanitizeParam(double x, double lo, double hi, double fallback) noexcept
{
    return finiteValue(x) ? std::clamp(x, lo, hi) : fallback;
}

inline double sanitizeSampleRate(double sr) noexcept
{
    return (finiteValue(sr) && sr > 0.0) ? std::max(8000.0, sr) : 44100.0;
}

inline double wrap01(double phase) noexcept
{
    if (!finiteValue(phase))
        return 0.0;
    phase -= std::floor(phase);
    return phase < 0.0 ? phase + 1.0 : phase;
}

inline uint32_t xorshift32(uint32_t& state) noexcept
{
    if (state == 0u)
        state = 0x9E3779B9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

// Residual for a height-+2 upward discontinuity (half-amplitude = 1) at phase t=0.
inline double polyBlep(double t, double dt) noexcept
{
    if (!finiteValue(t) || !finiteValue(dt) || dt <= 0.0 || dt >= 0.5)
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

// Integrated PolyBLEP (PolyBLAMP) for a unit slope change (Delta_m = +1) at phase t=0.
inline double polyBlamp(double t, double dt) noexcept
{
    if (!finiteValue(t) || !finiteValue(dt) || dt <= 0.0 || dt >= 0.5)
        return 0.0;
    if (t < dt)
    {
        const double u = 1.0 - t / dt;
        return (dt / 6.0) * u * u * u;
    }
    if (t > 1.0 - dt)
    {
        const double u = 1.0 + (t - 1.0) / dt;
        return (dt / 6.0) * u * u * u;
    }
    return 0.0;
}

// Analog RC ADSR envelope calibrated to exact physical time constants:
// - Attack charges toward 1.18 with tau = T / ln(1.18 / 0.18), reaching 1.0 at T.
// - Decay and Release obey true RT60 exponential law: tau = T / ln(1000),
//   reaching -60 dB (0.001) at knob time T.
class AnalogEnvelope
{
public:
    enum class Stage { Idle, Attack, Decay, Sustain, Release };

    void prepare(double sr) noexcept
    {
        sampleRate = sanitizeSampleRate(sr);
    }

    void reset() noexcept
    {
        stage = Stage::Idle;
        level = 0.0;
    }

    void noteOn() noexcept
    {
        stage = Stage::Attack;
    }

    void noteOff() noexcept
    {
        if (stage != Stage::Idle)
            stage = Stage::Release;
    }

    bool isActive() const noexcept { return stage != Stage::Idle; }
    Stage getStage() const noexcept { return stage; }
    double getLevel() const noexcept { return level; }

    double process(float attackSec, float decaySec, float sustainLvl, float releaseSec, float voiceScale) noexcept
    {
        if (!finiteValue(attackSec) || !finiteValue(decaySec) || !finiteValue(sustainLvl) ||
            !finiteValue(releaseSec) || !finiteValue(voiceScale))
        {
            reset();
            return 0.0;
        }

        const double sus = std::clamp(static_cast<double>(sustainLvl), 0.0, 1.0);
        const double scale = std::clamp(static_cast<double>(voiceScale), 0.5, 2.0);
        const double safeAttack = std::clamp(static_cast<double>(attackSec), 0.002, 5.0);
        const double safeDecay = std::clamp(static_cast<double>(decaySec), 0.005, 8.0);
        const double safeRelease = std::clamp(static_cast<double>(releaseSec), 0.005, 8.0);

        // 1 / ln(1.18 / 0.18) and 1 / ln(1000)
        static constexpr double kAttackTauScale = 1.0 / 1.8803128839009652;
        static constexpr double kRt60TauScale = 1.0 / 6.907755278982137;

        switch (stage)
        {
            case Stage::Idle:
                level = 0.0;
                break;

            case Stage::Attack:
            {
                const double atkTime = std::max(0.0015, safeAttack * scale);
                const double coeff = 1.0 - std::exp(-1.0 / (atkTime * sampleRate * kAttackTauScale));
                level += (1.18 - level) * coeff;
                if (level >= 1.0)
                {
                    level = 1.0;
                    stage = Stage::Decay;
                }
                break;
            }

            case Stage::Decay:
            {
                const double decTime = std::max(0.003, safeDecay * scale);
                const double coeff = 1.0 - std::exp(-1.0 / (decTime * sampleRate * kRt60TauScale));
                level += (sus - level) * coeff;
                if (std::abs(level - sus) < 1.0e-5)
                {
                    level = sus;
                    stage = Stage::Sustain;
                }
                break;
            }

            case Stage::Sustain:
            {
                const double coeff = 1.0 - std::exp(-1.0 / (0.012 * sampleRate));
                level += (sus - level) * coeff;
                break;
            }

            case Stage::Release:
            {
                const double relTime = std::max(0.003, safeRelease * scale);
                const double coeff = 1.0 - std::exp(-1.0 / (relTime * sampleRate * kRt60TauScale));
                level += (0.0 - level) * coeff;
                if (level <= 1.0e-4)
                {
                    level = 0.0;
                    stage = Stage::Idle;
                }
                break;
            }
        }

        if (!finiteValue(level) || level < 0.0 || level > 2.0)
        {
            reset();
            return 0.0;
        }
        return level;
    }

private:
    double sampleRate = 44100.0;
    Stage stage = Stage::Idle;
    double level = 0.0;
};

// 2x oversampled 4-pole nonlinear resonant lowpass filter (SSM2040 / CEM3320 spirit)
class ProphetLadderFilter
{
public:
    void prepare(double sr) noexcept
    {
        sampleRate = sanitizeSampleRate(sr);
        oversampledRate = sampleRate * 2.0;
        reset();
    }

    void reset() noexcept
    {
        s1 = s2 = s3 = s4 = 0.0;
    }

    // Advance a single 2x-oversampled step of the 4-pole nonlinear OTA ladder ODE:
    //   dy1/dt = wc * (tanh(x - k*y4) - tanh(y1))
    //   dy_i/dt = wc * (tanh(y_{i-1}) - tanh(y_i)), i = 2..4
    // Discretized via trapezoidal TPT/ZDF and solved with analytical 4-D Newton-Raphson.
    double processSubSample(double input, double cutoffHz, double resonance) noexcept
    {
        if (!finiteValue(input) || !finiteValue(cutoffHz) || !finiteValue(resonance) ||
            !finiteValue(s1) || !finiteValue(s2) || !finiteValue(s3) || !finiteValue(s4) ||
            std::abs(s1) > 100.0 || std::abs(s2) > 100.0 || std::abs(s3) > 100.0 || std::abs(s4) > 100.0)
        {
            reset();
            return 0.0;
        }

        input = std::clamp(input, -100.0, 100.0);

        const double maxCutoff = std::min(oversampledRate * 0.23, sampleRate * 0.45);
        const double fc = std::clamp(cutoffHz, 16.0, maxCutoff);
        const double g = std::tan(kPi * fc / oversampledRate);
        if (!finiteValue(g))
        {
            reset();
            return 0.0;
        }

        const double k = 4.0 * std::clamp(resonance, 0.0, 1.0);

        double y1 = s1;
        double y2 = s2;
        double y3 = s3;
        double y4 = s4;

        for (int it = 0; it < 8; ++it)
        {
            const double t0 = std::tanh(input - k * y4);
            const double t1 = std::tanh(y1);
            const double t2 = std::tanh(y2);
            const double t3 = std::tanh(y3);
            const double t4 = std::tanh(y4);

            const double d0 = 1.0 - t0 * t0;
            const double d1 = 1.0 - t1 * t1;
            const double d2 = 1.0 - t2 * t2;
            const double d3 = 1.0 - t3 * t3;
            const double d4 = 1.0 - t4 * t4;

            const double F1 = y1 - s1 - g * (t0 - t1);
            const double F2 = y2 - s2 - g * (t1 - t2);
            const double F3 = y3 - s3 - g * (t2 - t3);
            const double F4 = y4 - s4 - g * (t3 - t4);

            const double maxF = std::max(std::max(std::abs(F1), std::abs(F2)),
                                         std::max(std::abs(F3), std::abs(F4)));
            if (maxF < 1.0e-12)
                break;

            const double a1 = 1.0 + g * d1;
            const double a2 = 1.0 + g * d2;
            const double a3 = 1.0 + g * d3;
            const double a4 = 1.0 + g * d4;

            const double p1 = -F1 / a1;
            const double q1 = -(g * k * d0) / a1;
            const double p2 = (-F2 + g * d1 * p1) / a2;
            const double q2 = (g * d1 * q1) / a2;
            const double p3 = (-F3 + g * d2 * p2) / a3;
            const double q3 = (g * d2 * q2) / a3;

            const double dy4 = (-F4 + g * d3 * p3) / (a4 - g * d3 * q3);

            y1 += p1 + q1 * dy4;
            y2 += p2 + q2 * dy4;
            y3 += p3 + q3 * dy4;
            y4 += dy4;
        }

        s1 = 2.0 * y1 - s1;
        s2 = 2.0 * y2 - s2;
        s3 = 2.0 * y3 - s3;
        s4 = 2.0 * y4 - s4;

        if (!finiteValue(y4) || std::abs(y4) > 100.0 ||
            !finiteValue(s1) || !finiteValue(s2) || !finiteValue(s3) || !finiteValue(s4) ||
            std::abs(s1) > 100.0 || std::abs(s2) > 100.0 || std::abs(s3) > 100.0 || std::abs(s4) > 100.0)
        {
            reset();
            return 0.0;
        }
        return y4;
    }

    double process(double input, double cutoffHz, double resonance) noexcept
    {
        const double y0 = processSubSample(input, cutoffHz, resonance);
        const double y1 = processSubSample(input, cutoffHz, resonance);
        const double averaged = 0.5 * (y0 + y1);
        if (!finiteValue(averaged) || std::abs(averaged) > 100.0)
        {
            reset();
            return 0.0;
        }
        return averaged;
    }

private:
    double sampleRate = 44100.0;
    double oversampledRate = 88200.0;
    double s1 = 0.0;
    double s2 = 0.0;
    double s3 = 0.0;
    double s4 = 0.0;
};

class ProphetVoice
{
public:
    void prepare(int idx, double sr) noexcept
    {
        voiceIndex = std::clamp(idx, 0, kNumVoices - 1);
        sampleRate = sanitizeSampleRate(sr);
        filterEnv.prepare(sampleRate);
        ampEnv.prepare(sampleRate);
        filter.prepare(sampleRate);

        static constexpr std::array<float, kNumVoices> kPitchOffsets  { -0.15f,  0.12f, -0.06f,  0.17f, -0.10f };
        static constexpr std::array<float, kNumVoices> kCutoffOffsets {  0.89f,  1.09f,  0.96f,  1.12f,  0.93f };
        static constexpr std::array<float, kNumVoices> kEnvScale      {  0.88f,  1.12f,  0.95f,  1.14f,  0.86f };
        static constexpr std::array<double, kNumVoices> kDriftRates   {  0.18,   0.27,   0.14,   0.31,   0.22 };

        pitchToleranceSemi = kPitchOffsets[static_cast<size_t>(voiceIndex)];
        cutoffTolerance = kCutoffOffsets[static_cast<size_t>(voiceIndex)];
        envTimeScale = kEnvScale[static_cast<size_t>(voiceIndex)];
        driftRateHz = kDriftRates[static_cast<size_t>(voiceIndex)];

        declickTotal = std::clamp(static_cast<int>(sampleRate * 0.0015), 16, 256);
        dcR = std::exp(-kTwoPi * 5.0 / (sampleRate * 2.0));
        reset();
    }

    void reset() noexcept
    {
        noteNumber = -1;
        velocity = 1.0f;
        ageCounter = 0;
        sustainHeld = false;
        phaseA = 0.0;
        phaseB = 0.0;
        prevOscASaw = 0.0;
        prevOscAPulse = 0.0;
        prevOscBSaw = 0.0;
        prevOscBTri = 0.0;
        prevOscBPulse = 0.0;
        hasPrevOsc = false;
        dcX1 = 0.0;
        dcY1 = 0.0;
        currentNoteFreq = 440.0;
        targetNoteFreq = 440.0;
        driftPhase = static_cast<double>(voiceIndex) * 1.25663706;
        noiseState = 0x9E3779B9u + static_cast<uint32_t>(voiceIndex) * 2654435761u;
        lastVoiceOutL = 0.0;
        lastVoiceOutR = 0.0;
        declickL = 0.0;
        declickR = 0.0;
        declickLeft = 0;
        filterEnv.reset();
        ampEnv.reset();
        filter.reset();
    }

    void startNote(int midiNote, float vel, uint64_t age, bool hardResetPhase, double glideFromFreq = -1.0) noexcept
    {
        midiNote = std::clamp(midiNote, 0, 127);
        if (!finiteValue(vel))
            vel = 0.0f;
        vel = std::clamp(vel, 0.0f, 1.0f);

        const double newFreq = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        const bool wasActive = ampEnv.isActive();

        if (!wasActive)
            currentNoteFreq = (finiteValue(glideFromFreq) && glideFromFreq > 0.0) ? glideFromFreq : newFreq;
        else if (noteNumber < 0)
            currentNoteFreq = newFreq;

        noteNumber = midiNote;
        targetNoteFreq = newFreq;
        velocity = vel;
        ageCounter = age;
        sustainHeld = false;

        if (wasActive && hardResetPhase)
        {
            // Voice steal: keep oscillators continuous and crossfade ~1.5 ms to prevent clicks.
            declickL = lastVoiceOutL;
            declickR = lastVoiceOutR;
            declickLeft = declickTotal;
        }
        else if (!wasActive && hardResetPhase)
        {
            phaseA = 0.0;
            phaseB = 0.0;
            prevOscASaw = 0.0;
            prevOscAPulse = 0.0;
            prevOscBSaw = 0.0;
            prevOscBTri = 0.0;
            prevOscBPulse = 0.0;
            hasPrevOsc = false;
            dcX1 = 0.0;
            dcY1 = 0.0;
            filter.reset();
        }

        filterEnv.noteOn();
        ampEnv.noteOn();
    }

    void releaseNote() noexcept
    {
        sustainHeld = false;
        filterEnv.noteOff();
        ampEnv.noteOff();
    }

    void setSustainHeld(bool held) noexcept { sustainHeld = held; }
    bool isSustainHeld() const noexcept { return sustainHeld; }
    bool isActive() const noexcept { return ampEnv.isActive(); }
    bool isReleasing() const noexcept { return ampEnv.getStage() == AnalogEnvelope::Stage::Release; }
    int getNoteNumber() const noexcept { return noteNumber; }
    uint64_t getAge() const noexcept { return ageCounter; }
    double getCurrentNoteFreq() const noexcept { return currentNoteFreq; }

    void renderSample(const SynthParams& p, double lfoVal, double pitchBendSemi,
                      double unisonSpreadFactor, double& outLeft, double& outRight) noexcept
    {
        if (!ampEnv.isActive())
        {
            lastVoiceOutL = 0.0;
            lastVoiceOutR = 0.0;
            declickLeft = 0;
            return;
        }

        if (!finiteValue(currentNoteFreq) || !finiteValue(targetNoteFreq))
        {
            currentNoteFreq = 440.0;
            targetNoteFreq = 440.0;
            phaseA = phaseB = 0.0;
            hasPrevOsc = false;
            filter.reset();
        }

        currentNoteFreq = std::clamp(currentNoteFreq, 8.0, sampleRate * 0.45);
        targetNoteFreq = std::clamp(targetNoteFreq, 8.0, sampleRate * 0.45);

        const double vintageDrift   = sanitizeParam(p.vintageDrift, 0.0, 1.0, 0.0);
        const double polyFilAmt     = sanitizeParam(p.polyModFilEnv, 0.0, 1.0, 0.0);
        const double polyOscBAmt    = sanitizeParam(p.polyModOscB, 0.0, 1.0, 0.0);
        const double masterTune     = sanitizeParam(p.masterTuneCents, -100.0, 100.0, 0.0);
        const double oscBFreqSemi   = sanitizeParam(p.oscBFreqSemi, -24.0, 24.0, 0.0);
        const double oscBFineCents  = sanitizeParam(p.oscBFineCents, -100.0, 100.0, 0.0);
        const double oscBPW         = sanitizeParam(p.oscBPW, 0.05, 0.95, 0.5);
        const double oscAFreqSemi   = sanitizeParam(p.oscAFreqSemi, -24.0, 24.0, 0.0);
        const double oscAPW         = sanitizeParam(p.oscAPW, 0.05, 0.95, 0.5);
        const double mixOscA        = sanitizeParam(p.mixOscA, 0.0, 1.0, 0.0);
        const double mixOscB        = sanitizeParam(p.mixOscB, 0.0, 1.0, 0.0);
        const double mixNoise       = sanitizeParam(p.mixNoise, 0.0, 1.0, 0.0);
        const double cutoffHz       = sanitizeParam(p.cutoffHz, 20.0, 18000.0, 2800.0);
        const double resonance      = sanitizeParam(p.resonance, 0.0, 1.0, 0.0);
        const double filterEnvAmt   = sanitizeParam(p.filterEnvAmt, -1.0, 1.0, 0.0);
        const double filterKeyTrack = sanitizeParam(p.filterKeyTrack, 0.0, 1.0, 0.0);
        const double velocitySens   = sanitizeParam(p.velocitySens, 0.0, 1.0, 0.0);
        const double unisonDetune   = sanitizeParam(p.unisonDetune, 0.0, 1.0, 0.0);
        const double safeLfoVal     = sanitizeParam(lfoVal, -1.0, 1.0, 0.0);
        const double safePitchBend  = sanitizeParam(pitchBendSemi, -12.0, 12.0, 0.0);
        const double safeSpread     = sanitizeParam(unisonSpreadFactor, -2.0, 2.0, 0.0);

        // Exponential pitch glide (constant semitones/sec)
        const double glideSec = sanitizeParam(p.glideSec, 0.0, 2.0, 0.0);
        if (glideSec > 0.001)
        {
            const double glideCoeff = 1.0 - std::exp(-1.0 / (glideSec * sampleRate * 0.25));
            currentNoteFreq *= std::pow(targetNoteFreq / currentNoteFreq, glideCoeff);
        }
        else
        {
            currentNoteFreq = targetNoteFreq;
        }

        // Slow analog thermal drift
        driftPhase = wrap01(driftPhase + driftRateHz / sampleRate);
        const double thermalDriftSemi = std::sin(driftPhase * kTwoPi) * 0.10 * vintageDrift;
        const double staticSlopSemi = static_cast<double>(pitchToleranceSemi) * vintageDrift;
        const float envScale = static_cast<float>(1.0 + (static_cast<double>(envTimeScale) - 1.0) * vintageDrift);

        // Envelopes
        const double fEnv = filterEnv.process(p.filAttack, p.filDecay, p.filSustain, p.filRelease, envScale);
        const double aEnv = ampEnv.process(p.ampAttack, p.ampDecay, p.ampSustain, p.ampRelease, envScale);
        const double polyFilEnv = polyFilAmt * fEnv;

        // Osc B frequency & pulse width
        const double masterSemi = masterTune * 0.01 + safePitchBend + safeSpread;
        const double lfoFreqB = p.lfoDestFreqB ? safeLfoVal * 12.0 : 0.0;
        const double oscBSemi = oscBFreqSemi + oscBFineCents * 0.01 + masterSemi + lfoFreqB
                              + staticSlopSemi * 1.15 - thermalDriftSemi * 0.8;

        double baseFreqB = p.oscBKeyTrack ? currentNoteFreq : kC4Hz;
        if (p.oscBLoFreq)
            baseFreqB *= 0.015;

        const double oversampledRate = sampleRate * 2.0;
        const double rawFreqB = baseFreqB * std::pow(2.0, oscBSemi / 12.0);
        const double freqB = finiteValue(rawFreqB) ? std::clamp(rawFreqB, 0.05, sampleRate * 0.45) : 0.05;
        const double dtB = freqB / oversampledRate;

        const double pwB = std::clamp(oscBPW + (p.lfoDestPWB ? safeLfoVal * 0.40 : 0.0), 0.04, 0.96);
        const double pulseDcB = 2.0 * pwB - 1.0;

        // Filter cutoff tracks continuous currentNoteFreq smoothly during glide
        const double keyTrackOctaves = std::log2(std::max(16.0, currentNoteFreq) / kC4Hz) * filterKeyTrack;
        const double envOctaves = fEnv * filterEnvAmt * 7.5;
        const double lfoFilterOct = p.lfoDestFilter ? safeLfoVal * 3.5 : 0.0;
        const double slopCutoff = 1.0 + (static_cast<double>(cutoffTolerance) - 1.0) * vintageDrift;

        const double lfoFreqA = p.lfoDestFreqA ? safeLfoVal * 12.0 : 0.0;
        const double lfoPWA = p.lfoDestPWA ? safeLfoVal * 0.40 : 0.0;
        const double basePWA = std::clamp(oscAPW + lfoPWA, 0.04, 0.96);

        double filtSum = 0.0;

        for (int os = 0; os < 2; ++os)
        {
            // -----------------------------------------------------------------
            // 1. Advance Osc B (aligned 1-subsample BLEP/BLAMP buffer)
            // -----------------------------------------------------------------
            const double pB0 = phaseB;
            const double nextPhaseB = pB0 + dtB;
            const bool oscBWrapped = nextPhaseB >= 1.0;
            double uB = 0.0;
            double fracB = 0.0;
            if (oscBWrapped)
            {
                uB = (dtB > 0.0) ? std::clamp((1.0 - pB0) / dtB, 0.0, 1.0) : 0.0;
                fracB = 1.0 - uB;
                phaseB = wrap01(nextPhaseB);
            }
            else
            {
                phaseB = nextPhaseB;
            }

            double curSawB = (1.0 - 2.0 * phaseB) + polyBlep(phaseB, dtB);
            double curTriB = 1.0 - 4.0 * std::abs(std::round(phaseB - 0.25) - (phaseB - 0.25));
            curTriB -= 8.0 * polyBlamp(wrap01(phaseB - 0.25), dtB);
            curTriB += 8.0 * polyBlamp(wrap01(phaseB - 0.75), dtB);
            double curPulseB = ((phaseB < pwB) ? 1.0 : -1.0) - pulseDcB;
            curPulseB += polyBlep(phaseB, dtB);
            curPulseB -= polyBlep(wrap01(phaseB - pwB), dtB);

            // Note: on the very first sub-sample after hard reset, phaseB=dtB < 0.5,
            // so look-ahead BLEP correction applies to prevOscB* starting from os=1.
            // To avoid duplicating sample 0, bootstrap prevOsc* at initial phase=0 cleanly.
            if (!hasPrevOsc)
            {
                prevOscBSaw = 1.0 - 2.0 * pB0;
                prevOscBTri = 1.0 - 4.0 * std::abs(std::round(pB0 - 0.25) - (pB0 - 0.25));
                prevOscBPulse = ((pB0 < pwB) ? 1.0 : -1.0) - pulseDcB;
            }

            double sigB = 0.0;
            int activeWavesB = 0;
            if (p.oscBSaw)   { sigB += prevOscBSaw;   ++activeWavesB; }
            if (p.oscBTri)   { sigB += prevOscBTri;   ++activeWavesB; }
            if (p.oscBPulse) { sigB += prevOscBPulse; ++activeWavesB; }
            if (activeWavesB > 1)
                sigB /= std::sqrt(static_cast<double>(activeWavesB));
            if (!finiteValue(sigB))
                sigB = 0.0;

            prevOscBSaw = curSawB;
            prevOscBTri = curTriB;
            prevOscBPulse = curPulseB;

            // Current sub-sample Osc B feeds Poly-Mod for Osc A & Filter with zero skew
            const double subPolyOscB = polyOscBAmt * sigB;

            // -----------------------------------------------------------------
            // 2. Osc A Pitch, PW, Hard Sync & Exact Multi-Event PolyBLEP
            // -----------------------------------------------------------------
            const double polyFreqA = p.polyDestFreqA ? (polyFilEnv * 24.0 + subPolyOscB * 12.0) : 0.0;
            const double oscASemi = oscAFreqSemi + masterSemi + polyFreqA + lfoFreqA
                                  + staticSlopSemi + thermalDriftSemi;
            const double rawFreqA = currentNoteFreq * std::pow(2.0, oscASemi / 12.0);
            const double freqA = finiteValue(rawFreqA) ? std::clamp(rawFreqA, 8.0, sampleRate * 0.45) : 8.0;
            const double dtA = freqA / oversampledRate;

            const double polyPWA = p.polyDestPWA ? (polyFilEnv * 0.42 + subPolyOscB * 0.35) : 0.0;
            const double pwA = std::clamp(basePWA + polyPWA, 0.04, 0.96);
            // Subtract DC of base+LFO PW only so audio-rate Osc B PWM does not leak
            // directly into the pulse amplitude between edges.
            const double pulseDcA = 2.0 * basePWA - 1.0;

            const double pA0 = phaseA;
            if (!hasPrevOsc)
            {
                prevOscASaw = 1.0 - 2.0 * pA0;
                prevOscAPulse = ((pA0 < pwA) ? 1.0 : -1.0) - pulseDcA;
                hasPrevOsc = true;
            }

            double curSawA = 0.0;
            double curPulseA = 0.0;

            if (p.oscASync && oscBWrapped)
            {
                // Master Osc B resets slave Osc A at fractional step uB in [0, 1].
                const double preEnd = pA0 + dtA * uB;
                if (preEnd >= 1.0 && dtA > 0.0)
                {
                    // Slave Osc A also completed a natural wrap before sync reset!
                    const double uNat = std::clamp((1.0 - pA0) / dtA, 0.0, uB);
                    const double fNat = 1.0 - uNat;
                    prevOscASaw   += fNat * fNat;
                    prevOscAPulse += fNat * fNat;
                    if (pA0 < pwA)
                    {
                        const double uPw = std::clamp((pwA - pA0) / dtA, 0.0, uNat);
                        const double fPw = 1.0 - uPw;
                        prevOscAPulse -= fPw * fPw;
                    }
                }
                else if (pA0 < pwA && preEnd >= pwA && dtA > 0.0)
                {
                    const double uPw = std::clamp((pwA - pA0) / dtA, 0.0, uB);
                    const double fPw = 1.0 - uPw;
                    prevOscAPulse -= fPw * fPw;
                }

                const double pSyncMod = wrap01(preEnd);
                const double pReset = fracB * dtA;
                const double blepLeft = fracB * fracB;
                const double blepRight = -(uB * uB);

                const double hSaw = pSyncMod;
                const double hPulse = (pSyncMod >= pwA) ? 1.0 : 0.0;

                prevOscASaw   += hSaw * blepLeft;
                prevOscAPulse += hPulse * blepLeft;

                curSawA = (1.0 - 2.0 * pReset) + hSaw * blepRight;
                curPulseA = ((pReset < pwA) ? 1.0 : -1.0) - pulseDcA + hPulse * blepRight;

                if (pReset >= pwA && dtA > 0.0)
                {
                    // PW edge occurred after sync reset within the same sub-sample
                    const double uPwPost = std::clamp(uB + pwA / dtA, uB, 1.0);
                    const double fPwPost = 1.0 - uPwPost;
                    prevOscAPulse -= fPwPost * fPwPost;
                    curPulseA     += uPwPost * uPwPost;
                }

                phaseA = wrap01(pReset);
            }
            else
            {
                phaseA = wrap01(pA0 + dtA);
                curSawA = (1.0 - 2.0 * phaseA) + polyBlep(phaseA, dtA);
                curPulseA = ((phaseA < pwA) ? 1.0 : -1.0) - pulseDcA;
                curPulseA += polyBlep(phaseA, dtA);
                curPulseA -= polyBlep(wrap01(phaseA - pwA), dtA);
            }

            double sigA = 0.0;
            int activeWavesA = 0;
            if (p.oscASaw)   { sigA += prevOscASaw;   ++activeWavesA; }
            if (p.oscAPulse) { sigA += prevOscAPulse; ++activeWavesA; }
            if (activeWavesA > 1)
                sigA /= std::sqrt(static_cast<double>(activeWavesA));
            if (!finiteValue(sigA))
                sigA = 0.0;

            prevOscASaw = curSawA;
            prevOscAPulse = curPulseA;

            // -----------------------------------------------------------------
            // 3. White Noise, Linear Mixer, 5 Hz AC Coupling & 4-Pole Ladder
            // -----------------------------------------------------------------
            xorshift32(noiseState);
            const double noise = (static_cast<double>(noiseState >> 8) / 8388607.5) - 1.0;

            const double mixed = (sigA * mixOscA + sigB * mixOscB + noise * mixNoise * 0.55) * 0.5;

            const double dcFree = mixed - dcX1 + dcR * dcY1;
            dcX1 = finiteValue(mixed) ? mixed : 0.0;
            dcY1 = finiteValue(dcFree) ? dcFree : 0.0;

            const double polyFilterOct = p.polyDestFilter ? (polyFilEnv * 4.5 + subPolyOscB * 2.5) : 0.0;
            const double totalCutoff = cutoffHz * slopCutoff
                * std::pow(2.0, keyTrackOctaves + envOctaves + polyFilterOct + lfoFilterOct);

            filtSum += filter.processSubSample(dcY1, totalCutoff, resonance);
        }

        const double filtered = 0.5 * filtSum;

        // VCA with velocity sensitivity
        const double velGain = (1.0 - velocitySens) + velocitySens * static_cast<double>(velocity);
        const double voiceOut = filtered * aEnv * velGain;

        const double panOffset = (static_cast<double>(voiceIndex - 2) / 2.0) * unisonDetune * 0.45;
        const double panL = std::cos((panOffset + 1.0) * 0.25 * kPi);
        const double panR = std::sin((panOffset + 1.0) * 0.25 * kPi);

        if (finiteValue(voiceOut) && finiteValue(panL) && finiteValue(panR))
        {
            double vL = voiceOut * panL;
            double vR = voiceOut * panR;

            if (declickLeft > 0)
            {
                const double fade = static_cast<double>(declickLeft) / static_cast<double>(declickTotal);
                vL += (declickL - vL) * fade;
                vR += (declickR - vR) * fade;
                --declickLeft;
            }

            lastVoiceOutL = vL;
            lastVoiceOutR = vR;
            outLeft += vL;
            outRight += vR;
        }
        else
        {
            lastVoiceOutL = 0.0;
            lastVoiceOutR = 0.0;
        }
    }

private:
    int voiceIndex = 0;
    double sampleRate = 44100.0;

    int noteNumber = -1;
    float velocity = 1.0f;
    uint64_t ageCounter = 0;
    bool sustainHeld = false;

    double currentNoteFreq = 440.0;
    double targetNoteFreq = 440.0;
    double phaseA = 0.0;
    double phaseB = 0.0;

    double prevOscASaw = 0.0;
    double prevOscAPulse = 0.0;
    double prevOscBSaw = 0.0;
    double prevOscBTri = 0.0;
    double prevOscBPulse = 0.0;
    bool hasPrevOsc = false;

    double dcR = 0.99964;
    double dcX1 = 0.0;
    double dcY1 = 0.0;

    double lastVoiceOutL = 0.0;
    double lastVoiceOutR = 0.0;
    double declickL = 0.0;
    double declickR = 0.0;
    int declickLeft = 0;
    int declickTotal = 64;

    float pitchToleranceSemi = 0.0f;
    float cutoffTolerance = 1.0f;
    float envTimeScale = 1.0f;
    double driftRateHz = 0.13;
    double driftPhase = 0.0;
    uint32_t noiseState = 0x13579BDFu;

    AnalogEnvelope filterEnv;
    AnalogEnvelope ampEnv;
    ProphetLadderFilter filter;
};

class Prophet5Engine
{
public:
    Prophet5Engine()
    {
        for (auto& s : scopeRing)
            s.store(0.0f, std::memory_order_relaxed);
    }

    void prepare(double sr) noexcept
    {
        sampleRate = sanitizeSampleRate(sr);
        smoothCoeff = 1.0 - std::exp(-1.0 / (0.006 * sampleRate));
        for (int i = 0; i < kNumVoices; ++i)
            voices[static_cast<size_t>(i)].prepare(i, sampleRate);
        reset();
    }

    void reset() noexcept
    {
        for (auto& v : voices)
            v.reset();
        nextRoundRobin = 0;
        noteAge = 0;
        unisonActiveNote = -1;
        unisonStackCount = 0;
        lastUnisonVel = 0.85f;
        lastNoteFreq = -1.0;
        lfoPhase = 0.0;
        pitchBendSemitones = 0.0;
        modWheel = 0.0;
        sustainPedal = false;
        hasSmoothedParams = false;
        scopeDecim = 0;
        scopeWriteIndex.store(0u, std::memory_order_relaxed);
        for (auto& s : scopeRing)
            s.store(0.0f, std::memory_order_relaxed);
        voiceMask.store(0u, std::memory_order_relaxed);
    }

    void allNotesOff() noexcept
    {
        sustainPedal = false;
        unisonActiveNote = -1;
        unisonStackCount = 0;
        for (auto& v : voices)
        {
            if (v.isActive())
                v.releaseNote();
        }
    }

    void resetControllers() noexcept
    {
        pitchBendSemitones = 0.0;
        modWheel = 0.0;
        handleSustainPedal(false);
    }

    void handleNoteOn(int midiNote, float velocity, const SynthParams& p) noexcept
    {
        midiNote = std::clamp(midiNote, 0, 127);
        if (!finiteValue(velocity))
            velocity = 0.0f;
        velocity = std::clamp(velocity, 0.0f, 1.0f);

        if (velocity <= 0.0f)
        {
            handleNoteOff(midiNote, p);
            return;
        }

        const double newFreq = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        const double glideFrom = (finiteValue(p.glideSec) && p.glideSec > 0.001f && lastNoteFreq > 0.0)
            ? lastNoteFreq : -1.0;
        lastNoteFreq = newFreq;

        if (p.unison)
        {
            pushUnisonNote(midiNote);
            const bool wasInactive = (unisonActiveNote < 0);
            unisonActiveNote = midiNote;
            lastUnisonVel = velocity;
            for (int i = 0; i < kNumVoices; ++i)
                voices[static_cast<size_t>(i)].startNote(midiNote, velocity, ++noteAge, wasInactive, glideFrom);
            return;
        }

        unisonActiveNote = -1;
        unisonStackCount = 0;

        // 1. Retrigger voice if already playing this note
        for (int i = 0; i < kNumVoices; ++i)
        {
            if (voices[static_cast<size_t>(i)].getNoteNumber() == midiNote &&
                voices[static_cast<size_t>(i)].isActive())
            {
                voices[static_cast<size_t>(i)].startNote(midiNote, velocity, ++noteAge, false, glideFrom);
                return;
            }
        }

        // 2. Find an inactive voice (round-robin start)
        for (int offset = 0; offset < kNumVoices; ++offset)
        {
            const int idx = (nextRoundRobin + offset) % kNumVoices;
            if (!voices[static_cast<size_t>(idx)].isActive())
            {
                nextRoundRobin = (idx + 1) % kNumVoices;
                voices[static_cast<size_t>(idx)].startNote(midiNote, velocity, ++noteAge, true, glideFrom);
                return;
            }
        }

        // 3. Steal oldest releasing voice, or oldest active voice
        int stealIdx = 0;
        uint64_t bestAge = std::numeric_limits<uint64_t>::max();
        bool foundReleasing = false;

        for (int i = 0; i < kNumVoices; ++i)
        {
            const bool rel = voices[static_cast<size_t>(i)].isReleasing();
            const uint64_t age = voices[static_cast<size_t>(i)].getAge();
            if (rel && (!foundReleasing || age < bestAge))
            {
                foundReleasing = true;
                bestAge = age;
                stealIdx = i;
            }
            else if (!foundReleasing && age < bestAge)
            {
                bestAge = age;
                stealIdx = i;
            }
        }

        nextRoundRobin = (stealIdx + 1) % kNumVoices;
        voices[static_cast<size_t>(stealIdx)].startNote(midiNote, velocity, ++noteAge, true, glideFrom);
    }

    void handleNoteOff(int midiNote, const SynthParams& p) noexcept
    {
        midiNote = std::clamp(midiNote, 0, 127);

        if (p.unison)
        {
            removeUnisonNote(midiNote);
            if (midiNote == unisonActiveNote)
            {
                if (unisonStackCount > 0)
                {
                    // Last-note priority legato return to previous held note
                    const int prevNote = unisonStack[unisonStackCount - 1];
                    unisonActiveNote = prevNote;
                    const double prevFreq = 440.0 * std::pow(2.0, (static_cast<double>(prevNote) - 69.0) / 12.0);
                    const double curFreq = voices[0].isActive() ? voices[0].getCurrentNoteFreq() : lastNoteFreq;
                    lastNoteFreq = prevFreq;
                    for (int i = 0; i < kNumVoices; ++i)
                        voices[static_cast<size_t>(i)].startNote(prevNote, lastUnisonVel, ++noteAge, false, curFreq);
                }
                else if (sustainPedal)
                {
                    for (auto& v : voices)
                        v.setSustainHeld(true);
                }
                else
                {
                    unisonActiveNote = -1;
                    for (auto& v : voices)
                        v.releaseNote();
                }
            }
            return;
        }

        unisonActiveNote = -1;
        unisonStackCount = 0;

        for (auto& v : voices)
        {
            if (v.getNoteNumber() == midiNote && v.isActive())
            {
                if (sustainPedal)
                    v.setSustainHeld(true);
                else
                    v.releaseNote();
            }
        }
    }

    void handleSustainPedal(bool down) noexcept
    {
        sustainPedal = down;
        if (!down)
        {
            bool anySustainHeld = false;
            for (auto& v : voices)
            {
                if (v.isSustainHeld())
                {
                    anySustainHeld = true;
                    v.releaseNote();
                }
            }
            if (anySustainHeld && unisonStackCount == 0)
                unisonActiveNote = -1;
        }
    }

    void handlePitchBend(int raw14Bit) noexcept
    {
        raw14Bit = std::clamp(raw14Bit, 0, 16383);
        const double norm = (static_cast<double>(raw14Bit) - 8192.0) / 8192.0;
        pitchBendSemitones = norm * 2.0;
    }

    void handleModWheel(int value7Bit) noexcept
    {
        value7Bit = std::clamp(value7Bit, 0, 127);
        modWheel = static_cast<double>(value7Bit) / 127.0;
    }

    void processSample(const SynthParams& rawParams, double& outL, double& outR) noexcept
    {
        const SynthParams p = smoothAndSanitizeParams(rawParams);

        // Advance shared LFO
        const double lfoFreq = sanitizeParam(p.lfoFreqHz, 0.1, 25.0, 3.5);
        lfoPhase = wrap01(lfoPhase + lfoFreq / sampleRate);

        double rawLfo = 0.0;
        if (p.lfoWave == 0)
            rawLfo = 2.0 * lfoPhase - 1.0;
        else if (p.lfoWave == 1)
            rawLfo = 1.0 - 4.0 * std::abs(std::round(lfoPhase - 0.25) - (lfoPhase - 0.25));
        else
            rawLfo = (lfoPhase < 0.5) ? 1.0 : -1.0;

        const double lfoAmt = sanitizeParam(p.lfoAmount, 0.0, 1.0, 0.0);
        const double effectiveLfoAmt = std::max(lfoAmt, modWheel);
        const double lfoVal = rawLfo * effectiveLfoAmt;

        double sumL = 0.0;
        double sumR = 0.0;

        static constexpr std::array<double, kNumVoices> kUnisonOffsets { -0.50, -0.22, 0.0, 0.23, 0.51 };
        const double unisonDetune = sanitizeParam(p.unisonDetune, 0.0, 1.0, 0.0);

        for (int i = 0; i < kNumVoices; ++i)
        {
            const double spread = p.unison ? (kUnisonOffsets[static_cast<size_t>(i)] * unisonDetune * 0.45) : 0.0;
            voices[static_cast<size_t>(i)].renderSample(p, lfoVal, pitchBendSemitones, spread, sumL, sumR);
        }

        if (!finiteValue(sumL)) sumL = 0.0;
        if (!finiteValue(sumR)) sumR = 0.0;

        // Output gain staging: keep full dynamic range with mandatory [-2.0, 2.0] (+6 dBFS) safety clamp.
        const double masterVolume = sanitizeParam(p.masterVolume, 0.0, 1.0, 0.0);
        outL = std::clamp(sumL * masterVolume, -2.0, 2.0);
        outR = std::clamp(sumR * masterVolume, -2.0, 2.0);
        if (!finiteValue(outL)) outL = 0.0;
        if (!finiteValue(outR)) outR = 0.0;

        // Decimated oscilloscope ring update (every 4 samples)
        if ((scopeDecim++ & 3u) == 0u)
        {
            const uint32_t idx = scopeWriteIndex.load(std::memory_order_relaxed);
            scopeRing[idx % kScopeSize].store(static_cast<float>((outL + outR) * 0.5), std::memory_order_relaxed);
            scopeWriteIndex.store(idx + 1u, std::memory_order_release);
        }
    }

    void publishTelemetry() noexcept
    {
        uint32_t mask = 0u;
        for (int i = 0; i < kNumVoices; ++i)
        {
            if (voices[static_cast<size_t>(i)].isActive())
                mask |= (1u << static_cast<unsigned>(i));
        }
        voiceMask.store(mask, std::memory_order_relaxed);
    }

    uint32_t getVoiceMask() const noexcept
    {
        return voiceMask.load(std::memory_order_relaxed);
    }

    void copyOscilloscope(std::array<float, kScopeSize>& dest) const noexcept
    {
        const uint32_t writePos = scopeWriteIndex.load(std::memory_order_acquire);
        for (int i = 0; i < kScopeSize; ++i)
        {
            const uint32_t readIdx = (writePos + static_cast<uint32_t>(i)) % kScopeSize;
            dest[static_cast<size_t>(i)] = scopeRing[readIdx].load(std::memory_order_relaxed);
        }
    }

private:
    static SynthParams sanitizeAll(const SynthParams& in) noexcept
    {
        SynthParams s = in;
        s.oscAFreqSemi    = static_cast<float>(sanitizeParam(in.oscAFreqSemi, -24.0, 24.0, 0.0));
        s.oscAPW          = static_cast<float>(sanitizeParam(in.oscAPW, 0.05, 0.95, 0.5));
        s.oscBFreqSemi    = static_cast<float>(sanitizeParam(in.oscBFreqSemi, -24.0, 24.0, 0.0));
        s.oscBFineCents   = static_cast<float>(sanitizeParam(in.oscBFineCents, -100.0, 100.0, 0.0));
        s.oscBPW          = static_cast<float>(sanitizeParam(in.oscBPW, 0.05, 0.95, 0.5));
        s.mixOscA         = static_cast<float>(sanitizeParam(in.mixOscA, 0.0, 1.0, 0.0));
        s.mixOscB         = static_cast<float>(sanitizeParam(in.mixOscB, 0.0, 1.0, 0.0));
        s.mixNoise        = static_cast<float>(sanitizeParam(in.mixNoise, 0.0, 1.0, 0.0));
        s.glideSec        = static_cast<float>(sanitizeParam(in.glideSec, 0.0, 2.0, 0.0));
        s.polyModFilEnv   = static_cast<float>(sanitizeParam(in.polyModFilEnv, 0.0, 1.0, 0.0));
        s.polyModOscB     = static_cast<float>(sanitizeParam(in.polyModOscB, 0.0, 1.0, 0.0));
        s.lfoFreqHz       = static_cast<float>(sanitizeParam(in.lfoFreqHz, 0.1, 25.0, 3.5));
        s.lfoWave         = std::clamp(in.lfoWave, 0, 2);
        s.lfoAmount       = static_cast<float>(sanitizeParam(in.lfoAmount, 0.0, 1.0, 0.0));
        s.cutoffHz        = static_cast<float>(sanitizeParam(in.cutoffHz, 20.0, 18000.0, 2800.0));
        s.resonance       = static_cast<float>(sanitizeParam(in.resonance, 0.0, 1.0, 0.0));
        s.filterEnvAmt    = static_cast<float>(sanitizeParam(in.filterEnvAmt, -1.0, 1.0, 0.0));
        s.filterKeyTrack  = static_cast<float>(sanitizeParam(in.filterKeyTrack, 0.0, 1.0, 0.0));
        s.filAttack       = static_cast<float>(sanitizeParam(in.filAttack, 0.002, 5.0, 0.015));
        s.filDecay        = static_cast<float>(sanitizeParam(in.filDecay, 0.005, 8.0, 0.45));
        s.filSustain      = static_cast<float>(sanitizeParam(in.filSustain, 0.0, 1.0, 0.35));
        s.filRelease      = static_cast<float>(sanitizeParam(in.filRelease, 0.005, 8.0, 0.35));
        s.ampAttack       = static_cast<float>(sanitizeParam(in.ampAttack, 0.002, 5.0, 0.008));
        s.ampDecay        = static_cast<float>(sanitizeParam(in.ampDecay, 0.005, 8.0, 0.35));
        s.ampSustain      = static_cast<float>(sanitizeParam(in.ampSustain, 0.0, 1.0, 0.78));
        s.ampRelease      = static_cast<float>(sanitizeParam(in.ampRelease, 0.005, 8.0, 0.32));
        s.velocitySens    = static_cast<float>(sanitizeParam(in.velocitySens, 0.0, 1.0, 0.0));
        s.unisonDetune    = static_cast<float>(sanitizeParam(in.unisonDetune, 0.0, 1.0, 0.0));
        s.vintageDrift    = static_cast<float>(sanitizeParam(in.vintageDrift, 0.0, 1.0, 0.0));
        s.masterTuneCents = static_cast<float>(sanitizeParam(in.masterTuneCents, -100.0, 100.0, 0.0));
        s.masterVolume    = static_cast<float>(sanitizeParam(in.masterVolume, 0.0, 1.0, 0.0));
        return s;
    }

    SynthParams smoothAndSanitizeParams(const SynthParams& raw) noexcept
    {
        const SynthParams target = sanitizeAll(raw);
        if (!hasSmoothedParams)
        {
            smoothedParams = target;
            hasSmoothedParams = true;
            return smoothedParams;
        }

        const float c = static_cast<float>(smoothCoeff);
        auto lerp = [c](float& cur, float tgt) noexcept { cur += (tgt - cur) * c; };

        // Stepped/boolean switches update immediately; continuous audio parameters smooth over ~6 ms
        smoothedParams.oscAFreqSemi    = target.oscAFreqSemi;
        smoothedParams.oscASaw         = target.oscASaw;
        smoothedParams.oscAPulse       = target.oscAPulse;
        smoothedParams.oscASync        = target.oscASync;
        smoothedParams.oscBFreqSemi    = target.oscBFreqSemi;
        smoothedParams.oscBSaw         = target.oscBSaw;
        smoothedParams.oscBTri         = target.oscBTri;
        smoothedParams.oscBPulse       = target.oscBPulse;
        smoothedParams.oscBLoFreq      = target.oscBLoFreq;
        smoothedParams.oscBKeyTrack    = target.oscBKeyTrack;
        smoothedParams.polyDestFreqA   = target.polyDestFreqA;
        smoothedParams.polyDestPWA     = target.polyDestPWA;
        smoothedParams.polyDestFilter  = target.polyDestFilter;
        smoothedParams.lfoWave         = target.lfoWave;
        smoothedParams.lfoDestFreqA    = target.lfoDestFreqA;
        smoothedParams.lfoDestFreqB    = target.lfoDestFreqB;
        smoothedParams.lfoDestPWA      = target.lfoDestPWA;
        smoothedParams.lfoDestPWB      = target.lfoDestPWB;
        smoothedParams.lfoDestFilter   = target.lfoDestFilter;
        smoothedParams.unison          = target.unison;

        smoothedParams.filAttack       = target.filAttack;
        smoothedParams.filDecay        = target.filDecay;
        smoothedParams.filSustain      = target.filSustain;
        smoothedParams.filRelease      = target.filRelease;
        smoothedParams.ampAttack       = target.ampAttack;
        smoothedParams.ampDecay        = target.ampDecay;
        smoothedParams.ampSustain      = target.ampSustain;
        smoothedParams.ampRelease      = target.ampRelease;
        smoothedParams.glideSec        = target.glideSec;
        smoothedParams.velocitySens    = target.velocitySens;

        lerp(smoothedParams.oscAPW,          target.oscAPW);
        lerp(smoothedParams.oscBFineCents,   target.oscBFineCents);
        lerp(smoothedParams.oscBPW,          target.oscBPW);
        lerp(smoothedParams.mixOscA,         target.mixOscA);
        lerp(smoothedParams.mixOscB,         target.mixOscB);
        lerp(smoothedParams.mixNoise,        target.mixNoise);
        lerp(smoothedParams.polyModFilEnv,   target.polyModFilEnv);
        lerp(smoothedParams.polyModOscB,     target.polyModOscB);
        lerp(smoothedParams.lfoFreqHz,       target.lfoFreqHz);
        lerp(smoothedParams.lfoAmount,       target.lfoAmount);
        lerp(smoothedParams.cutoffHz,        target.cutoffHz);
        lerp(smoothedParams.resonance,       target.resonance);
        lerp(smoothedParams.filterEnvAmt,    target.filterEnvAmt);
        lerp(smoothedParams.filterKeyTrack,  target.filterKeyTrack);
        lerp(smoothedParams.unisonDetune,    target.unisonDetune);
        lerp(smoothedParams.vintageDrift,    target.vintageDrift);
        lerp(smoothedParams.masterTuneCents, target.masterTuneCents);
        lerp(smoothedParams.masterVolume,    target.masterVolume);

        return smoothedParams;
    }

    void pushUnisonNote(int note) noexcept
    {
        removeUnisonNote(note);
        if (unisonStackCount >= static_cast<int>(unisonStack.size()))
        {
            for (int i = 1; i < static_cast<int>(unisonStack.size()); ++i)
                unisonStack[static_cast<size_t>(i - 1)] = unisonStack[static_cast<size_t>(i)];
            --unisonStackCount;
        }
        unisonStack[static_cast<size_t>(unisonStackCount++)] = note;
    }

    void removeUnisonNote(int note) noexcept
    {
        int write = 0;
        for (int i = 0; i < unisonStackCount; ++i)
        {
            if (unisonStack[static_cast<size_t>(i)] != note)
                unisonStack[static_cast<size_t>(write++)] = unisonStack[static_cast<size_t>(i)];
        }
        unisonStackCount = write;
    }

    double sampleRate = 44100.0;
    double smoothCoeff = 0.0038;
    bool hasSmoothedParams = false;
    SynthParams smoothedParams {};

    std::array<ProphetVoice, kNumVoices> voices;
    int nextRoundRobin = 0;
    int unisonActiveNote = -1;
    std::array<int, 32> unisonStack {};
    int unisonStackCount = 0;
    float lastUnisonVel = 0.85f;

    uint64_t noteAge = 0;
    double lastNoteFreq = -1.0;

    double lfoPhase = 0.0;
    double pitchBendSemitones = 0.0;
    double modWheel = 0.0;
    bool sustainPedal = false;

    uint32_t scopeDecim = 0;
    std::array<std::atomic<float>, kScopeSize> scopeRing;
    std::atomic<uint32_t> scopeWriteIndex { 0 };
    std::atomic<uint32_t> voiceMask { 0 };
};

} // namespace prophet5
