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
inline constexpr double kTwoPi = 6.28318530717958647692;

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

// Bitwise finite checks: unlike std::isfinite, these are not optimised away by
// MSVC's /fp:fast release setting.
inline bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

inline bool finiteValue(float x) noexcept
{
    return (std::bit_cast<uint32_t>(x) & 0x7f800000u) != 0x7f800000u;
}

inline double sanitizeParam(double x, double lo, double hi, double fallback) noexcept
{
    return finiteValue(x) ? std::clamp(x, lo, hi) : fallback;
}

inline double sanitizeSampleRate(double sr) noexcept
{
    return finiteValue(sr) && sr > 0.0 ? std::max(8000.0, sr) : 44100.0;
}

inline double wrap01(double phase) noexcept
{
    if (!finiteValue(phase))
        return 0.0;
    phase -= std::floor(phase);
    if (phase < 0.0 || phase >= 1.0)
        return 0.0;
    return phase;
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

// 2-sample B-spline PolyBLAMP residual for a unit (+1) slope change at t = 0,
// matching the triangular smoothing kernel behind polyBlep above.
inline double polyBlamp(double t, double dt) noexcept
{
    if (!finiteValue(t) || !finiteValue(dt) || dt <= 0.0 || dt >= 0.5)
        return 0.0;
    if (t < dt)
    {
        const double w = 1.0 - t / dt;
        return (dt / 6.0) * w * w * w;
    }
    if (t > 1.0 - dt)
    {
        const double v = (t - 1.0) / dt + 1.0;
        return (dt / 6.0) * v * v * v;
    }
    return 0.0;
}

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

    bool isActive() const noexcept
    {
        return stage != Stage::Idle;
    }

    Stage getStage() const noexcept
    {
        return stage;
    }

    double getLevel() const noexcept
    {
        return level;
    }

    double process(float attackSec, float decaySec, float sustainLvl, float releaseSec, float voiceScale) noexcept
    {
        if (!finiteValue(attackSec) || !finiteValue(decaySec) || !finiteValue(sustainLvl)
            || !finiteValue(releaseSec) || !finiteValue(voiceScale))
        {
            reset();
            return 0.0;
        }

        const double sus = std::clamp(static_cast<double>(sustainLvl), 0.0, 1.0);
        const double scale = std::clamp(static_cast<double>(voiceScale), 0.5, 2.0);
        const double safeAttack = std::clamp(static_cast<double>(attackSec), 0.002, 5.0);
        const double safeDecay = std::clamp(static_cast<double>(decaySec), 0.005, 8.0);
        const double safeRelease = std::clamp(static_cast<double>(releaseSec), 0.005, 8.0);

        switch (stage)
        {
            case Stage::Idle:
                level = 0.0;
                break;

            case Stage::Attack:
            {
                const double atkTime = std::max(0.0015, safeAttack * scale);
                // Analog RC charging aimed at 1.18: tau = T / ln(1.18 / 0.18)
                // so level reaches exactly 1.0 at t = atkTime.
                static constexpr double kAttackTauScale = 1.0 / 1.8803128839009652;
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
                const double coeff = 1.0 - std::exp(-1.0 / (decTime * sampleRate * 0.28));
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
                const double coeff = 1.0 - std::exp(-1.0 / (0.015 * sampleRate));
                level += (sus - level) * coeff;
                break;
            }

            case Stage::Release:
            {
                const double relTime = std::max(0.003, safeRelease * scale);
                const double coeff = 1.0 - std::exp(-1.0 / (relTime * sampleRate * 0.28));
                level += (0.0 - level) * coeff;
                if (level <= 1.0e-5)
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
        lastCutoff = -1.0;
        lastG = 0.0;
    }

    // Advance a single 2x-oversampled step of the exact 4-pole nonlinear
    // transistor/OTA ladder ODE (Stilson & Smith / Huovilainen / Zavalishin,
    // The Art of VA Filter Design, Sec. 5.5):
    //   dy1/dt = wc * (tanh(x - k*y4) - tanh(y1))
    //   dy_i/dt = wc * (tanh(y_{i-1}) - tanh(y_i)),  i = 2..4
    // Discretized with exact trapezoidal integration (TPT/ZDF):
    //   F_i = y_i - s_i - g * (tanh(y_{i-1}) - tanh(y_i)) = 0
    //   s_i <- 2*y_i - s_i
    // Solved with exact analytical 4-D Newton-Raphson (all pivots >= 1.0) and
    // monotone backtracking line search so steep transitions at k = 4 never
    // overshoot or pop.
    double processSubSample(double input, double cutoffHz, double resonance) noexcept
    {
        if (!finiteValue(input) || !finiteValue(cutoffHz) || !finiteValue(resonance)
            || !finiteValue(s1) || !finiteValue(s2) || !finiteValue(s3) || !finiteValue(s4)
            || !(s1 >= -100.0 && s1 <= 100.0) || !(s2 >= -100.0 && s2 <= 100.0)
            || !(s3 >= -100.0 && s3 <= 100.0) || !(s4 >= -100.0 && s4 <= 100.0))
        {
            reset();
            return 0.0;
        }

        input = std::clamp(input, -100.0, 100.0);
        // Keep cutoff strictly below Nyquist (<= 0.45 * sampleRate) and capped
        // to the audio band (22 kHz) so high-rate sessions don't emit ultrasonic blasts.
        const double maxCutoff = std::min(22000.0, std::min(oversampledRate * 0.23, sampleRate * 0.45));
        const double fc = std::clamp(cutoffHz, 16.0, maxCutoff);
        if (fc != lastCutoff)
        {
            lastG = std::tan(3.14159265358979323846 * fc / oversampledRate);
            lastCutoff = fc;
        }
        const double g = lastG;
        if (!finiteValue(g) || !(g >= 0.0 && g <= 100.0))
        {
            reset();
            return 0.0;
        }

        const double k = 4.0 * std::clamp(resonance, 0.0, 1.0);

        double y1 = s1;
        double y2 = s2;
        double y3 = s3;
        double y4 = s4;

        double t0 = std::tanh(input - k * y4);
        double t1 = std::tanh(y1);
        double t2 = std::tanh(y2);
        double t3 = std::tanh(y3);
        double t4 = std::tanh(y4);

        double F1 = y1 - s1 - g * (t0 - t1);
        double F2 = y2 - s2 - g * (t1 - t2);
        double F3 = y3 - s3 - g * (t2 - t3);
        double F4 = y4 - s4 - g * (t3 - t4);

        double maxF = std::max(std::max(std::abs(F1), std::abs(F2)),
                               std::max(std::abs(F3), std::abs(F4)));

        for (int it = 0; it < 8 && maxF >= 1.0e-12; ++it)
        {
            const double d0 = 1.0 - t0 * t0;
            const double d1 = 1.0 - t1 * t1;
            const double d2 = 1.0 - t2 * t2;
            const double d3 = 1.0 - t3 * t3;
            const double d4 = 1.0 - t4 * t4;

            // Exact forward substitution for J * dy = -F.
            // Since g > 0, k >= 0, d_i in (0, 1], every a_i >= 1 and q_i <= 0,
            // so (a4 - g*d3*q3) >= a4 >= 1.0 unconditionally.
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
            const double dy1 = p1 + q1 * dy4;
            const double dy2 = p2 + q2 * dy4;
            const double dy3 = p3 + q3 * dy4;

            double alpha = 1.0;
            bool accepted = false;
            for (int ls = 0; ls < 5; ++ls)
            {
                const double y1n = y1 + alpha * dy1;
                const double y2n = y2 + alpha * dy2;
                const double y3n = y3 + alpha * dy3;
                const double y4n = y4 + alpha * dy4;

                if (finiteValue(y1n) && finiteValue(y2n) && finiteValue(y3n) && finiteValue(y4n))
                {
                    const double t0n = std::tanh(input - k * y4n);
                    const double t1n = std::tanh(y1n);
                    const double t2n = std::tanh(y2n);
                    const double t3n = std::tanh(y3n);
                    const double t4n = std::tanh(y4n);

                    const double F1n = y1n - s1 - g * (t0n - t1n);
                    const double F2n = y2n - s2 - g * (t1n - t2n);
                    const double F3n = y3n - s3 - g * (t2n - t3n);
                    const double F4n = y4n - s4 - g * (t3n - t4n);
                    const double maxFn = std::max(std::max(std::abs(F1n), std::abs(F2n)),
                                                  std::max(std::abs(F3n), std::abs(F4n)));

                    if (finiteValue(maxFn) && maxFn < maxF)
                    {
                        y1 = y1n; y2 = y2n; y3 = y3n; y4 = y4n;
                        t0 = t0n; t1 = t1n; t2 = t2n; t3 = t3n; t4 = t4n;
                        F1 = F1n; F2 = F2n; F3 = F3n; F4 = F4n;
                        maxF = maxFn;
                        accepted = true;
                        break;
                    }
                }
                alpha *= 0.5;
            }
            if (!accepted)
                break;
        }

        if (!finiteValue(y1) || !finiteValue(y2) || !finiteValue(y3) || !finiteValue(y4)
            || !(y1 >= -100.0 && y1 <= 100.0) || !(y2 >= -100.0 && y2 <= 100.0)
            || !(y3 >= -100.0 && y3 <= 100.0) || !(y4 >= -100.0 && y4 <= 100.0))
        {
            reset();
            return 0.0;
        }

        s1 = 2.0 * y1 - s1;
        s2 = 2.0 * y2 - s2;
        s3 = 2.0 * y3 - s3;
        s4 = 2.0 * y4 - s4;

        if (!finiteValue(s1) || !finiteValue(s2) || !finiteValue(s3) || !finiteValue(s4)
            || !(s1 >= -100.0 && s1 <= 100.0) || !(s2 >= -100.0 && s2 <= 100.0)
            || !(s3 >= -100.0 && s3 <= 100.0) || !(s4 >= -100.0 && s4 <= 100.0))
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
        if (!finiteValue(averaged) || !(averaged >= -100.0 && averaged <= 100.0))
        {
            reset();
            return 0.0;
        }
        return averaged;
    }

private:
    double sampleRate = 44100.0;
    double oversampledRate = 88200.0;
    double lastCutoff = -1.0;
    double lastG = 0.0;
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

        // Deterministic per-voice analog component calibration offsets.
        // At the 25% default these stay warm and subtle (~4 ct / ~3%); at 100%
        // they give unmistakable vintage Rev 1/2 drift across voices.
        static constexpr std::array<float, kNumVoices> kPitchOffsets { -0.16f, 0.12f, 0.00f, 0.16f, -0.12f };
        static constexpr std::array<float, kNumVoices> kCutoffOffsets { 0.89f, 1.09f, 0.96f, 1.12f, 0.93f };
        static constexpr std::array<float, kNumVoices> kEnvScale { 0.88f, 1.12f, 0.95f, 1.14f, 0.86f };
        static constexpr std::array<double, kNumVoices> kDriftRates { 0.18, 0.27, 0.14, 0.31, 0.22 };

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
        lastOscB = 0.0;
        prevOscASaw = 0.0;
        prevOscAPulse = 0.0;
        prevPwA = 0.5;
        hasPrevOscA = false;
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
        lastPanOffset = 999.0;
        lastPanL = 0.7071067811865476;
        lastPanR = 0.7071067811865476;
        filterEnv.reset();
        ampEnv.reset();
        filter.reset();
    }

    void startNote(int midiNote, float vel, uint64_t age, bool hardResetPhase,
                   double glideFromFreq = -1.0, double startPhaseA = 0.0,
                   double startPhaseB = 0.0, bool forceGlideFrom = false) noexcept
    {
        midiNote = std::clamp(midiNote, 0, 127);
        if (!finiteValue(vel))
            vel = 0.0f;
        vel = std::clamp(vel, 0.0f, 1.0f);
        const double newFreq = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        const bool wasActive = ampEnv.isActive();
        if (!wasActive)
            currentNoteFreq = (finiteValue(glideFromFreq) && glideFromFreq > 0.0) ? glideFromFreq : newFreq;
        else if (forceGlideFrom && finiteValue(glideFromFreq) && glideFromFreq > 0.0)
            currentNoteFreq = glideFromFreq;
        else if (noteNumber < 0)
            currentNoteFreq = newFreq;

        noteNumber = midiNote;
        targetNoteFreq = newFreq;
        velocity = vel;
        ageCounter = age;
        sustainHeld = false;

        if (wasActive)
        {
            // Keep oscillators/filter continuous and crossfade from the previous
            // output over ~1.5 ms to eliminate clicks when stealing/retriggering.
            declickL = lastVoiceOutL;
            declickR = lastVoiceOutR;
            declickLeft = declickTotal;
        }
        else if (hardResetPhase)
        {
            phaseA = wrap01(startPhaseA);
            phaseB = wrap01(startPhaseB);
            lastOscB = 0.0;
            prevOscASaw = 0.0;
            prevOscAPulse = 0.0;
            prevPwA = 0.5;
            hasPrevOscA = false;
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

    void setSustainHeld(bool held) noexcept
    {
        sustainHeld = held;
    }

    bool isSustainHeld() const noexcept { return sustainHeld; }
    bool isActive() const noexcept { return ampEnv.isActive(); }
    bool isReleasing() const noexcept { return ampEnv.getStage() == AnalogEnvelope::Stage::Release; }
    int getNoteNumber() const noexcept { return noteNumber; }
    uint64_t getAge() const noexcept { return ageCounter; }

    void renderSample(const SynthParams& p,
                      double lfoVal,
                      double pitchBendSemi,
                      double unisonSpreadFactor,
                      double& outLeft,
                      double& outRight) noexcept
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
            filter.reset();
        }
        currentNoteFreq = std::clamp(currentNoteFreq, 8.0, sampleRate * 0.45);
        targetNoteFreq = std::clamp(targetNoteFreq, 8.0, sampleRate * 0.45);

        // Sanitize all DSP-facing parameters against NaN/Inf/out-of-range values
        // (including under /fp:fast where std::isnan/std::isfinite cannot be trusted).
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

        // Smooth glide / portamento
        const double glideSec = sanitizeParam(p.glideSec, 0.0, 2.0, 0.0);
        if (glideSec > 0.001)
        {
            const double glideCoeff = 1.0 - std::exp(-1.0 / (glideSec * sampleRate * 0.25));
            currentNoteFreq += (targetNoteFreq - currentNoteFreq) * glideCoeff;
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

        // Poly-Mod Filter Env contribution (Osc B feedback updated per 2x sub-sample)
        const double polyFilEnv = polyFilAmt * fEnv;

        // Osc B pitch & waveform first (so Osc B can sync and modulate Osc A!)
        const double masterSemi = masterTune * 0.01 + safePitchBend + safeSpread;
        const double lfoFreqB = p.lfoDestFreqB ? safeLfoVal * 12.0 : 0.0;
        const double oscBSemi = oscBFreqSemi + oscBFineCents * 0.01
                                + masterSemi + lfoFreqB + staticSlopSemi * 1.15 - thermalDriftSemi * 0.8;

        double baseFreqB = p.oscBKeyTrack ? currentNoteFreq : 261.625565;
        if (p.oscBLoFreq)
            baseFreqB *= 0.015; // drops into sub-audio LFO range (~0.1 Hz .. 30 Hz)

        const double rawFreqB = baseFreqB * std::pow(2.0, oscBSemi / 12.0);
        const double freqB = finiteValue(rawFreqB) ? std::clamp(rawFreqB, 0.05, sampleRate * 0.45) : 0.05;
        const double oversampledRate = sampleRate * 2.0;
        const double dtB = freqB / oversampledRate;

        const double pwB = std::clamp(oscBPW + (p.lfoDestPWB ? safeLfoVal * 0.40 : 0.0), 0.04, 0.96);
        const double pulseDcB = 2.0 * pwB - 1.0;

        // Filter cutoff base tracks the gliding oscillator pitch smoothly
        const double keyTrackOctaves = std::log2(currentNoteFreq / 261.6255651005985) * filterKeyTrack;
        const double envOctaves = fEnv * filterEnvAmt * 7.5;
        const double lfoFilterOct = p.lfoDestFilter ? safeLfoVal * 3.5 : 0.0;
        const double slopCutoff = 1.0 + (static_cast<double>(cutoffTolerance) - 1.0) * vintageDrift;
        const double lfoFreqA = p.lfoDestFreqA ? safeLfoVal * 12.0 : 0.0;
        const double lfoPWA = p.lfoDestPWA ? safeLfoVal * 0.40 : 0.0;

        // Hoist static per-sample pitch/cutoff exponentiations when audio-rate Poly-Mod is inactive
        const double baseSemiA = oscAFreqSemi + masterSemi + (p.polyDestFreqA ? polyFilEnv * 36.0 : 0.0)
                                 + lfoFreqA + staticSlopSemi + thermalDriftSemi;
        const double basePwA = oscAPW + (p.polyDestPWA ? polyFilEnv * 0.42 : 0.0) + lfoPWA;
        const double baseFilterOct = keyTrackOctaves + envOctaves + (p.polyDestFilter ? polyFilEnv * 4.5 : 0.0)
                                     + lfoFilterOct;

        const bool audioModFreqA = p.polyDestFreqA && polyOscBAmt > 0.0;
        const bool audioModPWA = p.polyDestPWA && polyOscBAmt > 0.0;
        const bool audioModFilter = p.polyDestFilter && polyOscBAmt > 0.0;

        const double staticRawFreqA = audioModFreqA ? 0.0 : currentNoteFreq * std::pow(2.0, baseSemiA / 12.0);
        const double staticFreqA = finiteValue(staticRawFreqA) ? std::clamp(staticRawFreqA, 8.0, sampleRate * 0.45) : 8.0;
        const double staticDtA = staticFreqA / oversampledRate;
        const double staticPwA = std::clamp(basePwA, 0.04, 0.96);
        const double staticTotalCutoff = audioModFilter ? 0.0 : cutoffHz * slopCutoff * std::pow(2.0, baseFilterOct);

        auto addDiscontinuity = [](double h, double u, double& prevVal, double& curVal) noexcept
        {
            u = std::clamp(u, 0.0, 1.0);
            const double frac = 1.0 - u;
            prevVal += h * (frac * frac);
            curVal  -= h * (u * u);
        };

        auto handlePulseSegment = [&](double segStart, double segEnd, double pw0, double pw1,
                                      double uSeg0, double segDur, double& prevVal, double& curVal) noexcept
        {
            if (segDur <= 0.0)
                return;

            const double d0 = segStart - pw0;
            const double d1 = segEnd - pw1;
            if (d0 < 0.0 && d1 >= 0.0 && d1 > d0)
                addDiscontinuity(1.0, uSeg0 + (-d0 / (d1 - d0)) * segDur, prevVal, curVal);
            else if (d0 >= 0.0 && d1 < 0.0 && d0 > d1)
                addDiscontinuity(-1.0, uSeg0 + (-d0 / (d1 - d0)) * segDur, prevVal, curVal);

            if (segStart < 1.0 && segEnd >= 1.0 && segEnd > segStart)
                addDiscontinuity(-1.0, uSeg0 + ((1.0 - segStart) / (segEnd - segStart)) * segDur, prevVal, curVal);

            const double e0 = segStart - (1.0 + pw0);
            const double e1 = segEnd - (1.0 + pw1);
            if (e0 < 0.0 && e1 >= 0.0 && e1 > e0)
                addDiscontinuity(1.0, uSeg0 + (-e0 / (e1 - e0)) * segDur, prevVal, curVal);
        };

        // Run oscillators, mixer, AC-coupling DC blocker, and 4-pole ladder filter
        // at true 2x oversampling so there is zero zero-order-hold imaging,
        // 4x less PolyBLEP sinc^2 high-frequency fundamental droop, and clean
        // narrow-pulse/hard-sync behavior across the playable range.
        double filtSum = 0.0;
        for (int os = 0; os < 2; ++os)
        {
            // Advance Osc B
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

            double sigB = 0.0;
            int activeWavesB = 0;
            if (p.oscBSaw)
            {
                // Rising sawtooth matching CEM3340/SSM2030 hardware, LFO saw, and
                // standard synth glyphs; aligned to -sin(2*pi*t) with Tri & Pulse.
                double sawB = (2.0 * phaseB - 1.0) - polyBlep(phaseB, dtB);
                sigB += sawB;
                ++activeWavesB;
            }
            if (p.oscBTri)
            {
                double tp = phaseB + 0.25;
                if (tp >= 1.0)
                    tp -= 1.0;
                double triB = 4.0 * std::abs(tp - 0.5) - 1.0;
                triB += 8.0 * polyBlamp(wrap01(phaseB - 0.25), dtB);
                triB -= 8.0 * polyBlamp(wrap01(phaseB - 0.75), dtB);
                sigB += triB;
                ++activeWavesB;
            }
            if (p.oscBPulse)
            {
                // Subtract analytical DC mean (1 - 2*pw) so pulse waves stay
                // zero-mean while sharing -sin(2*pi*t) phase with rising Saw & Tri.
                double pulseB = ((phaseB < pwB) ? -1.0 : 1.0) + pulseDcB;
                pulseB -= polyBlep(phaseB, dtB);
                pulseB += polyBlep(wrap01(phaseB - pwB), dtB);
                sigB += pulseB;
                ++activeWavesB;
            }
            if (activeWavesB > 1)
                sigB /= std::sqrt(static_cast<double>(activeWavesB));
            if (!finiteValue(sigB))
                sigB = 0.0;

            const double subPolyOscB = polyOscBAmt * lastOscB;
            lastOscB = sigB;

            // Osc A pitch + Poly-Mod + LFO + Hard Sync
            double dtA = staticDtA;
            if (audioModFreqA)
            {
                const double rawFreqA = currentNoteFreq * std::pow(2.0, (baseSemiA + subPolyOscB * 24.0) / 12.0);
                const double freqA = finiteValue(rawFreqA) ? std::clamp(rawFreqA, 8.0, sampleRate * 0.45) : 8.0;
                dtA = freqA / oversampledRate;
            }

            const double pwA = audioModPWA ? std::clamp(basePwA + subPolyOscB * 0.35, 0.04, 0.96) : staticPwA;
            const double pulseDcA = 2.0 * pwA - 1.0;

            if (!hasPrevOscA)
            {
                prevOscASaw = 2.0 * phaseA - 1.0;
                prevOscAPulse = ((phaseA < pwA) ? -1.0 : 1.0) + pulseDcA;
                prevPwA = pwA;
                hasPrevOscA = true;
            }

            // Raw previous samples hold no premature BLEP; all discontinuities
            // inside [n-1, n] are applied as exact two-sided (prev, cur) pairs.
            double curSawA = 0.0;
            double curPulseA = 0.0;
            const double pA0 = phaseA;
            if (p.oscASync && oscBWrapped)
            {
                const double pBefore = pA0 + dtA * uB;
                const double pSyncMod = wrap01(pBefore);
                const double pReset = dtA * fracB;
                const double nextPhaseA = wrap01(pReset);
                const double pwMid = prevPwA + (pwA - prevPwA) * uB;

                curSawA = 2.0 * nextPhaseA - 1.0;
                curPulseA = ((nextPhaseA < pwA) ? -1.0 : 1.0) + pulseDcA;

                // Free-running natural wrap / pulse edges before sync at uB
                if (pBefore >= 1.0 && pBefore > pA0)
                    addDiscontinuity(-1.0, (1.0 - pA0) / dtA, prevOscASaw, curSawA);
                handlePulseSegment(pA0, pBefore, prevPwA, pwMid, 0.0, uB, prevOscAPulse, curPulseA);

                // Hard-sync reset from pSyncMod to 0 at uB
                addDiscontinuity(-pSyncMod, uB, prevOscASaw, curSawA);
                if (pSyncMod >= pwMid)
                    addDiscontinuity(-1.0, uB, prevOscAPulse, curPulseA);

                // Post-sync narrow-pulse crossing on [0, pReset]
                handlePulseSegment(0.0, pReset, pwMid, pwA, uB, fracB, prevOscAPulse, curPulseA);

                phaseA = nextPhaseA;
            }
            else
            {
                const double pEnd = pA0 + dtA;
                const double nextPhaseA = wrap01(pEnd);

                curSawA = 2.0 * nextPhaseA - 1.0;
                curPulseA = ((nextPhaseA < pwA) ? -1.0 : 1.0) + pulseDcA;

                if (pEnd >= 1.0 && pEnd > pA0)
                    addDiscontinuity(-1.0, (1.0 - pA0) / dtA, prevOscASaw, curSawA);
                handlePulseSegment(pA0, pEnd, prevPwA, pwA, 0.0, 1.0, prevOscAPulse, curPulseA);

                phaseA = nextPhaseA;
            }

            const double emitSawA = prevOscASaw;
            const double emitPulseA = prevOscAPulse;
            prevOscASaw = curSawA;
            prevOscAPulse = curPulseA;
            prevPwA = pwA;

            double sigA = 0.0;
            int activeWavesA = 0;
            if (p.oscASaw)
            {
                sigA += emitSawA;
                ++activeWavesA;
            }
            if (p.oscAPulse)
            {
                sigA += emitPulseA;
                ++activeWavesA;
            }
            if (activeWavesA > 1)
                sigA /= std::sqrt(static_cast<double>(activeWavesA));
            if (!finiteValue(sigA))
                sigA = 0.0;

            // White noise generator (xorshift32)
            xorshift32(noiseState);
            const double noise = (static_cast<double>(noiseState & 0xFFFFu) / 32767.5) - 1.0;

            // Clean linear mixer (no hidden limiter / 0.65 cut before the filter)
            const double mixed = (sigA * mixOscA + sigB * mixOscB + noise * mixNoise * 0.55) * 0.5;

            // Textbook 5 Hz AC-coupling DC blocker before the nonlinear ladder
            // filter (matching Prophet-5 hardware schematic AC coupling; removes
            // residual DC from asymmetric hard-sync waves without touching bass).
            const double dcFree = mixed - dcX1 + dcR * dcY1;
            dcX1 = finiteValue(mixed) ? mixed : 0.0;
            dcY1 = finiteValue(dcFree) ? dcFree : 0.0;

            const double totalCutoff = audioModFilter
                                           ? cutoffHz * slopCutoff * std::pow(2.0, baseFilterOct + subPolyOscB * 2.5)
                                           : staticTotalCutoff;

            filtSum += filter.processSubSample(dcY1, totalCutoff, resonance);
        }

        const double filtered = 0.5 * filtSum;

        // VCA with velocity sensitivity
        const double velGain = (1.0 - velocitySens) + velocitySens * static_cast<double>(velocity);
        const double voiceOut = filtered * aEnv * velGain;

        // Gentle stereo pan spread only when unisonDetune > 0 (cached per voice)
        const double panOffset = (static_cast<double>(voiceIndex - 2) / 2.0) * unisonDetune * 0.45;
        if (panOffset != lastPanOffset)
        {
            lastPanOffset = panOffset;
            const double angle = (panOffset + 1.0) * 0.25 * 3.14159265358979323846;
            lastPanL = std::cos(angle);
            lastPanR = std::sin(angle);
        }
        const double panL = lastPanL;
        const double panR = lastPanR;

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
    double lastOscB = 0.0;
    double prevOscASaw = 0.0;
    double prevOscAPulse = 0.0;
    double prevPwA = 0.5;
    bool hasPrevOscA = false;
    double dcR = 0.99964;
    double dcX1 = 0.0;
    double dcY1 = 0.0;
    double lastVoiceOutL = 0.0;
    double lastVoiceOutR = 0.0;
    double declickL = 0.0;
    double declickR = 0.0;
    int declickLeft = 0;
    int declickTotal = 64;
    double lastPanOffset = 999.0;
    double lastPanL = 0.7071067811865476;
    double lastPanR = 0.7071067811865476;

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
        prepare(44100.0);
    }

    void prepare(double sr) noexcept
    {
        sampleRate = sanitizeSampleRate(sr);
        paramSmoothCoeff = 1.0 - std::exp(-1.0 / (0.005 * sampleRate));
        lfoSlewCoeff = 1.0 - std::exp(-1.0 / (0.00035 * sampleRate));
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
        wasUnison = false;
        heldNotes.fill(-1);
        heldVelocities.fill(0.0f);
        heldNoteCount = 0;
        lastNoteFreq = -1.0;
        lfoPhase = 0.0;
        smoothedLfo = 0.0;
        pitchBendSemitones = 0.0;
        modWheel = 0.0;
        smoothedPitchBend = 0.0;
        smoothedModWheel = 0.0;
        smoothedUnisonGain = 1.0;
        smoothInitialized = false;
        sustainPedal = false;
        scopeDecim = 0;
        scopeWriteIndex.store(0u, std::memory_order_relaxed);
        for (auto& s : scopeRing)
            s.store(0.0f, std::memory_order_relaxed);
        voiceMask.store(0u, std::memory_order_relaxed);
    }

    void allNotesOff() noexcept
    {
        heldNotes.fill(-1);
        heldVelocities.fill(0.0f);
        heldNoteCount = 0;
        unisonActiveNote = -1;
        sustainPedal = false;
        for (auto& v : voices)
            v.releaseNote();
    }

    void allSoundOff() noexcept
    {
        heldNotes.fill(-1);
        heldVelocities.fill(0.0f);
        heldNoteCount = 0;
        unisonActiveNote = -1;
        sustainPedal = false;
        smoothInitialized = false;
        for (auto& v : voices)
            v.reset();
        voiceMask.store(0u, std::memory_order_relaxed);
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

        const bool wasAllInactive = !anyVoiceActive();
        if (wasAllInactive)
            smoothInitialized = false;

        pushHeldNote(midiNote, velocity);

        const double newFreq = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        const double glideFrom = (finiteValue(p.glideSec) && p.glideSec > 0.001f && lastNoteFreq > 0.0) ? lastNoteFreq : -1.0;
        lastNoteFreq = newFreq;

        if (p.unison)
        {
            const bool switchingFromPoly = !wasUnison && !wasAllInactive;
            wasUnison = true;
            unisonActiveNote = midiNote;

            static constexpr std::array<double, kNumVoices> kUnisonStartPhasesA { 0.00, 0.09, 0.23, 0.37, 0.53 };
            static constexpr std::array<double, kNumVoices> kUnisonStartPhasesB { 0.00, 0.14, 0.29, 0.44, 0.61 };
            const double detune = sanitizeParam(p.unisonDetune, 0.0, 1.0, 0.0);
            const double drift = sanitizeParam(p.vintageDrift, 0.0, 1.0, 0.0);
            const double phaseSpread = std::clamp(detune * 2.0 + drift, 0.0, 1.0);

            for (int i = 0; i < kNumVoices; ++i)
            {
                const double phA = wasAllInactive ? (kUnisonStartPhasesA[static_cast<size_t>(i)] * phaseSpread) : 0.0;
                const double phB = wasAllInactive ? (kUnisonStartPhasesB[static_cast<size_t>(i)] * phaseSpread) : 0.0;
                voices[static_cast<size_t>(i)].startNote(midiNote, velocity, ++noteAge, wasAllInactive,
                                                         glideFrom, phA, phB, switchingFromPoly);
            }
            return;
        }
        wasUnison = false;
        unisonActiveNote = -1;

        // 1. Retrigger voice if already playing this note
        for (int i = 0; i < kNumVoices; ++i)
        {
            if (voices[static_cast<size_t>(i)].getNoteNumber() == midiNote && voices[static_cast<size_t>(i)].isActive())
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
        removeHeldNote(midiNote);

        if (p.unison && unisonActiveNote >= 0)
        {
            if (midiNote == unisonActiveNote)
            {
                if (heldNoteCount > 0)
                {
                    const int fallbackNote = heldNotes[static_cast<size_t>(heldNoteCount - 1)];
                    const float fallbackVel = heldVelocities[static_cast<size_t>(heldNoteCount - 1)];
                    unisonActiveNote = fallbackNote;
                    lastNoteFreq = 440.0 * std::pow(2.0, (static_cast<double>(fallbackNote) - 69.0) / 12.0);
                    for (int i = 0; i < kNumVoices; ++i)
                        voices[static_cast<size_t>(i)].startNote(fallbackNote, fallbackVel, ++noteAge, false, -1.0);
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
            if (anySustainHeld && heldNoteCount == 0)
                unisonActiveNote = -1;
        }
    }

    void handlePitchBend(int raw14Bit) noexcept
    {
        raw14Bit = std::clamp(raw14Bit, 0, 16383);
        const double norm = (static_cast<double>(raw14Bit) - 8192.0) / 8192.0;
        pitchBendSemitones = norm * 2.0; // Classic +/- 2 semitones
    }

    void handleModWheel(int value7Bit) noexcept
    {
        value7Bit = std::clamp(value7Bit, 0, 127);
        modWheel = static_cast<double>(value7Bit) / 127.0;
    }

    void processSample(const SynthParams& p, double& outL, double& outR) noexcept
    {
        const bool voicesActive = anyVoiceActive();
        auto smoothTo = [this, voicesActive](double& state, double target) noexcept
        {
            if (!smoothInitialized || !voicesActive || std::abs(target - state) < 1.0e-6)
                state = target;
            else
                state += (target - state) * paramSmoothCoeff;
        };

        const double targetCutoff = sanitizeParam(p.cutoffHz, 20.0, 18000.0, 2800.0);
        const double targetLogCut = std::log2(targetCutoff);
        if (!smoothInitialized || !voicesActive || std::abs(targetLogCut - smoothedLogCutoff) < 1.0e-6)
        {
            smoothedLogCutoff = targetLogCut;
            smoothedCutoffHz = targetCutoff;
        }
        else
        {
            smoothedLogCutoff += (targetLogCut - smoothedLogCutoff) * paramSmoothCoeff;
            smoothedCutoffHz = std::clamp(std::exp2(smoothedLogCutoff), 20.0, 18000.0);
        }

        smoothTo(smoothedOscBFineCents, sanitizeParam(p.oscBFineCents, -100.0, 100.0, 0.0));
        smoothTo(smoothedOscAPW,        sanitizeParam(p.oscAPW, 0.05, 0.95, 0.5));
        smoothTo(smoothedOscBPW,        sanitizeParam(p.oscBPW, 0.05, 0.95, 0.5));
        smoothTo(smoothedMixOscA,       sanitizeParam(p.mixOscA, 0.0, 1.0, 0.0));
        smoothTo(smoothedMixOscB,       sanitizeParam(p.mixOscB, 0.0, 1.0, 0.0));
        smoothTo(smoothedMixNoise,      sanitizeParam(p.mixNoise, 0.0, 1.0, 0.0));
        smoothTo(smoothedPolyFilEnv,    sanitizeParam(p.polyModFilEnv, 0.0, 1.0, 0.0));
        smoothTo(smoothedPolyOscB,      sanitizeParam(p.polyModOscB, 0.0, 1.0, 0.0));
        smoothTo(smoothedLfoFreqHz,     sanitizeParam(p.lfoFreqHz, 0.1, 25.0, 3.5));
        smoothTo(smoothedLfoAmount,     sanitizeParam(p.lfoAmount, 0.0, 1.0, 0.0));
        smoothTo(smoothedResonance,     sanitizeParam(p.resonance, 0.0, 1.0, 0.0));
        smoothTo(smoothedFilterEnvAmt,  sanitizeParam(p.filterEnvAmt, -1.0, 1.0, 0.0));
        smoothTo(smoothedUnisonDetune,  sanitizeParam(p.unisonDetune, 0.0, 1.0, 0.0));
        smoothTo(smoothedMasterTune,    sanitizeParam(p.masterTuneCents, -100.0, 100.0, 0.0));
        smoothTo(smoothedMasterVolume,  sanitizeParam(p.masterVolume, 0.0, 1.0, 0.0));
        smoothTo(smoothedPitchBend,     sanitizeParam(pitchBendSemitones, -12.0, 12.0, 0.0));
        smoothTo(smoothedModWheel,      sanitizeParam(modWheel, 0.0, 1.0, 0.0));

        // Equal-power normalization for 5 stacked unison voices on one key;
        // poly mode stays at exact unity (1.0) with no hidden limiter or bus cut.
        const double targetUnisonGain = p.unison ? (1.0 / std::sqrt(static_cast<double>(kNumVoices))) : 1.0;
        smoothTo(smoothedUnisonGain, targetUnisonGain);
        smoothInitialized = true;

        SynthParams sp = p;
        sp.oscBFineCents   = static_cast<float>(smoothedOscBFineCents);
        sp.oscAPW          = static_cast<float>(smoothedOscAPW);
        sp.oscBPW          = static_cast<float>(smoothedOscBPW);
        sp.mixOscA         = static_cast<float>(smoothedMixOscA);
        sp.mixOscB         = static_cast<float>(smoothedMixOscB);
        sp.mixNoise        = static_cast<float>(smoothedMixNoise);
        sp.polyModFilEnv   = static_cast<float>(smoothedPolyFilEnv);
        sp.polyModOscB     = static_cast<float>(smoothedPolyOscB);
        sp.lfoFreqHz       = static_cast<float>(smoothedLfoFreqHz);
        sp.lfoAmount       = static_cast<float>(smoothedLfoAmount);
        sp.cutoffHz        = static_cast<float>(smoothedCutoffHz);
        sp.resonance       = static_cast<float>(smoothedResonance);
        sp.filterEnvAmt    = static_cast<float>(smoothedFilterEnvAmt);
        sp.unisonDetune    = static_cast<float>(smoothedUnisonDetune);
        sp.masterTuneCents = static_cast<float>(smoothedMasterTune);

        // Advance shared LFO
        lfoPhase = wrap01(lfoPhase + smoothedLfoFreqHz / sampleRate);

        double rawLfo = 0.0;
        if (sp.lfoWave == 0) // Rising Saw (matches Osc A/B)
            rawLfo = 2.0 * lfoPhase - 1.0;
        else if (sp.lfoWave == 2) // Square
            rawLfo = (lfoPhase < 0.5) ? 1.0 : -1.0;
        else // Triangle (default safe fallback for invalid wave index)
        {
            double tp = lfoPhase + 0.25;
            if (tp >= 1.0)
                tp -= 1.0;
            rawLfo = 4.0 * std::abs(tp - 0.5) - 1.0;
        }
        smoothedLfo += (rawLfo - smoothedLfo) * lfoSlewCoeff;

        // Combine panel mod amount and CC1 without a dead zone when lfoAmt > 0
        const double effectiveLfoAmt = std::clamp(smoothedLfoAmount + smoothedModWheel * (1.0 - smoothedLfoAmount), 0.0, 1.0);
        const double lfoVal = smoothedLfo * effectiveLfoAmt;

        double sumL = 0.0;
        double sumR = 0.0;
        static constexpr std::array<double, kNumVoices> kUnisonOffsets { -0.50, -0.25, 0.0, 0.25, 0.50 };

        for (int i = 0; i < kNumVoices; ++i)
        {
            const double spread = sp.unison
                                    ? (kUnisonOffsets[static_cast<size_t>(i)] * smoothedUnisonDetune * 0.45)
                                    : 0.0;
            voices[static_cast<size_t>(i)].renderSample(sp, lfoVal, smoothedPitchBend, spread, sumL, sumR);
        }

        if (!finiteValue(sumL))
            sumL = 0.0;
        if (!finiteValue(sumR))
            sumR = 0.0;

        // Output gain staging: keep full dynamic range with no hidden 0 dBFS
        // limiter/soft-clipper on the master bus. Only the hard [-2.0, 2.0]
        // (+6 dBFS) safety clamp protects against math-bug blasts.
        const double gain = smoothedMasterVolume * smoothedUnisonGain;
        outL = std::clamp(sumL * gain, -2.0, 2.0);
        outR = std::clamp(sumR * gain, -2.0, 2.0);
        if (!finiteValue(outL))
            outL = 0.0;
        if (!finiteValue(outR))
            outR = 0.0;

        // Decimated oscilloscope ring update (every 4 samples)
        if ((scopeDecim++ & 3) == 0)
        {
            const uint32_t idx = scopeWriteIndex.load(std::memory_order_relaxed);
            scopeRing[idx % kScopeSize].store(static_cast<float>((outL + outR) * 0.5), std::memory_order_relaxed);
            scopeWriteIndex.store(idx + 1, std::memory_order_release);
        }
    }

    void publishTelemetry() noexcept
    {
        uint32_t mask = 0u;
        for (int i = 0; i < kNumVoices; ++i)
        {
            if (voices[static_cast<size_t>(i)].isActive())
                mask |= (1u << static_cast<uint32_t>(i));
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
    static constexpr int kMaxHeldNotes = 16;

    bool anyVoiceActive() const noexcept
    {
        for (const auto& v : voices)
            if (v.isActive())
                return true;
        return false;
    }

    void pushHeldNote(int midiNote, float velocity) noexcept
    {
        removeHeldNote(midiNote);
        if (heldNoteCount >= kMaxHeldNotes)
        {
            for (int i = 1; i < kMaxHeldNotes; ++i)
            {
                heldNotes[static_cast<size_t>(i - 1)] = heldNotes[static_cast<size_t>(i)];
                heldVelocities[static_cast<size_t>(i - 1)] = heldVelocities[static_cast<size_t>(i)];
            }
            heldNoteCount = kMaxHeldNotes - 1;
        }
        heldNotes[static_cast<size_t>(heldNoteCount)] = midiNote;
        heldVelocities[static_cast<size_t>(heldNoteCount)] = velocity;
        ++heldNoteCount;
    }

    void removeHeldNote(int midiNote) noexcept
    {
        int writeIdx = 0;
        for (int i = 0; i < heldNoteCount; ++i)
        {
            if (heldNotes[static_cast<size_t>(i)] != midiNote)
            {
                heldNotes[static_cast<size_t>(writeIdx)] = heldNotes[static_cast<size_t>(i)];
                heldVelocities[static_cast<size_t>(writeIdx)] = heldVelocities[static_cast<size_t>(i)];
                ++writeIdx;
            }
        }
        heldNoteCount = writeIdx;
    }

    double sampleRate = 44100.0;
    std::array<ProphetVoice, kNumVoices> voices;
    int nextRoundRobin = 0;
    int unisonActiveNote = -1;
    bool wasUnison = false;
    std::array<int, kMaxHeldNotes> heldNotes {};
    std::array<float, kMaxHeldNotes> heldVelocities {};
    int heldNoteCount = 0;
    uint64_t noteAge = 0;
    double lastNoteFreq = -1.0;

    double lfoPhase = 0.0;
    double lfoSlewCoeff = 0.0628;
    double smoothedLfo = 0.0;
    double pitchBendSemitones = 0.0;
    double modWheel = 0.0;
    bool sustainPedal = false;

    double paramSmoothCoeff = 0.0045;
    bool smoothInitialized = false;
    double smoothedOscBFineCents = 0.0;
    double smoothedOscAPW = 0.5;
    double smoothedOscBPW = 0.5;
    double smoothedMixOscA = 0.78;
    double smoothedMixOscB = 0.72;
    double smoothedMixNoise = 0.0;
    double smoothedPolyFilEnv = 0.0;
    double smoothedPolyOscB = 0.0;
    double smoothedLfoFreqHz = 3.5;
    double smoothedLfoAmount = 0.0;
    double smoothedLogCutoff = 11.4512;
    double smoothedCutoffHz = 2800.0;
    double smoothedResonance = 0.18;
    double smoothedFilterEnvAmt = 0.35;
    double smoothedUnisonDetune = 0.22;
    double smoothedMasterTune = 0.0;
    double smoothedMasterVolume = 0.75;
    double smoothedPitchBend = 0.0;
    double smoothedModWheel = 0.0;
    double smoothedUnisonGain = 1.0;

    uint32_t scopeDecim = 0;
    std::array<std::atomic<float>, kScopeSize> scopeRing;
    std::atomic<uint32_t> scopeWriteIndex { 0 };
    std::atomic<uint32_t> voiceMask { 0 };
};
} // namespace prophet5
