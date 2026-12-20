#pragma once

// =============================================================================
//  Prophet-5 DSP core. Pure C++20, no JUCE dependency (the headless tests
//  compile this header on its own).
//
//  Per-voice signal flow, run at 2x the host sample rate:
//
//    Osc B (free running: saw / tri / pulse)
//      -> Osc A (slave: saw / pulse, optional hard sync to B, poly-mod from B)
//      -> mixer (+ noise) -> 5 Hz AC coupling -> 4-pole TPT ladder
//      -> 63-tap half-band decimator -> VCA (amp env x velocity) -> pan
//
//  Every waveform discontinuity (phase wrap, pulse-width edge, hard-sync reset,
//  triangle corner) is band-limited from its exact sub-sample time with
//  PolyBLEP / PolyBLAMP, using one sub-sample of look-ahead.
// =============================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace prophet5
{

inline constexpr int kNumVoices = 5;
inline constexpr int kScopeSize = 128;
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;
inline constexpr double kC4Hz = 261.6255653005986;
inline constexpr double kInvSqrt2 = 0.70710678118654752440;
inline constexpr double kInvSqrt3 = 0.57735026918962576451;

// ---- Tweakable voicing constants -------------------------------------------------
// Maximum modulation depths at 100 %. The LFO amount knob is squared (audio taper).
inline constexpr double kLfoFreqSemis      = 12.0;   // LFO -> Freq A / B, +/- semitones
inline constexpr double kLfoPulseWidth     = 0.40;   // LFO -> PW A / B, +/- width
inline constexpr double kLfoFilterOctaves  = 3.5;    // LFO -> cutoff, +/- octaves
inline constexpr double kFilterEnvOctaves  = 7.5;    // filter envelope at +100 %, octaves
inline constexpr double kLoFreqScale       = 1.0 / 64.0; // Osc B "LO" = 6 octaves down
inline constexpr double kThermalDriftSemis = 0.05;   // slow per-voice drift at Vintage 100 %
inline constexpr double kUnisonSpreadSemis = 0.45;   // unison detune scale at Spread 100 %
inline constexpr double kUnisonVoiceGain   = 0.45;   // ~ 1/sqrt(5): five stacked voices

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

// -----------------------------------------------------------------------------
//  Small helpers
// -----------------------------------------------------------------------------

// Bitwise finite check: unlike std::isfinite, this is not optimised away by
// MSVC's /fp:fast release setting.
inline bool finiteValue(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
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

inline std::uint32_t xorshift32(std::uint32_t& state) noexcept
{
    if (state == 0u)
        state = 0x9E3779B9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

inline double midiNoteToHz(double note) noexcept
{
    return 440.0 * std::exp2((note - 69.0) / 12.0);
}

// Pade (7,6) tanh, error < 2e-5 on [-5, 5], exactly +/-1 outside. Monotonic, slope <= 1.
inline double fastTanh(double x) noexcept
{
    if (x >= 5.0)
        return 1.0;
    if (x <= -5.0)
        return -1.0;
    const double x2 = x * x;
    const double num = x * (135135.0 + x2 * (17325.0 + x2 * (378.0 + x2)));
    const double den = 135135.0 + x2 * (62370.0 + x2 * (3150.0 + x2 * 28.0));
    return std::clamp(num / den, -1.0, 1.0);
}

// 0 at phase 0, +1 at 0.25, 0 at 0.5, -1 at 0.75.
inline double triangleFromPhase(double p) noexcept
{
    if (p < 0.25)
        return 4.0 * p;
    if (p < 0.75)
        return 2.0 - 4.0 * p;
    return 4.0 * p - 4.0;
}

// -----------------------------------------------------------------------------
//  Event based band-limiting.
//  'a' is the fraction of the current sub-sample step that has elapsed since the
//  discontinuity (0 = it happened exactly now, 1 = at the previous sample).
//  'before' corrects the sample that is still waiting to be emitted, 'after'
//  corrects the freshly computed one.
// -----------------------------------------------------------------------------

// Step of height 2*h (PolyBLEP, 2-point).
inline void addBlepEvent(double h, double a, double& before, double& after) noexcept
{
    a = std::clamp(a, 0.0, 1.0);
    const double u = 1.0 - a;
    before += h * a * a;
    after -= h * u * u;
}

// Slope change of 'slopeChange' per sample (PolyBLAMP, 2-point).
inline void addBlampEvent(double slopeChange, double a, double& before, double& after) noexcept
{
    a = std::clamp(a, 0.0, 1.0);
    const double u = 1.0 - a;
    before += slopeChange * a * a * a * (1.0 / 6.0);
    after += slopeChange * u * u * u * (1.0 / 6.0);
}

// Did the phase pass 'edge' (or edge + 1) while moving from p0 up to pEnd?
// 'pRef' is the nominal end-of-step phase, used to express the crossing time.
inline bool edgeCrossed(double p0, double pEnd, double pRef, double dt, double edge, double& a) noexcept
{
    if (p0 < edge && edge <= pEnd)
    {
        a = (pRef - edge) / dt;
        return true;
    }
    const double wrapped = edge + 1.0;
    if (p0 < wrapped && wrapped <= pEnd)
    {
        a = (pRef - wrapped) / dt;
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------
//  63-tap Kaiser half-band decimator (2x -> 1x). Passband flat to ~0.41 fs,
//  stopband > 80 dB from ~0.59 fs.
// -----------------------------------------------------------------------------
inline constexpr int kHalfbandPairs = 16; // non-zero taps per side (offsets 1, 3, ... 31)

inline double besselI0(double x) noexcept
{
    const double q = 0.25 * x * x;
    double term = 1.0;
    double sum = 1.0;
    for (int k = 1; k < 60; ++k)
    {
        term *= q / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < 1.0e-14 * sum)
            break;
    }
    return sum;
}

struct HalfbandKernel
{
    double center = 0.5;
    std::array<double, kHalfbandPairs> side {};

    HalfbandKernel() noexcept
    {
        const double beta = 8.0;
        const double norm = besselI0(beta);
        const double halfWidth = static_cast<double>(2 * kHalfbandPairs);
        double sum = 0.5;
        for (int m = 0; m < kHalfbandPairs; ++m)
        {
            const double j = static_cast<double>(2 * m + 1);
            const double r = j / halfWidth;
            const double window = besselI0(beta * std::sqrt(1.0 - r * r)) / norm;
            const double ideal = ((m & 1) != 0 ? -1.0 : 1.0) / (kPi * j); // sin(pi*j/2)/(pi*j)
            const double tap = ideal * window;
            side[static_cast<std::size_t>(m)] = tap;
            sum += 2.0 * tap;
        }
        center = 0.5 / sum; // unity gain at DC
        for (auto& s : side)
            s /= sum;
    }
};

inline const HalfbandKernel& halfbandKernel() noexcept
{
    static const HalfbandKernel kernel;
    return kernel;
}

class HalfbandDecimator
{
public:
    void reset() noexcept
    {
        history.fill(0.0);
        writePos = 0;
    }

    // Push two samples, then read one output.
    void push(double x) noexcept
    {
        history[static_cast<std::size_t>(writePos)] = x;
        writePos = (writePos + 1) & kMask;
    }

    double output() const noexcept
    {
        const HalfbandKernel& k = halfbandKernel();
        double acc = k.center * tap(kCenterDelay);
        for (int m = 0; m < kHalfbandPairs; ++m)
        {
            const int j = 2 * m + 1;
            acc += k.side[static_cast<std::size_t>(m)] * (tap(kCenterDelay - j) + tap(kCenterDelay + j));
        }
        return acc;
    }

private:
    static constexpr int kLength = 64;
    static constexpr int kMask = kLength - 1;
    static constexpr int kCenterDelay = 2 * kHalfbandPairs - 1; // 31

    double tap(int delay) const noexcept
    {
        return history[static_cast<std::size_t>((writePos + kLength - 1 - delay) & kMask)];
    }

    std::array<double, kLength> history {};
    int writePos = 0;
};

// -----------------------------------------------------------------------------
//  Analog RC ADSR envelope calibrated to exact physical time constants:
//  - Attack charges toward 1.18 with tau = T / ln(1.18 / 0.18), reaching 1.0 at T.
//  - Decay and Release obey a true RT60 law: tau = T / ln(1000), -60 dB at T.
// -----------------------------------------------------------------------------
class AnalogEnvelope
{
public:
    enum class Stage { Idle, Attack, Decay, Sustain, Release };

    void prepare(double sr) noexcept
    {
        sampleRate = sanitizeSampleRate(sr);
        sustainCoeff = 1.0 - std::exp(-1.0 / (0.012 * sampleRate));
        attackCache = {};
        decayCache = {};
        releaseCache = {};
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

        switch (stage)
        {
            case Stage::Idle:
                level = 0.0;
                break;

            case Stage::Attack:
            {
                const double t = std::max(0.0015, std::clamp(static_cast<double>(attackSec), 0.002, 5.0) * scale);
                level += (kAttackTarget - level) * coefficient(attackCache, t, kAttackTauScale);
                if (level >= 1.0)
                {
                    level = 1.0;
                    stage = Stage::Decay;
                }
                break;
            }

            case Stage::Decay:
            {
                const double t = std::max(0.003, std::clamp(static_cast<double>(decaySec), 0.005, 8.0) * scale);
                level += (sus - level) * coefficient(decayCache, t, kRt60TauScale);
                if (std::abs(level - sus) < 1.0e-5)
                {
                    level = sus;
                    stage = Stage::Sustain;
                }
                break;
            }

            case Stage::Sustain:
                level += (sus - level) * sustainCoeff;
                break;

            case Stage::Release:
            {
                const double t = std::max(0.003, std::clamp(static_cast<double>(releaseSec), 0.005, 8.0) * scale);
                level -= level * coefficient(releaseCache, t, kRt60TauScale);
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
    struct StageCache
    {
        double seconds = -1.0;
        double coeff = 0.0;
    };

    // One-pole coefficient for a time knob; exp() only runs when the knob moves.
    double coefficient(StageCache& cache, double seconds, double tauScale) const noexcept
    {
        if (seconds != cache.seconds)
        {
            cache.seconds = seconds;
            cache.coeff = 1.0 - std::exp(-1.0 / (seconds * sampleRate * tauScale));
        }
        return cache.coeff;
    }

    static constexpr double kAttackTarget = 1.18;
    static constexpr double kAttackTauScale = 1.0 / 1.8803128839009652; // 1 / ln(1.18 / 0.18)
    static constexpr double kRt60TauScale = 1.0 / 6.907755278982137;    // 1 / ln(1000)

    double sampleRate = 44100.0;
    double sustainCoeff = 0.0019;
    Stage stage = Stage::Idle;
    double level = 0.0;
    StageCache attackCache;
    StageCache decayCache;
    StageCache releaseCache;
};

// -----------------------------------------------------------------------------
//  2x oversampled 4-pole nonlinear resonant lowpass (SSM2040 / CEM3320 spirit).
//    dy1/dt = wc * (tanh(x - k*y4) - tanh(y1))
//    dy_i/dt = wc * (tanh(y_{i-1}) - tanh(y_i)),  i = 2..4,   k = 4 * resonance
//  Trapezoidal (TPT / ZDF) discretisation, solved per sub-sample by a 4-D Newton
//  iteration that exploits the bidiagonal Jacobian. The previous solution is the
//  starting point, so it normally converges in 2-3 iterations.
// -----------------------------------------------------------------------------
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
        o1 = o2 = o3 = o4 = 0.0;
    }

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

        double y1 = o1;
        double y2 = o2;
        double y3 = o3;
        double y4 = o4;

        for (int it = 0; it < kMaxNewtonIterations; ++it)
        {
            const double t0 = fastTanh(input - k * y4);
            const double t1 = fastTanh(y1);
            const double t2 = fastTanh(y2);
            const double t3 = fastTanh(y3);
            const double t4 = fastTanh(y4);

            const double f1 = y1 - s1 - g * (t0 - t1);
            const double f2 = y2 - s2 - g * (t1 - t2);
            const double f3 = y3 - s3 - g * (t2 - t3);
            const double f4 = y4 - s4 - g * (t3 - t4);

            const double maxF = std::max(std::max(std::abs(f1), std::abs(f2)),
                                         std::max(std::abs(f3), std::abs(f4)));
            if (maxF < kNewtonTolerance)
                break;

            const double d0 = std::max(0.0, 1.0 - t0 * t0);
            const double d1 = std::max(0.0, 1.0 - t1 * t1);
            const double d2 = std::max(0.0, 1.0 - t2 * t2);
            const double d3 = std::max(0.0, 1.0 - t3 * t3);
            const double d4 = std::max(0.0, 1.0 - t4 * t4);

            const double a1 = 1.0 + g * d1;
            const double a2 = 1.0 + g * d2;
            const double a3 = 1.0 + g * d3;
            const double a4 = 1.0 + g * d4;

            const double p1 = -f1 / a1;
            const double q1 = -(g * k * d0) / a1;
            const double p2 = (-f2 + g * d1 * p1) / a2;
            const double q2 = (g * d1 * q1) / a2;
            const double p3 = (-f3 + g * d2 * p2) / a3;
            const double q3 = (g * d2 * q2) / a3;

            const double dy4 = (-f4 + g * d3 * p3) / (a4 - g * d3 * q3);

            y1 += p1 + q1 * dy4;
            y2 += p2 + q2 * dy4;
            y3 += p3 + q3 * dy4;
            y4 += dy4;
        }

        s1 = 2.0 * y1 - s1;
        s2 = 2.0 * y2 - s2;
        s3 = 2.0 * y3 - s3;
        s4 = 2.0 * y4 - s4;
        o1 = y1;
        o2 = y2;
        o3 = y3;
        o4 = y4;

        if (!finiteValue(y4) || std::abs(y4) > 100.0 ||
            !finiteValue(s1) || !finiteValue(s2) || !finiteValue(s3) || !finiteValue(s4) ||
            std::abs(s1) > 100.0 || std::abs(s2) > 100.0 || std::abs(s3) > 100.0 || std::abs(s4) > 100.0)
        {
            reset();
            return 0.0;
        }
        return y4;
    }

    // Host-rate convenience wrapper (zero-order hold in, 2-tap average out).
    // The voices call processSubSample() directly and use the half-band decimator.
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
    static constexpr int kMaxNewtonIterations = 6;
    static constexpr double kNewtonTolerance = 1.0e-10;

    double sampleRate = 44100.0;
    double oversampledRate = 88200.0;
    double s1 = 0.0, s2 = 0.0, s3 = 0.0, s4 = 0.0; // TPT integrator states
    double o1 = 0.0, o2 = 0.0, o3 = 0.0, o4 = 0.0; // last solution (Newton start)
};

// Per-sample modulation handed from the engine to each voice.
struct VoiceMod
{
    double lfo = 0.0;        // depth-scaled bipolar LFO
    double bendSemi = 0.0;   // pitch wheel, semitones
    double unisonSemi = 0.0; // unison detune offset, semitones
    double pan = 0.0;        // -1 .. +1
    double gain = 1.0;       // unison trim
};

// -----------------------------------------------------------------------------
//  One Prophet-5 voice.
// -----------------------------------------------------------------------------
class ProphetVoice
{
public:
    void prepare(int idx, double sr) noexcept
    {
        voiceIndex = std::clamp(idx, 0, kNumVoices - 1);
        sampleRate = sanitizeSampleRate(sr);
        oversampledRate = sampleRate * 2.0;
        filterEnv.prepare(sampleRate);
        ampEnv.prepare(sampleRate);
        filter.prepare(sampleRate);
        (void) halfbandKernel(); // build the decimator table here, never on the audio thread

        // Per-voice component tolerances (scaled by the Vintage knob).
        static constexpr std::array<double, kNumVoices> kPitchOffsets  { -0.12,  0.10, -0.05,  0.13, -0.08 }; // semitones
        static constexpr std::array<double, kNumVoices> kCutoffOffsets {  0.89,  1.09,  0.96,  1.12,  0.93 };
        static constexpr std::array<double, kNumVoices> kEnvScale      {  0.88,  1.12,  0.95,  1.14,  0.86 };
        static constexpr std::array<double, kNumVoices> kDriftRates    {  0.061, 0.087, 0.049, 0.103, 0.073 }; // Hz

        const auto vi = static_cast<std::size_t>(voiceIndex);
        pitchToleranceSemi = kPitchOffsets[vi];
        cutoffTolerance = kCutoffOffsets[vi];
        envTimeScale = kEnvScale[vi];
        driftRateHz = kDriftRates[vi];

        declickTotal = std::clamp(static_cast<int>(sampleRate * 0.0015), 16, 256);
        dcR = std::exp(-kTwoPi * 5.0 / oversampledRate); // 5 Hz AC coupling at the 2x rate
        reset();
    }

    void reset() noexcept
    {
        noteNumber = -1;
        velocity = 1.0f;
        ageCounter = 0;
        sustainHeld = false;
        currentNote = 60.0;
        targetNote = 60.0;
        cachedNote = -1000.0;
        cachedNoteHz = kC4Hz;
        glideCacheSec = -1.0;
        glideCoeff = 0.0;
        phaseA = 0.0;
        phaseB = 0.0;
        primed = false;
        dcX1 = 0.0;
        dcY1 = 0.0;
        driftPhaseSlow = wrap01(static_cast<double>(voiceIndex) * 0.21);
        driftPhaseFast = wrap01(static_cast<double>(voiceIndex) * 0.37);
        noiseState = 0x9E3779B9u + static_cast<std::uint32_t>(voiceIndex) * 2654435761u;
        cachedPan = 2.0;
        panL = kInvSqrt2;
        panR = kInvSqrt2;
        lastOutL = 0.0;
        lastOutR = 0.0;
        declickL = 0.0;
        declickR = 0.0;
        declickLeft = 0;
        filterEnv.reset();
        ampEnv.reset();
        filter.reset();
        decimator.reset();
    }

    // glideFromNote < 0 means "no glide". 'crossfade' hides the jump when a busy voice is stolen.
    void startNote(int midiNote, float vel, std::uint64_t age, bool crossfade, double glideFromNote) noexcept
    {
        midiNote = std::clamp(midiNote, 0, 127);
        if (!finiteValue(vel))
            vel = 0.0f;
        vel = std::clamp(vel, 0.0f, 1.0f);

        const double newNote = static_cast<double>(midiNote);
        const bool wasActive = ampEnv.isActive();

        if (!wasActive)
        {
            // Fresh voice: oscillators restart in phase, all audio state is cleared.
            currentNote = (finiteValue(glideFromNote) && glideFromNote >= 0.0) ? glideFromNote : newNote;
            phaseA = 0.0;
            phaseB = 0.0;
            primed = false;
            dcX1 = 0.0;
            dcY1 = 0.0;
            filter.reset();
            decimator.reset();
            declickLeft = 0;
        }
        else if (crossfade)
        {
            // Voice steal: oscillators and filter keep running, output is crossfaded from the last sample.
            declickL = lastOutL;
            declickR = lastOutR;
            declickLeft = declickTotal;
        }

        noteNumber = midiNote;
        targetNote = newNote;
        velocity = vel;
        ageCounter = age;
        sustainHeld = false;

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
    std::uint64_t getAge() const noexcept { return ageCounter; }
    double getCurrentNote() const noexcept { return currentNote; }

    // 'p' must already be sanitised and smoothed by the engine.
    void renderSample(const SynthParams& p, const VoiceMod& mod, double& outLeft, double& outRight) noexcept
    {
        if (!ampEnv.isActive())
        {
            lastOutL = 0.0;
            lastOutR = 0.0;
            declickLeft = 0;
            return;
        }

        // ---- Glide: one-pole approach in note space (constant RC in the pitch CV) ----
        if (p.glideSec > 0.001f)
        {
            const double glideSec = static_cast<double>(p.glideSec);
            if (glideSec != glideCacheSec)
            {
                glideCacheSec = glideSec;
                glideCoeff = 1.0 - std::exp(-4.6 / (glideSec * sampleRate)); // settles to 99 % in glideSec
            }
            const double diff = targetNote - currentNote;
            currentNote = (std::abs(diff) < 0.005) ? targetNote : currentNote + diff * glideCoeff;
        }
        else
        {
            currentNote = targetNote;
        }
        if (currentNote != cachedNote)
        {
            cachedNote = currentNote;
            cachedNoteHz = midiNoteToHz(currentNote);
        }
        const double noteHz = cachedNoteHz;

        // ---- Analog tolerances: static per-voice error + slow thermal drift ----
        const double vintage = static_cast<double>(p.vintageDrift);
        driftPhaseSlow = wrap01(driftPhaseSlow + driftRateHz / sampleRate);
        driftPhaseFast = wrap01(driftPhaseFast + driftRateHz * 2.37 / sampleRate);
        const double thermalSemi = (0.7 * std::sin(driftPhaseSlow * kTwoPi) + 0.3 * std::sin(driftPhaseFast * kTwoPi))
                                   * kThermalDriftSemis * vintage;
        const double staticSemi = pitchToleranceSemi * vintage;
        const float envScale = static_cast<float>(1.0 + (envTimeScale - 1.0) * vintage);

        // ---- Envelopes ----
        const double fEnv = filterEnv.process(p.filAttack, p.filDecay, p.filSustain, p.filRelease, envScale);
        const double aEnv = ampEnv.process(p.ampAttack, p.ampDecay, p.ampSustain, p.ampRelease, envScale);
        const double polyFilEnv = static_cast<double>(p.polyModFilEnv) * fEnv;
        const double polyOscBAmt = static_cast<double>(p.polyModOscB);

        // ---- Pitch ----
        const double maxHz = sampleRate * 0.45;
        const double masterSemi = static_cast<double>(p.masterTuneCents) * 0.01 + mod.bendSemi + mod.unisonSemi;

        const double lfoSemiA = p.lfoDestFreqA ? mod.lfo * kLfoFreqSemis : 0.0;
        const double baseFreqA = noteHz * std::exp2((static_cast<double>(p.oscAFreqSemi) + masterSemi + lfoSemiA
                                                     + staticSemi + thermalSemi) / 12.0);
        const double basePWA = std::clamp(static_cast<double>(p.oscAPW)
                                          + (p.lfoDestPWA ? mod.lfo * kLfoPulseWidth : 0.0), 0.04, 0.96);

        const double lfoSemiB = p.lfoDestFreqB ? mod.lfo * kLfoFreqSemis : 0.0;
        const double semiB = static_cast<double>(p.oscBFreqSemi) + static_cast<double>(p.oscBFineCents) * 0.01
                             + masterSemi + lfoSemiB + staticSemi * 1.15 - thermalSemi * 0.8;
        double refHzB = p.oscBKeyTrack ? noteHz : kC4Hz;
        if (p.oscBLoFreq)
            refHzB *= kLoFreqScale;
        const double freqB = std::clamp(refHzB * std::exp2(semiB / 12.0), 0.01, maxHz);
        const double dtB = freqB / oversampledRate;
        const double pwB = std::clamp(static_cast<double>(p.oscBPW)
                                      + (p.lfoDestPWB ? mod.lfo * kLfoPulseWidth : 0.0), 0.04, 0.96);

        // Pulse DC is removed against the knob + LFO width only, so audio-rate poly-mod PWM still comes through.
        const double pulseDcA = 2.0 * basePWA - 1.0;
        const double pulseDcB = 2.0 * pwB - 1.0;

        // ---- Filter cutoff (everything except audio-rate poly-mod) ----
        const double keyTrackOct = ((currentNote - 60.0) / 12.0) * static_cast<double>(p.filterKeyTrack);
        const double envOct = fEnv * static_cast<double>(p.filterEnvAmt) * kFilterEnvOctaves;
        const double lfoOct = p.lfoDestFilter ? mod.lfo * kLfoFilterOctaves : 0.0;
        const double cutoffTol = 1.0 + (cutoffTolerance - 1.0) * vintage;
        const double baseCutoff = static_cast<double>(p.cutoffHz) * cutoffTol * std::exp2(keyTrackOct + envOct + lfoOct);
        const double resonance = static_cast<double>(p.resonance);

        const double mixA = static_cast<double>(p.mixOscA);
        const double mixB = static_cast<double>(p.mixOscB);
        const double mixN = static_cast<double>(p.mixNoise) * 0.55;

        if (!primed)
        {
            pendSawA = 1.0 - 2.0 * phaseA;
            pendPulseA = (phaseA < basePWA) ? 1.0 : -1.0;
            pendSawB = 1.0 - 2.0 * phaseB;
            pendTriB = triangleFromPhase(phaseB);
            pendPulseB = (phaseB < pwB) ? 1.0 : -1.0;
            primed = true;
        }

        // ---- 2x oversampled oscillators -> mixer -> ladder ----
        for (int os = 0; os < 2; ++os)
        {
            double a = 0.0;

            // ===== Osc B: free-running, also the hard-sync master =====
            const double pB0 = phaseB;
            const double pB1 = pB0 + dtB;
            const bool wrapB = pB1 >= 1.0;
            double aWrapB = 0.0;
            double lSawB = 0.0, rSawB = 0.0, lTriB = 0.0, rTriB = 0.0, lPulB = 0.0, rPulB = 0.0;

            if (wrapB)
            {
                aWrapB = std::clamp((pB1 - 1.0) / dtB, 0.0, 1.0);
                addBlepEvent(+1.0, aWrapB, lSawB, rSawB);  // falling ramp jumps back up
                addBlepEvent(+1.0, aWrapB, lPulB, rPulB);  // pulse goes high
            }
            if (edgeCrossed(pB0, pB1, pB1, dtB, pwB, a))
                addBlepEvent(-1.0, a, lPulB, rPulB);       // pulse falls at the pulse width
            if (edgeCrossed(pB0, pB1, pB1, dtB, 0.25, a))
                addBlampEvent(-8.0 * dtB, a, lTriB, rTriB); // triangle peak
            if (edgeCrossed(pB0, pB1, pB1, dtB, 0.75, a))
                addBlampEvent(+8.0 * dtB, a, lTriB, rTriB); // triangle valley

            phaseB = wrapB ? pB1 - 1.0 : pB1;

            const double eSawB = pendSawB + lSawB;
            const double eTriB = pendTriB + lTriB;
            const double ePulB = pendPulseB + lPulB;
            pendSawB = (1.0 - 2.0 * phaseB) + rSawB;
            pendTriB = triangleFromPhase(phaseB) + rTriB;
            pendPulseB = ((phaseB < pwB) ? 1.0 : -1.0) + rPulB;

            double sigB = 0.0;
            int waveCountB = 0;
            if (p.oscBSaw)   { sigB += eSawB;               ++waveCountB; }
            if (p.oscBTri)   { sigB += eTriB;               ++waveCountB; }
            if (p.oscBPulse) { sigB += ePulB - pulseDcB;    ++waveCountB; }
            if (waveCountB == 2)
                sigB *= kInvSqrt2;
            else if (waveCountB == 3)
                sigB *= kInvSqrt3;

            // Poly-mod source: Osc B as selected; its triangle if no wave is switched on.
            const double modB = polyOscBAmt * (waveCountB > 0 ? sigB : eTriB);

            // ===== Osc A: slave, poly-mod target, hard sync =====
            double freqA = baseFreqA;
            if (p.polyDestFreqA)
                freqA *= std::exp2(polyFilEnv * 2.0 + modB); // 24 st per unit filter env, 12 st per unit Osc B
            freqA = std::clamp(freqA, 1.0, maxHz);
            const double dtA = freqA / oversampledRate;

            const double polyPW = p.polyDestPWA ? (polyFilEnv * 0.42 + modB * 0.35) : 0.0;
            const double pwA = std::clamp(basePWA + polyPW, 0.04, 0.96);

            const double pA0 = phaseA;
            const double pARef = pA0 + dtA; // end phase if nothing resets it
            double lSawA = 0.0, rSawA = 0.0, lPulA = 0.0, rPulA = 0.0;
            double phaseEndA = 0.0;

            if (!(p.oscASync && wrapB))
            {
                if (edgeCrossed(pA0, pARef, pARef, dtA, pwA, a))
                    addBlepEvent(-1.0, a, lPulA, rPulA);
                if (pARef >= 1.0)
                {
                    const double aWrapA = (pARef - 1.0) / dtA;
                    addBlepEvent(+1.0, aWrapA, lSawA, rSawA);
                    addBlepEvent(+1.0, aWrapA, lPulA, rPulA);
                    phaseEndA = pARef - 1.0;
                }
                else
                {
                    phaseEndA = pARef;
                }
            }
            else
            {
                // B wrapped inside this step: A runs freely until that instant, then restarts at phase 0.
                const double tSync = 1.0 - aWrapB;
                const double pBeforeReset = pA0 + tSync * dtA;
                if (edgeCrossed(pA0, pBeforeReset, pARef, dtA, pwA, a))
                    addBlepEvent(-1.0, a, lPulA, rPulA);
                double phaseAtSync = pBeforeReset;
                if (pBeforeReset >= 1.0)
                {
                    const double aWrapA = (pARef - 1.0) / dtA;
                    addBlepEvent(+1.0, aWrapA, lSawA, rSawA);
                    addBlepEvent(+1.0, aWrapA, lPulA, rPulA);
                    phaseAtSync = pBeforeReset - 1.0;
                }

                // Reset to phase 0: the falling ramp jumps up by 2*phase, the pulse jumps up if it was low.
                addBlepEvent(phaseAtSync, aWrapB, lSawA, rSawA);
                if (phaseAtSync >= pwA)
                    addBlepEvent(+1.0, aWrapB, lPulA, rPulA);

                phaseEndA = aWrapB * dtA;
                if (edgeCrossed(0.0, phaseEndA, phaseEndA, dtA, pwA, a))
                    addBlepEvent(-1.0, a, lPulA, rPulA);
            }

            phaseA = phaseEndA;

            const double eSawA = pendSawA + lSawA;
            const double ePulA = pendPulseA + lPulA;
            pendSawA = (1.0 - 2.0 * phaseA) + rSawA;
            pendPulseA = ((phaseA < pwA) ? 1.0 : -1.0) + rPulA;

            double sigA = 0.0;
            int waveCountA = 0;
            if (p.oscASaw)   { sigA += eSawA;               ++waveCountA; }
            if (p.oscAPulse) { sigA += ePulA - pulseDcA;    ++waveCountA; }
            if (waveCountA == 2)
                sigA *= kInvSqrt2;

            // ===== Mixer, noise, 5 Hz AC coupling =====
            const double noise = static_cast<double>(xorshift32(noiseState) >> 8) / 8388607.5 - 1.0;
            const double mixed = (sigA * mixA + sigB * mixB + noise * mixN) * 0.5;
            const double acCoupled = mixed - dcX1 + dcR * dcY1;
            dcX1 = mixed;
            dcY1 = acCoupled;

            // ===== Ladder filter (audio-rate poly-mod on cutoff) =====
            double cutoff = baseCutoff;
            if (p.polyDestFilter)
                cutoff *= std::exp2(polyFilEnv * 4.5 + modB * 2.5);

            decimator.push(filter.processSubSample(acCoupled, cutoff, resonance));
        }

        // ---- VCA, pan, declick ----
        const double filtered = decimator.output();
        const double velGain = (1.0 - static_cast<double>(p.velocitySens)) + static_cast<double>(p.velocitySens) * static_cast<double>(velocity);
        double voiceOut = filtered * aEnv * velGain * mod.gain;

        if (!finiteValue(voiceOut) || std::abs(voiceOut) > 50.0)
        {
            filter.reset();
            decimator.reset();
            dcX1 = 0.0;
            dcY1 = 0.0;
            voiceOut = 0.0;
        }

        if (mod.pan != cachedPan)
        {
            cachedPan = mod.pan;
            const double angle = (std::clamp(mod.pan, -1.0, 1.0) + 1.0) * 0.25 * kPi; // constant-power law
            panL = std::cos(angle);
            panR = std::sin(angle);
        }

        double vL = voiceOut * panL;
        double vR = voiceOut * panR;

        if (declickLeft > 0)
        {
            const double fade = static_cast<double>(declickLeft) / static_cast<double>(declickTotal);
            vL += (declickL - vL) * fade;
            vR += (declickR - vR) * fade;
            --declickLeft;
        }

        lastOutL = vL;
        lastOutR = vR;
        outLeft += vL;
        outRight += vR;
    }

private:
    int voiceIndex = 0;
    double sampleRate = 44100.0;
    double oversampledRate = 88200.0;

    int noteNumber = -1;
    float velocity = 1.0f;
    std::uint64_t ageCounter = 0;
    bool sustainHeld = false;

    // Pitch in MIDI-note units so glide is linear-in-pitch (exponential in Hz).
    double currentNote = 60.0;
    double targetNote = 60.0;
    double cachedNote = -1000.0;
    double cachedNoteHz = kC4Hz;
    double glideCacheSec = -1.0;
    double glideCoeff = 0.0;

    double phaseA = 0.0;
    double phaseB = 0.0;

    // Samples waiting for their look-ahead correction (one sub-sample of latency).
    double pendSawA = 0.0;
    double pendPulseA = 0.0;
    double pendSawB = 0.0;
    double pendTriB = 0.0;
    double pendPulseB = 0.0;
    bool primed = false;

    double dcR = 0.99964;
    double dcX1 = 0.0;
    double dcY1 = 0.0;

    double cachedPan = 2.0;
    double panL = kInvSqrt2;
    double panR = kInvSqrt2;

    double lastOutL = 0.0;
    double lastOutR = 0.0;
    double declickL = 0.0;
    double declickR = 0.0;
    int declickLeft = 0;
    int declickTotal = 64;

    double pitchToleranceSemi = 0.0;
    double cutoffTolerance = 1.0;
    double envTimeScale = 1.0;
    double driftRateHz = 0.07;
    double driftPhaseSlow = 0.0;
    double driftPhaseFast = 0.0;
    std::uint32_t noiseState = 0x13579BDFu;

    AnalogEnvelope filterEnv;
    AnalogEnvelope ampEnv;
    ProphetLadderFilter filter;
    HalfbandDecimator decimator;
};

// -----------------------------------------------------------------------------
//  Five-voice engine: voice allocation, unison, sustain pedal, LFO, controllers.
// -----------------------------------------------------------------------------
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
        controllerCoeff = 1.0 - std::exp(-1.0 / (0.005 * sampleRate));
        lfoSlewCoeff = 1.0 - std::exp(-kTwoPi * 1500.0 / sampleRate);
        for (int i = 0; i < kNumVoices; ++i)
            voices[static_cast<std::size_t>(i)].prepare(i, sampleRate);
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
        lastNote = -1.0;
        lfoPhase = 0.0;
        lfoSlew = 0.0;
        pitchBendSemitones = 0.0;
        bendSmoothed = 0.0;
        modWheel = 0.0;
        wheelSmoothed = 0.0;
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

        const double glideFrom = (finiteValue(p.glideSec) && p.glideSec > 0.001f && lastNote >= 0.0) ? lastNote : -1.0;
        lastNote = static_cast<double>(midiNote);

        if (p.unison)
        {
            // Mono, last-note priority; all five voices stack on the newest note.
            const bool freshStack = (unisonActiveNote < 0);
            pushUnisonNote(midiNote);
            unisonActiveNote = midiNote;
            lastUnisonVel = velocity;
            for (auto& v : voices)
                v.startNote(midiNote, velocity, ++noteAge, freshStack, glideFrom);
            return;
        }

        unisonActiveNote = -1;
        unisonStackCount = 0;

        // 1. Retrigger the voice that already plays this note
        for (auto& v : voices)
        {
            if (v.getNoteNumber() == midiNote && v.isActive())
            {
                v.startNote(midiNote, velocity, ++noteAge, false, -1.0);
                return;
            }
        }

        // 2. First idle voice, starting from the round-robin pointer
        for (int offset = 0; offset < kNumVoices; ++offset)
        {
            const int idx = (nextRoundRobin + offset) % kNumVoices;
            auto& v = voices[static_cast<std::size_t>(idx)];
            if (!v.isActive())
            {
                nextRoundRobin = (idx + 1) % kNumVoices;
                v.startNote(midiNote, velocity, ++noteAge, false, glideFrom);
                return;
            }
        }

        // 3. Steal: oldest releasing voice first, otherwise the oldest voice
        int stealIdx = 0;
        std::uint64_t bestAge = std::numeric_limits<std::uint64_t>::max();
        bool foundReleasing = false;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const auto& v = voices[static_cast<std::size_t>(i)];
            const bool releasing = v.isReleasing();
            const std::uint64_t age = v.getAge();
            if (releasing && (!foundReleasing || age < bestAge))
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
        voices[static_cast<std::size_t>(stealIdx)].startNote(midiNote, velocity, ++noteAge, true, -1.0);
    }

    void handleNoteOff(int midiNote, const SynthParams& p) noexcept
    {
        midiNote = std::clamp(midiNote, 0, 127);

        // Notes that unison mode tracks. Anything else (e.g. started in poly mode before
        // switching Unison on) falls through to the normal voice lookup below.
        if (p.unison && removeUnisonNote(midiNote))
        {
            if (midiNote != unisonActiveNote)
                return;

            if (unisonStackCount > 0)
            {
                // Legato return to the previously held key (the voices glide if Glide is up)
                const int prevNote = unisonStack[static_cast<std::size_t>(unisonStackCount - 1)];
                unisonActiveNote = prevNote;
                lastNote = static_cast<double>(prevNote);
                for (auto& v : voices)
                    v.startNote(prevNote, lastUnisonVel, ++noteAge, false, -1.0);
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
            return;
        }

        if (!p.unison)
        {
            unisonActiveNote = -1;
            unisonStackCount = 0;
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
            if (anySustainHeld && unisonStackCount == 0)
                unisonActiveNote = -1;
        }
    }

    void handlePitchBend(int raw14Bit) noexcept
    {
        raw14Bit = std::clamp(raw14Bit, 0, 16383);
        const double norm = (static_cast<double>(raw14Bit) - 8192.0) / 8192.0;
        pitchBendSemitones = norm * 2.0; // +/- 2 semitones
    }

    void handleModWheel(int value7Bit) noexcept
    {
        value7Bit = std::clamp(value7Bit, 0, 127);
        modWheel = static_cast<double>(value7Bit) / 127.0;
    }

    void processSample(const SynthParams& rawParams, double& outL, double& outR) noexcept
    {
        const SynthParams& p = smoothAndSanitizeParams(rawParams);

        // Controllers are smoothed so 7-bit wheel steps and 14-bit bend steps never zipper.
        bendSmoothed += (pitchBendSemitones - bendSmoothed) * controllerCoeff;
        wheelSmoothed += (modWheel - wheelSmoothed) * controllerCoeff;

        // Shared LFO
        lfoPhase = wrap01(lfoPhase + static_cast<double>(p.lfoFreqHz) / sampleRate);
        double rawLfo = 0.0;
        if (p.lfoWave == 0)
            rawLfo = 2.0 * lfoPhase - 1.0;
        else if (p.lfoWave == 1)
            rawLfo = triangleFromPhase(lfoPhase);
        else
            rawLfo = (lfoPhase < 0.5) ? 1.0 : -1.0;
        lfoSlew += (rawLfo - lfoSlew) * lfoSlewCoeff; // ~1.5 kHz slew: no clicks from saw / square edges

        // Knob and wheel combine as a soft OR; depth then follows an audio taper (amount squared).
        const double knob = static_cast<double>(p.lfoAmount);
        const double amount = 1.0 - (1.0 - knob) * (1.0 - wheelSmoothed);

        VoiceMod mod;
        mod.lfo = lfoSlew * amount * amount;
        mod.bendSemi = bendSmoothed;

        const double spread = static_cast<double>(p.unisonDetune);
        const double panWidth = std::clamp(0.2 + 0.8 * spread, 0.0, 1.0);

        double sumL = 0.0;
        double sumR = 0.0;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const auto vi = static_cast<std::size_t>(i);
            if (p.unison)
            {
                mod.unisonSemi = kUnisonOffsets[vi] * spread * kUnisonSpreadSemis;
                mod.pan = kUnisonPan[vi] * panWidth;
                mod.gain = kUnisonVoiceGain;
            }
            else
            {
                mod.unisonSemi = 0.0;
                mod.pan = 0.0;
                mod.gain = 1.0;
            }
            voices[vi].renderSample(p, mod, sumL, sumR);
        }

        if (!finiteValue(sumL))
            sumL = 0.0;
        if (!finiteValue(sumR))
            sumR = 0.0;

        // No limiter on the bus: only the mandatory +/-2.0 (+6 dBFS) safety clamp.
        const double masterVolume = static_cast<double>(p.masterVolume);
        outL = std::clamp(sumL * masterVolume, -2.0, 2.0);
        outR = std::clamp(sumR * masterVolume, -2.0, 2.0);
        if (!finiteValue(outL))
            outL = 0.0;
        if (!finiteValue(outR))
            outR = 0.0;

        // Decimated oscilloscope ring update (every 4 samples)
        if ((scopeDecim++ & 3u) == 0u)
        {
            const std::uint32_t idx = scopeWriteIndex.load(std::memory_order_relaxed);
            scopeRing[idx % kScopeSize].store(static_cast<float>((outL + outR) * 0.5), std::memory_order_relaxed);
            scopeWriteIndex.store(idx + 1u, std::memory_order_release);
        }
    }

    void publishTelemetry() noexcept
    {
        std::uint32_t mask = 0u;
        for (int i = 0; i < kNumVoices; ++i)
        {
            if (voices[static_cast<std::size_t>(i)].isActive())
                mask |= (1u << static_cast<unsigned>(i));
        }
        voiceMask.store(mask, std::memory_order_relaxed);
    }

    std::uint32_t getVoiceMask() const noexcept
    {
        return voiceMask.load(std::memory_order_relaxed);
    }

    void copyOscilloscope(std::array<float, kScopeSize>& dest) const noexcept
    {
        const std::uint32_t writePos = scopeWriteIndex.load(std::memory_order_acquire);
        for (int i = 0; i < kScopeSize; ++i)
        {
            const std::uint32_t readIdx = (writePos + static_cast<std::uint32_t>(i)) % kScopeSize;
            dest[static_cast<std::size_t>(i)] = scopeRing[readIdx].load(std::memory_order_relaxed);
        }
    }

private:
    static constexpr std::array<double, kNumVoices> kUnisonOffsets { -0.50, -0.22, 0.0, 0.23, 0.51 };
    static constexpr std::array<double, kNumVoices> kUnisonPan { -1.0, -0.5, 0.0, 0.5, 1.0 };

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

    // Continuous audio parameters glide over ~6 ms; switches, steps and envelope
    // times follow immediately (they are copied straight from the target).
    const SynthParams& smoothAndSanitizeParams(const SynthParams& raw) noexcept
    {
        const SynthParams target = sanitizeAll(raw);
        if (!hasSmoothedParams)
        {
            smoothedParams = target;
            hasSmoothedParams = true;
            return smoothedParams;
        }

        const float c = static_cast<float>(smoothCoeff);
        const SynthParams prev = smoothedParams;
        smoothedParams = target;

        auto follow = [c](float previous, float wanted) noexcept { return previous + (wanted - previous) * c; };

        smoothedParams.oscAPW          = follow(prev.oscAPW,          target.oscAPW);
        smoothedParams.oscBFineCents   = follow(prev.oscBFineCents,   target.oscBFineCents);
        smoothedParams.oscBPW          = follow(prev.oscBPW,          target.oscBPW);
        smoothedParams.mixOscA         = follow(prev.mixOscA,         target.mixOscA);
        smoothedParams.mixOscB         = follow(prev.mixOscB,         target.mixOscB);
        smoothedParams.mixNoise        = follow(prev.mixNoise,        target.mixNoise);
        smoothedParams.polyModFilEnv   = follow(prev.polyModFilEnv,   target.polyModFilEnv);
        smoothedParams.polyModOscB     = follow(prev.polyModOscB,     target.polyModOscB);
        smoothedParams.lfoFreqHz       = follow(prev.lfoFreqHz,       target.lfoFreqHz);
        smoothedParams.lfoAmount       = follow(prev.lfoAmount,       target.lfoAmount);
        smoothedParams.cutoffHz        = follow(prev.cutoffHz,        target.cutoffHz);
        smoothedParams.resonance       = follow(prev.resonance,       target.resonance);
        smoothedParams.filterEnvAmt    = follow(prev.filterEnvAmt,    target.filterEnvAmt);
        smoothedParams.filterKeyTrack  = follow(prev.filterKeyTrack,  target.filterKeyTrack);
        smoothedParams.unisonDetune    = follow(prev.unisonDetune,    target.unisonDetune);
        smoothedParams.vintageDrift    = follow(prev.vintageDrift,    target.vintageDrift);
        smoothedParams.masterTuneCents = follow(prev.masterTuneCents, target.masterTuneCents);
        smoothedParams.masterVolume    = follow(prev.masterVolume,    target.masterVolume);

        return smoothedParams;
    }

    void pushUnisonNote(int note) noexcept
    {
        removeUnisonNote(note);
        if (unisonStackCount >= static_cast<int>(unisonStack.size()))
        {
            for (int i = 1; i < static_cast<int>(unisonStack.size()); ++i)
                unisonStack[static_cast<std::size_t>(i - 1)] = unisonStack[static_cast<std::size_t>(i)];
            --unisonStackCount;
        }
        unisonStack[static_cast<std::size_t>(unisonStackCount++)] = note;
    }

    // Returns true if the note was on the stack.
    bool removeUnisonNote(int note) noexcept
    {
        int write = 0;
        for (int i = 0; i < unisonStackCount; ++i)
        {
            if (unisonStack[static_cast<std::size_t>(i)] != note)
                unisonStack[static_cast<std::size_t>(write++)] = unisonStack[static_cast<std::size_t>(i)];
        }
        const bool found = (write != unisonStackCount);
        unisonStackCount = write;
        return found;
    }

    double sampleRate = 44100.0;
    double smoothCoeff = 0.0038;
    double controllerCoeff = 0.0045;
    double lfoSlewCoeff = 0.2;
    bool hasSmoothedParams = false;
    SynthParams smoothedParams {};

    std::array<ProphetVoice, kNumVoices> voices;
    int nextRoundRobin = 0;
    int unisonActiveNote = -1;
    std::array<int, 32> unisonStack {};
    int unisonStackCount = 0;
    float lastUnisonVel = 0.85f;

    std::uint64_t noteAge = 0;
    double lastNote = -1.0; // MIDI note number of the last key played (glide source)

    double lfoPhase = 0.0;
    double lfoSlew = 0.0;
    double pitchBendSemitones = 0.0;
    double bendSmoothed = 0.0;
    double modWheel = 0.0;
    double wheelSmoothed = 0.0;
    bool sustainPedal = false;

    std::uint32_t scopeDecim = 0;
    std::array<std::atomic<float>, kScopeSize> scopeRing;
    std::atomic<std::uint32_t> scopeWriteIndex { 0 };
    std::atomic<std::uint32_t> voiceMask { 0 };
};

} // namespace prophet5
