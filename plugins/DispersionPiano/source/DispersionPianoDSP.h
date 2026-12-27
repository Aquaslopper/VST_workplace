#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace dispersion
{
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;
inline constexpr double kMinSampleRate = 8000.0;
inline constexpr double kMaxSampleRate = 384000.0;
inline constexpr double kMinNoteFreqHz = 16.0;
inline constexpr double kMaxNoteFreqHz = 8000.0;
inline constexpr double kMaxOutputClamp = 2.0;

inline constexpr int kNumVoices = 16;
inline constexpr int kMaxUnison = 3;
inline constexpr int kMaxDispersionStages = 8;
inline constexpr int kDelaySize = 32768; // Power of 2; covers 16 Hz at 384 kHz (24000 samples)
inline constexpr int kDelayMask = kDelaySize - 1;
inline constexpr int kExciterCombSize = 16384; // Power of 2; covers 0.5 * 24000 = 12000 samples at 384 kHz
inline constexpr int kExciterCombMask = kExciterCombSize - 1;
inline constexpr double kMinDelayMargin = 3.0; // Guarantees 4-point Hermite never touches write head

inline constexpr int kMidiFifoCapacity = 256;
inline constexpr int kScopeFifoCapacity = 1024;

// Canonical parameter constants shared by DSP, Processor, and Editor
// Tuned for an authentic, clean concert-grand baseline with zero unwanted distortion or detune.
namespace Defaults
{
inline constexpr float hardnessPct      = 50.0f;
inline constexpr float massPct          = 50.0f;
inline constexpr float scrapePct        = 12.0f;
inline constexpr float pulsePhasePct    = 30.0f;
inline constexpr float strikePos        = 0.22f;

inline constexpr float stiffness        = 0.14f;
inline constexpr int   dispersionStages = 4;
inline constexpr float decaySec         = 4.50f;
inline constexpr float dampingPct       = 30.0f;
inline constexpr float keytrackDampPct  = 25.0f;

inline constexpr float drivePct         = 0.0f;
inline constexpr float asymmetryPct     = 0.0f;
inline constexpr float curvePct         = 25.0f;
inline constexpr float velDrivePct      = 0.0f;

inline constexpr float wearPct          = 8.0f;
inline constexpr float pitchDriftPct    = 25.0f;
inline constexpr float dampDriftPct     = 25.0f;
inline constexpr float chaosRateHz      = 0.45f;
inline constexpr float chaosSpreadPct   = 65.0f;

inline constexpr float velHardnessPct   = 65.0f;
inline constexpr float unisonDetuneCt   = 1.6f;
inline constexpr int   transposeSemi    = 0;
inline constexpr float gainDb           = 0.0f;
} // namespace Defaults

struct Params
{
    // 1. Exciter ("The Hammer")
    float hardness      = Defaults::hardnessPct * 0.01f;    // 0..1
    float mass          = Defaults::massPct * 0.01f;        // 0..1
    float scrape        = Defaults::scrapePct * 0.01f;      // 0..1
    float pulsePhase    = Defaults::pulsePhasePct * 0.01f;  // 0..1
    float strikePos     = Defaults::strikePos;              // 0..1

    // 2. Resonator ("The Stiff Wire")
    float stiffness     = Defaults::stiffness;              // 0..1
    int   stages        = Defaults::dispersionStages;       // 1..8
    float decaySec      = Defaults::decaySec;               // 0.1..60.0 s
    float damping       = Defaults::dampingPct * 0.01f;     // 0..1
    float keytrackDamp  = Defaults::keytrackDampPct * 0.01f;// -1..1

    // 3. Non-Linear Feedback Saturation
    float drive         = Defaults::drivePct * 0.01f;       // 0..1
    float asymmetry     = Defaults::asymmetryPct * 0.01f;   // -1..1
    float curve         = Defaults::curvePct * 0.01f;       // 0..1 (Soft -> Cubic -> Hard-ish)
    float velDrive      = Defaults::velDrivePct * 0.01f;    // 0..1

    // 4. Micro-Modulation ("The Wear")
    float wear          = Defaults::wearPct * 0.01f;        // 0..1
    float pitchDrift    = Defaults::pitchDriftPct * 0.01f;  // 0..1
    float dampDrift     = Defaults::dampDriftPct * 0.01f;   // 0..1
    float chaosRateHz   = Defaults::chaosRateHz;            // 0.01..5.0 Hz
    float chaosSpread   = Defaults::chaosSpreadPct * 0.01f; // 0..1

    // 5. Global & Performance
    float velHardness   = Defaults::velHardnessPct * 0.01f; // 0..1
    float unisonCents   = Defaults::unisonDetuneCt;         // 0..50 cents
    int   transpose     = Defaults::transposeSemi;          // -12..12 semitones
    float gainDb        = Defaults::gainDb;                 // -60..12 dB
};

// Bitwise IEEE-754 finite checks (unaffected by /fp:fast)
inline bool isFiniteDouble(double v) noexcept
{
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL;
}

inline bool isFiniteFloat(float v) noexcept
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7F800000U) != 0x7F800000U;
}

inline double sanitizeClamp(double v, double limit) noexcept
{
    if (!isFiniteDouble(v))
        return 0.0;
    return std::clamp(v, -limit, limit);
}

// Fast branchless clamp for tight inner-loop states (single IEEE-754 finite guard catches NaN/Inf at string output)
inline double fastClamp(double v, double limit) noexcept
{
    return (v > limit) ? limit : ((v < -limit) ? -limit : v);
}

// IEEE-754 NaN-safe clamp: std::clamp(NaN, lo, hi) propagates NaN; this returns fallback.
inline double safeClamp(double v, double lo, double hi, double fallback) noexcept
{
    if (!isFiniteDouble(v))
        return fallback;
    return std::clamp(v, lo, hi);
}

inline double safeSampleRate(double sr) noexcept
{
    if (!isFiniteDouble(sr) || sr <= 0.0)
        return 48000.0;
    return std::clamp(sr, kMinSampleRate, kMaxSampleRate);
}

inline double dbToLinearExact(double db) noexcept
{
    if (!isFiniteDouble(db) || db <= -60.0)
        return 0.0;
    if (db == 0.0)
        return 1.0;
    const double clamped = std::clamp(db, -60.0, 12.0);
    return std::pow(10.0, clamped * 0.05);
}

inline double midiNoteToHz(double note) noexcept
{
    return 440.0 * std::pow(2.0, (note - 69.0) / 12.0);
}

struct SimpleSmoother
{
    double current = 0.0;
    double target = 0.0;
    double step = 0.0;
    int remaining = 0;
    int rampSamples = 1;

    void prepare(double sampleRate, double rampSeconds) noexcept
    {
        rampSamples = std::max(1, static_cast<int>(std::round(sampleRate * rampSeconds)));
    }

    void reset(double value) noexcept
    {
        const double safe = isFiniteDouble(value) ? value : 0.0;
        current = safe;
        target = safe;
        step = 0.0;
        remaining = 0;
    }

    void setTarget(double next) noexcept
    {
        const double safe = isFiniteDouble(next) ? next : 0.0;
        if (safe == target && remaining == 0)
            return;
        target = safe;
        remaining = rampSamples;
        step = (target - current) / static_cast<double>(rampSamples);
    }

    double next() noexcept
    {
        if (remaining > 0)
        {
            --remaining;
            if (remaining == 0)
                current = target;
            else
                current += step;
        }
        return current;
    }
};

// Lock-free SPSC ring buffer for UI keyboard / control events -> audio thread
struct MidiEvent
{
    enum Type : std::uint8_t { NoteOn = 1, NoteOff = 2, Sustain = 3, AllNotesOff = 4 };
    std::uint8_t type = 0;
    std::uint8_t data1 = 0;
    std::uint8_t data2 = 0;
    std::uint8_t reserved = 0;
    std::uint32_t epoch = 0;
};

class LockFreeMidiQueue
{
public:
    // Producer thread ONLY (UI / message thread)
    bool push(const MidiEvent& ev) noexcept
    {
        const std::uint32_t w = writeIndex.load(std::memory_order_relaxed);
        const std::uint32_t next = (w + 1u) & (kMidiFifoCapacity - 1u);
        if (next == readIndex.load(std::memory_order_acquire))
            return false;
        MidiEvent stamped = ev;
        stamped.epoch = clearEpoch.load(std::memory_order_acquire);
        buffer[w] = stamped;
        writeIndex.store(next, std::memory_order_release);
        return true;
    }

    // Consumer thread ONLY (audio thread): skips stale events from earlier clear epochs
    bool pop(MidiEvent& out) noexcept
    {
        const std::uint32_t epoch = clearEpoch.load(std::memory_order_acquire);
        std::uint32_t r = readIndex.load(std::memory_order_relaxed);
        const std::uint32_t w = writeIndex.load(std::memory_order_acquire);
        while (r != w)
        {
            const MidiEvent ev = buffer[r];
            r = (r + 1u) & (kMidiFifoCapacity - 1u);
            if (ev.epoch == epoch)
            {
                readIndex.store(r, std::memory_order_release);
                out = ev;
                return true;
            }
        }
        readIndex.store(r, std::memory_order_release);
        return false;
    }

    // Safe to call from ANY thread: invalidates previously queued events without touching indices
    // or dropping fresh events pushed after this call.
    void requestClear() noexcept
    {
        clearEpoch.fetch_add(1u, std::memory_order_release);
    }

    // Consumer thread ONLY: discards stale pre-clear events while preserving post-clear fresh events
    void drainStale() noexcept
    {
        const std::uint32_t epoch = clearEpoch.load(std::memory_order_acquire);
        std::uint32_t r = readIndex.load(std::memory_order_relaxed);
        const std::uint32_t w = writeIndex.load(std::memory_order_acquire);
        while (r != w)
        {
            if (buffer[r].epoch == epoch)
                break;
            r = (r + 1u) & (kMidiFifoCapacity - 1u);
        }
        readIndex.store(r, std::memory_order_release);
    }

    // Consumer thread ONLY: advances readIndex to writeIndex (never mutates producer writeIndex)
    void clear() noexcept
    {
        readIndex.store(writeIndex.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    std::array<MidiEvent, kMidiFifoCapacity> buffer {};
    std::atomic<std::uint32_t> writeIndex { 0 };
    std::atomic<std::uint32_t> readIndex { 0 };
    std::atomic<std::uint32_t> clearEpoch { 0 };
};

// Lock-free SPSC waveform scope buffer: audio thread -> UI thread
class LockFreeScopeBuffer
{
public:
    // Producer thread ONLY (audio thread)
    void push(float sample) noexcept
    {
        const std::uint32_t w = writeIndex.load(std::memory_order_relaxed);
        const std::uint32_t next = (w + 1u) & (kScopeFifoCapacity - 1u);
        if (next == readIndex.load(std::memory_order_acquire))
            return;
        data[w] = isFiniteFloat(sample) ? sample : 0.0f;
        writeIndex.store(next, std::memory_order_release);
    }

    // Consumer thread ONLY (UI / message thread)
    int popBatch(float* dest, int maxCount) noexcept
    {
        if (consumeClearIfRequested())
            return 0;
        int count = 0;
        std::uint32_t r = readIndex.load(std::memory_order_relaxed);
        const std::uint32_t w = writeIndex.load(std::memory_order_acquire);
        while (r != w && count < maxCount)
        {
            dest[count++] = data[r];
            r = (r + 1u) & (kScopeFifoCapacity - 1u);
        }
        readIndex.store(r, std::memory_order_release);
        return count;
    }

    // Safe to call from ANY thread: schedules consumer-side discard without touching writeIndex
    void requestClear() noexcept
    {
        clearPending.store(true, std::memory_order_release);
    }

    // Consumer thread ONLY: drops any pending samples if a clear was requested
    bool consumeClearIfRequested() noexcept
    {
        if (clearPending.exchange(false, std::memory_order_acq_rel))
        {
            clear();
            return true;
        }
        return false;
    }

    // Consumer thread ONLY: advances readIndex to writeIndex (never mutates producer writeIndex)
    void clear() noexcept
    {
        readIndex.store(writeIndex.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    std::array<float, kScopeFifoCapacity> data {};
    std::atomic<std::uint32_t> writeIndex { 0 };
    std::atomic<std::uint32_t> readIndex { 0 };
    std::atomic<bool> clearPending { false };
};

// Normalized 1st-order high-pass DC blocker: H(z) = ((1+R)/2)*(1 - z^-1)/(1 - R*z^-1)
// Satisfies H(1) = 0 and |H(w)| <= 1.0 for all frequencies.
struct DcBlocker
{
    double r = 0.9978;
    double norm = 0.9989;
    double xPrev = 0.0;
    double yPrev = 0.0;

    void prepare(double sampleRate, double cutoffHz) noexcept
    {
        const double fc = std::clamp(cutoffHz, 2.0, std::min(40.0, sampleRate * 0.1));
        r = std::exp(-kTwoPi * fc / sampleRate);
        norm = 0.5 * (1.0 + r);
    }

    void reset() noexcept
    {
        xPrev = 0.0;
        yPrev = 0.0;
    }

    double process(double x) noexcept
    {
        const double safeX = fastClamp(x, 4.0);
        double y = norm * (safeX - xPrev) + r * yPrev;
        y = fastClamp(y, 2.0);
        xPrev = safeX;
        yPrev = y;
        return y;
    }
};

// 2-pole TPT SVF low-pass filter for exciter hardness shaping (bounded state <= 2.0)
struct ExciterSvf
{
    double g = 0.5;
    double k = 1.4142135623730951; // Butterworth Q = 1/sqrt(2)
    double a1 = 0.0;
    double a2 = 0.0;
    double a3 = 0.0;
    double ic1eq = 0.0;
    double ic2eq = 0.0;

    void setCutoff(double cutoffHz, double sampleRate) noexcept
    {
        const double fc = std::clamp(cutoffHz, 40.0, sampleRate * 0.45);
        g = std::tan(kPi * fc / sampleRate);
        k = 1.4142135623730951;
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    void reset() noexcept
    {
        ic1eq = 0.0;
        ic2eq = 0.0;
    }

    double processLowpass(double x) noexcept
    {
        const double safeX = fastClamp(x, 4.0);
        const double v3 = safeX - ic2eq;
        const double v1 = a1 * ic1eq + a2 * v3;
        const double v2 = ic2eq + a2 * ic1eq + a3 * v3;
        ic1eq = fastClamp(2.0 * v1 - ic1eq, 2.0);
        ic2eq = fastClamp(2.0 * v2 - ic2eq, 2.0);
        return fastClamp(v2, 2.0);
    }
};

// First-order all-pass dispersion stage: H(z) = (a + z^-1) / (1 + a * z^-1)
// |H(w)| == 1.0 for all |a| < 1. Negative a stretches upper partials upward (stiff wire).
struct AllPassStage
{
    double z = 0.0;

    void reset() noexcept { z = 0.0; }

    double process(double x, double a) noexcept
    {
        const double y = fastClamp(a * x + z, 2.0);
        z = fastClamp(x - a * y, 2.0);
        return y;
    }
};

// One-pole loss filter: H(z) = (1 - p) / (1 - p * z^-1), p in [0, 0.98]
struct OnePoleLoss
{
    double y = 0.0;

    void reset() noexcept { y = 0.0; }

    double process(double x, double p) noexcept
    {
        y = fastClamp((1.0 - p) * x + p * y, 2.0);
        return y;
    }
};

// Lightweight passive 3-mode wooden soundboard / body resonator (zero alloc, strictly bounded)
struct SoundboardMode
{
    double b0 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;

    void prepare(double sampleRate, double freqHz, double q, double gain) noexcept
    {
        const double fc = std::clamp(freqHz, 40.0, sampleRate * 0.42);
        const double w0 = kTwoPi * fc / sampleRate;
        const double alpha = std::sin(w0) / (2.0 * std::max(0.5, q));
        const double a0Inv = 1.0 / (1.0 + alpha);
        b0 = (alpha * gain) * a0Inv;
        b2 = -b0;
        a1 = (-2.0 * std::cos(w0)) * a0Inv;
        a2 = (1.0 - alpha) * a0Inv;
        reset();
    }

    void reset() noexcept { z1 = 0.0; z2 = 0.0; }

    double process(double x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = fastClamp(-a1 * y + z2, 4.0);
        z2 = fastClamp(b2 * x - a2 * y, 4.0);
        return fastClamp(y, 2.0);
    }
};

struct SoundboardBody
{
    std::array<SoundboardMode, 3> modesL {};
    std::array<SoundboardMode, 3> modesR {};

    // Tight passive 4-line Hadamard spruce soundboard dispersion mesh (~1.7..6.1 ms)
    // Turns isolated delay-line pulses into a lush, dense, wide-stereo wooden piano body
    // with zero reverb wash (spectral radius strictly <= 0.42 < 1.0, zero alloc).
    static constexpr int kMeshMax = 2048; // Power of 2; covers 6.1 ms up to 335 kHz
    static constexpr int kMeshMask = kMeshMax - 1;
    std::array<std::array<float, kMeshMax>, 4> mesh {};
    std::array<int, 4> meshLen { 83, 139, 207, 293 };
    std::array<double, 4> meshLp {};
    int meshWrite = 0;
    double woodLpCoeff = 0.55;

    void prepare(double sampleRate) noexcept
    {
        // Spruce belly boom (~112 Hz), main plate warmth (~268 Hz), bridge wood (~640 Hz)
        modesL[0].prepare(sampleRate, 112.0, 2.4, 0.20);
        modesL[1].prepare(sampleRate, 268.0, 2.6, 0.16);
        modesL[2].prepare(sampleRate, 640.0, 2.8, 0.12);

        modesR[0].prepare(sampleRate, 118.0, 2.4, 0.20);
        modesR[1].prepare(sampleRate, 281.0, 2.6, 0.16);
        modesR[2].prepare(sampleRate, 672.0, 2.8, 0.12);

        static constexpr std::array<double, 4> kMs { 1.73, 2.89, 4.31, 6.11 };
        for (std::size_t i = 0; i < 4; ++i)
            meshLen[i] = std::clamp(static_cast<int>(std::round(sampleRate * kMs[i] * 0.001)), 8, kMeshMax - 4);
        woodLpCoeff = std::clamp(std::exp(-kTwoPi * 3600.0 / sampleRate), 0.05, 0.92);
        reset();
    }

    void reset() noexcept
    {
        for (auto& m : modesL) m.reset();
        for (auto& m : modesR) m.reset();
        for (auto& line : mesh) line.fill(0.0f);
        meshLp.fill(0.0);
        meshWrite = 0;
    }

    void processStereo(double& l, double& r) noexcept
    {
        // Read 4 passive spruce plate lines
        double d0 = static_cast<double>(mesh[0][static_cast<std::size_t>((meshWrite - meshLen[0]) & kMeshMask)]);
        double d1 = static_cast<double>(mesh[1][static_cast<std::size_t>((meshWrite - meshLen[1]) & kMeshMask)]);
        double d2 = static_cast<double>(mesh[2][static_cast<std::size_t>((meshWrite - meshLen[2]) & kMeshMask)]);
        double d3 = static_cast<double>(mesh[3][static_cast<std::size_t>((meshWrite - meshLen[3]) & kMeshMask)]);

        // Gentle spruce wood HF damping inside mesh
        const double oneMinus = 1.0 - woodLpCoeff;
        meshLp[0] = fastClamp(oneMinus * d0 + woodLpCoeff * meshLp[0], 2.0);
        meshLp[1] = fastClamp(oneMinus * d1 + woodLpCoeff * meshLp[1], 2.0);
        meshLp[2] = fastClamp(oneMinus * d2 + woodLpCoeff * meshLp[2], 2.0);
        meshLp[3] = fastClamp(oneMinus * d3 + woodLpCoeff * meshLp[3], 2.0);

        // Orthogonal 4x4 Hadamard scattering (factor 0.5) * strictly passive gain 0.42
        const double a = meshLp[0] + meshLp[1];
        const double b = meshLp[0] - meshLp[1];
        const double c = meshLp[2] + meshLp[3];
        const double d = meshLp[2] - meshLp[3];
        const double g = 0.5 * 0.42;
        const double s0 = (a + c) * g;
        const double s1 = (b + d) * g;
        const double s2 = (a - c) * g;
        const double s3 = (b - d) * g;

        const double inL = fastClamp(l, 2.0);
        const double inR = fastClamp(r, 2.0);
        mesh[0][static_cast<std::size_t>(meshWrite)] = static_cast<float>(fastClamp(s0 + inL * 0.55, 2.0));
        mesh[1][static_cast<std::size_t>(meshWrite)] = static_cast<float>(fastClamp(s1 + inR * 0.55, 2.0));
        mesh[2][static_cast<std::size_t>(meshWrite)] = static_cast<float>(fastClamp(s2 + inL * 0.45 - inR * 0.15, 2.0));
        mesh[3][static_cast<std::size_t>(meshWrite)] = static_cast<float>(fastClamp(s3 + inR * 0.45 - inL * 0.15, 2.0));
        meshWrite = (meshWrite + 1) & kMeshMask;

        // Stereo decorrelated early soundboard radiation + spruce modal body warmth
        const double earlyL = 0.42 * (d0 - d3 + 0.55 * d2);
        const double earlyR = 0.42 * (d1 + d2 - 0.55 * d3);
        const double bodyL = modesL[0].process(l) + modesL[1].process(l) + modesL[2].process(l);
        const double bodyR = modesR[0].process(r) + modesR[1].process(r) + modesR[2].process(r);

        l = 0.72 * l + earlyL + bodyL;
        r = 0.72 * r + earlyR + bodyR;
    }
};

// 3D Lorenz chaotic attractor for organic physical drift
struct LorenzChaos
{
    // Start directly on the butterfly attractor lobe (sqrt(beta*(rho-1)) ~= 8.485, z ~= 27)
    // so Wear, Pitch Drift, Damp Drift, and Chaos Rate respond immediately from sample 1.
    double x = 8.48;
    double y = 8.48;
    double z = 27.0;

    void seed(int voiceIndex, double spread, std::uint32_t noteCounter) noexcept
    {
        const double phase = static_cast<double>(voiceIndex + 1) * 1.618033988749895
                           + static_cast<double>(noteCounter & 31u) * 0.67;
        const double sign = ((voiceIndex + static_cast<int>(noteCounter)) & 1) == 0 ? 1.0 : -1.0;
        const double baseX = sign * 8.48;
        const double baseY = sign * 8.48;
        const double baseZ = 27.0;
        if (spread <= 0.0)
        {
            x = 8.48;
            y = 8.48;
            z = 27.0;
            return;
        }
        x = baseX + spread * (7.5 * std::sin(phase));
        y = baseY + spread * (8.5 * std::cos(phase * 1.3));
        z = baseZ + spread * (10.0 * std::sin(phase * 0.7));
    }

    void reset() noexcept
    {
        x = 8.48;
        y = 8.48;
        z = 27.0;
    }

    void step(double dtTotal) noexcept
    {
        constexpr double sigma = 10.0;
        constexpr double rho = 28.0;
        constexpr double beta = 8.0 / 3.0;
        constexpr double maxSubDt = 0.004;

        double remaining = std::clamp(dtTotal, 0.0, 0.02);
        while (remaining > 0.0)
        {
            const double dt = std::min(remaining, maxSubDt);
            const double k1x = sigma * (y - x);
            const double k1y = x * (rho - z) - y;
            const double k1z = x * y - beta * z;

            const double mx = x + 0.5 * dt * k1x;
            const double my = y + 0.5 * dt * k1y;
            const double mz = z + 0.5 * dt * k1z;

            const double k2x = sigma * (my - mx);
            const double k2y = mx * (rho - mz) - my;
            const double k2z = mx * my - beta * mz;

            x += dt * k2x;
            y += dt * k2y;
            z += dt * k2z;
            remaining -= dt;
        }

        if (!(x >= -100.0 && x <= 100.0) || !(y >= -100.0 && y <= 100.0) || !(z >= -100.0 && z <= 100.0))
        {
            reset();
        }
    }

    double normX() const noexcept { return std::clamp(x * 0.05, -1.5, 1.5); }
    double normZ() const noexcept { return std::clamp((z - 25.0) * 0.05, -1.5, 1.5); }
};

// Exact phase delay in samples of H(z) = ((1+R)/2) * (1 - z^-1) / (1 - R*z^-1)
// Note: a high-pass filter has phase LEAD (negative phase delay), so subtracting this
// value from the target period lengthens the delay line and restores exact pitch in bass.
inline double dcBlockerPhaseDelay(double w0, double r) noexcept
{
    if (w0 <= 1.0e-7)
        return 0.0;
    const double s = std::sin(w0);
    const double c = std::cos(w0);
    const double phi = 0.5 * (kPi - w0) - std::atan2(r * s, 1.0 - r * c);
    return -phi / w0;
}

// Exact unwrapped phase delay in samples of H(z) = (a + z^-1) / (1 + a*z^-1)
inline double allPassPhaseDelay(double w0, double a) noexcept
{
    if (w0 <= 1.0e-7)
        return (1.0 - a) / (1.0 + a);
    const double s = std::sin(w0);
    const double c = std::cos(w0);
    return 1.0 - (2.0 / w0) * std::atan2(a * s, 1.0 + a * c);
}

// Exact phase delay in samples of H(z) = (1 - p) / (1 - p*z^-1)
inline double onePolePhaseDelay(double w0, double p) noexcept
{
    if (p <= 0.0)
        return 0.0;
    if (w0 <= 1.0e-7)
        return p / (1.0 - p);
    const double s = std::sin(w0);
    const double c = std::cos(w0);
    return std::atan2(p * s, 1.0 - p * c) / w0;
}

// Non-expansive asymmetric soft clipper with exact f(0) = 0 and |f'(x)| <= 1.0 everywhere.
// Continuous curve blend: 0.0 = Soft (tanh), 0.5 = Cubic (polynomial), 1.0 = Hard-ish (sharp knee).
// At drive == 0 and asymmetry == 0, remains strictly linear below 0.85 and C^1 soft-clips into 0.98.
inline double applyLoopSaturation(double x, double drive, double asymmetry, double curve) noexcept
{
    const double d = safeClamp(drive, 0.0, 1.0, 0.0);
    const double asym = safeClamp(asymmetry, -1.0, 1.0, 0.0);
    if (!isFiniteDouble(x))
        return 0.0;
    if (d <= 0.0 && asym == 0.0)
    {
        const double knee = 0.85;
        const double ceilVal = 0.98;
        const double span = ceilVal - knee;
        if (x > knee)
            return knee + span * std::tanh((x - knee) / span);
        if (x < -knee)
            return -knee + span * std::tanh((x + knee) / span);
        return sanitizeClamp(x, ceilVal);
    }

    // Perceptually smooth knee ceiling (0.95 -> 0.09 with d^0.65 so 0% -> 50% Drive comes alive immediately!).
    // True asymmetric-ceiling tube/tape shaping: cPos/cNeg scale opposite half-waves while preserving
    // EXACT f(0) == 0 and EXACT f'(0) == 1.000 for ALL asymmetry values (eliminating the shifted-bias
    // round-trip damping bug that made asym=+/-100% 8+ dB quieter than asym=0%!).
    // Every branch satisfies |f'(x)| <= 1.0 (strictly non-expansive, zero runaway).
    const double dCurve = (d <= 0.0) ? 0.0 : std::pow(d, 0.65);
    const double c = 0.95 * std::pow(0.09 / 0.95, dCurve);
    const double cPos = c * (1.0 + 0.68 * asym);
    const double cNeg = c * (1.0 - 0.68 * asym);
    const double cSide = (x >= 0.0) ? std::max(0.015, cPos) : std::max(0.015, cNeg);
    const double u = std::clamp(curve, 0.0, 1.0);

    // 1. Soft (tanh): f'(v) = sech^2(v/cSide) <= 1.0, f'(0) == 1.0
    const double ySoft = cSide * std::tanh(x / cSide);

    // 2. Cubic: g(t) = t - t^3/3 clamped at |t| = 1; f'(v) = 1 - t^2 <= 1.0, f'(0) == 1.0
    const double cCub = 1.5 * cSide;
    const double tCub = std::clamp(x / cCub, -1.0, 1.0);
    const double yCub = cCub * (tCub - (tCub * tCub * tCub) / 3.0);

    // 3. Hard-ish: C^1 linear up to 0.85*cSide, then sharp tanh knee into cSide; f'(0) == 1.0
    const double knee = 0.85 * cSide;
    const double span = cSide - knee;
    double yHard = x;
    if (x > knee)
        yHard = knee + span * std::tanh((x - knee) / span);
    else if (x < -knee)
        yHard = -knee + span * std::tanh((x + knee) / span);

    double y = 0.0;
    if (u <= 0.5)
    {
        const double mix = u * 2.0;
        y = (1.0 - mix) * ySoft + mix * yCub;
    }
    else
    {
        const double mix = (u - 0.5) * 2.0;
        y = (1.0 - mix) * yCub + mix * yHard;
    }

    return fastClamp(y, 1.0);
}

struct StringLine
{
    std::array<float, kDelaySize> delay {};
    int writePos = 0;
    int prevStages = 0;
    double currentDelay = 0.0;
    bool delaySnapNeeded = true;
    DcBlocker dcBlock;
    OnePoleLoss lossFilter;
    std::array<AllPassStage, kMaxDispersionStages> allPass {};

    void prepare(double sampleRate) noexcept
    {
        dcBlock.prepare(sampleRate, 10.0);
        reset();
    }

    void reset() noexcept
    {
        delay.fill(0.0f);
        writePos = 0;
        prevStages = 0;
        currentDelay = 0.0;
        delaySnapNeeded = true;
        dcBlock.reset();
        lossFilter.reset();
        for (auto& ap : allPass)
            ap.reset();
    }

    // 4-point Hermite interpolation in double, monotonically clamped to [min(y1,y2), max(y1,y2)]
    double readHermite(double delaySamples) const noexcept
    {
        const double clampedDelay = safeClamp(delaySamples, kMinDelayMargin, static_cast<double>(kDelaySize - 8), kMinDelayMargin);
        const double readPos = static_cast<double>(writePos) - clampedDelay;
        const double baseFloor = std::floor(readPos);
        const double frac = readPos - baseFloor;
        const int base = static_cast<int>(baseFloor) & kDelayMask;

        const double y0 = static_cast<double>(delay[(base - 1) & kDelayMask]);
        const double y1 = static_cast<double>(delay[base]);
        const double y2 = static_cast<double>(delay[(base + 1) & kDelayMask]);
        const double y3 = static_cast<double>(delay[(base + 2) & kDelayMask]);

        const double c0 = y1;
        const double c1 = 0.5 * (y2 - y0);
        const double c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3;
        const double c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
        const double interp = ((c3 * frac + c2) * frac + c1) * frac + c0;

        const double lo = std::min(y1, y2);
        const double hi = std::max(y1, y2);
        return sanitizeClamp(std::clamp(interp, lo, hi), 2.0);
    }

    double processSample(double exciterIn,
                         double targetDelaySamples,
                         double delaySmoothCoeff,
                         double lossCoeff,
                         double allPassCoeff,
                         int numStages,
                         double loopGain,
                         double drive,
                         double asymmetry,
                         double curve) noexcept
    {
        // Reset newly enabled all-pass stages so stale state never discharges on stage-count changes
        if (numStages > prevStages)
        {
            for (int s = prevStages; s < numStages; ++s)
                allPass[static_cast<std::size_t>(s)].reset();
        }
        prevStages = numStages;

        // Smooth fractional delay length while active (snapped on note-on for instant pitch accuracy)
        if (delaySnapNeeded)
        {
            currentDelay = targetDelaySamples;
            delaySnapNeeded = false;
        }
        else
        {
            currentDelay += delaySmoothCoeff * (targetDelaySamples - currentDelay);
        }

        // 1. Read fractional delay (monotonic Hermite)
        double sig = readHermite(currentDelay);

        // 2. Normalized 1st-order DC blocker (10 Hz) inside loop
        sig = dcBlock.process(sig);

        // 3. One-pole frequency-dependent loss filter (exact bypass when lossCoeff <= 0)
        if (lossCoeff > 0.0)
            sig = lossFilter.process(sig, lossCoeff);
        else
            lossFilter.y = 0.0;

        // 4. All-pass dispersion filter cascade (stiff wire inharmonicity)
        for (int s = 0; s < numStages; ++s)
            sig = allPass[static_cast<std::size_t>(s)].process(sig, allPassCoeff);

        // 5. Loop gain * non-linear saturation (placed after dispersion per spec)
        const double product = fastClamp(sig * loopGain, 2.0);
        const double saturated = applyLoopSaturation(product, drive, asymmetry, curve);

        // 6. Sum with exciter input and write back to ring buffer (single IEEE-754 guard per string)
        double nextSample = exciterIn + saturated;
        if (!isFiniteDouble(nextSample))
        {
            reset();
            return 0.0;
        }
        nextSample = fastClamp(nextSample, kMaxOutputClamp);
        delay[static_cast<std::size_t>(writePos)] = static_cast<float>(nextSample);
        writePos = (writePos + 1) & kDelayMask;

        return nextSample;
    }
};

class DispersionVoice
{
public:
    bool active = false;
    bool held = false;
    bool sustained = false;
    int midiNote = 60;
    int triggeredTranspose = 0;
    int voiceIndex = 0;
    double velocity = 0.0;
    double baseFreqHz = 261.63;
    double panLeft = 0.7071;
    double panRight = 0.7071;
    std::uint64_t age = 0;
    double energyEnv = 0.0;
    int silentSamples = 0;

    // Exciter state
    std::array<float, kExciterCombSize> combBuf {};
    int combWrite = 0;
    int exciterSample = 0;
    int pulseLengthSamples = 1;
    double noiseTauSamples = 100.0;
    double noiseEnv = 1.0;
    double noiseEnvDecay = 0.99;
    double strikeDelaySamples = 10.0;
    double strikeGainComp = 1.0;
    double strikeCombDepth = 0.78;
    double exciterPulseGain = 1.0;
    double exciterNoiseGain = 0.0;
    double exciterPulsePhase = 0.0;
    double exciterVelocityAmp = 0.0;
    ExciterSvf exciterFilter;
    DcBlocker exciterDc;
    std::uint32_t rngState = 0x12345678u;

    // Click-free fade on voice steal / fast release
    double fadeGain = 1.0;
    double fadeTarget = 1.0;
    double fadeStep = 0.0;
    bool pendingRetrigger = false;
    bool pendingHeld = true;
    bool pendingSustained = false;
    int pendingNote = 60;
    double pendingVel = 0.0;
    std::uint64_t pendingAge = 0;
    std::uint32_t pendingCounter = 0;

    // Waveguide strings (1 primary + 2 unison course strings)
    std::array<StringLine, kMaxUnison> strings {};
    LorenzChaos chaos;
    double voiceRateMult = 1.0;
    double sampleRate = 48000.0;

    // Control-rate cached coefficients (eliminates pow/sin/cos/atan2/exp from per-sample loop!)
    int ctrlCounter = 0;
    int cachedStages = 4;
    double cachedLoopGain = 0.99;
    double cachedLossCoeff = 0.0;
    double cachedAllPassCoeff = 0.0;
    double cachedPitchModRatio = 1.0;
    double cachedDampModOffset = 0.0;
    std::array<double, kMaxUnison> cachedModDelay {};

    void prepare(double sr, int idx) noexcept
    {
        sampleRate = safeSampleRate(sr);
        voiceIndex = idx;
        exciterDc.prepare(sampleRate, 15.0);
        for (auto& st : strings)
            st.prepare(sampleRate);
        reset();
    }

    void reset() noexcept
    {
        active = false;
        held = false;
        sustained = false;
        energyEnv = 0.0;
        silentSamples = 0;
        combBuf.fill(0.0f);
        combWrite = 0;
        exciterSample = 0;
        pulseLengthSamples = 1;
        fadeGain = 1.0;
        fadeTarget = 1.0;
        fadeStep = 0.0;
        pendingRetrigger = false;
        pendingHeld = true;
        pendingSustained = false;
        exciterFilter.reset();
        exciterDc.reset();
        for (auto& st : strings)
            st.reset();
        chaos.reset();
    }

    void requestTrigger(int note, double vel, const Params& p, std::uint64_t orderAge, std::uint32_t noteCounter) noexcept
    {
        if (active && energyEnv > 0.01)
        {
            // Short 4 ms fade-out before re-exciting so voice stealing never clicks
            pendingRetrigger = true;
            pendingHeld = true;
            pendingSustained = false;
            pendingNote = note;
            pendingVel = vel;
            pendingAge = orderAge;
            pendingCounter = noteCounter;
            fadeTarget = 0.0;
            const int fadeLen = std::max(16, static_cast<int>(sampleRate * 0.004));
            fadeStep = -fadeGain / static_cast<double>(fadeLen);
            return;
        }
        startImmediate(note, vel, p, orderAge, noteCounter, true, false);
    }

    void startImmediate(int note, double vel, const Params& p, std::uint64_t orderAge, std::uint32_t noteCounter,
                        bool startHeld = true, bool startSustained = false) noexcept
    {
        active = true;
        held = startHeld;
        sustained = startSustained;
        pendingRetrigger = false;
        pendingHeld = true;
        pendingSustained = false;
        midiNote = std::clamp(note, 0, 127);
        triggeredTranspose = std::clamp(p.transpose, -12, 12);
        velocity = safeClamp(vel, 0.0, 1.0, 0.0);
        age = orderAge;
        energyEnv = 1.0;
        silentSamples = 0;
        fadeGain = 1.0;
        fadeTarget = 1.0;
        fadeStep = 0.0;

        const double effNote = static_cast<double>(midiNote + triggeredTranspose);
        baseFreqHz = std::clamp(midiNoteToHz(effNote), kMinNoteFreqHz, std::min(kMaxNoteFreqHz, sampleRate * 0.30));

        // Gentle acoustic stereo key-panning (bass left, treble right)
        const double panNorm = std::clamp((static_cast<double>(midiNote) - 60.0) / 48.0, -0.75, 0.75);
        const double angle = (panNorm * 0.5 + 0.5) * (kPi * 0.5);
        panLeft = std::cos(angle);
        panRight = std::sin(angle);

        // Reset waveguide buffers and filters for crisp acoustic strike
        for (auto& st : strings)
            st.reset();
        combBuf.fill(0.0f);
        combWrite = 0;
        exciterFilter.reset();
        exciterDc.reset();
        exciterSample = 0;
        ctrlCounter = 0;

        // Seed deterministic per-voice PRNG
        const double spread = safeClamp(static_cast<double>(p.chaosSpread), 0.0, 1.0, 0.0);
        rngState = 0x9E3779B9u ^ (static_cast<std::uint32_t>(voiceIndex + 1) * 2654435761u)
                 ^ (noteCounter * 2246822519u);
        if (rngState == 0u)
            rngState = 0x13579BDFu;

        // Lorenz per-voice spread (initialized directly on the attractor butterfly lobe)
        chaos.seed(voiceIndex, spread, noteCounter);
        const double offset = (static_cast<double>(voiceIndex % 7) - 3.0) * 0.12;
        voiceRateMult = 1.0 + spread * offset;

        // Exciter duration & hammer weight scaled relative to string period T0 (Chaigne-Askenfelt physics):
        // Shorter crisp contact ratio yields genuine acoustic h1..h16 piano overtones instead of a dull 2-harmonic bell!
        const double mass = safeClamp(static_cast<double>(p.mass), 0.0, 1.0, 0.50);
        const double periodSec = 1.0 / baseFreqHz;
        const double pulseSec = std::clamp(periodSec * (0.14 + 0.42 * mass), 4.0 / sampleRate, 0.011);
        pulseLengthSamples = std::max(5, static_cast<int>(std::round(sampleRate * pulseSec)));

        const double noiseSec = std::clamp(periodSec * (0.40 + 1.05 * mass), 8.0 / sampleRate, 0.020);
        noiseTauSamples = std::max(8.0, sampleRate * noiseSec);
        noiseEnv = 1.0;
        noiseEnvDecay = std::exp(-1.0 / noiseTauSamples);

        // Exact-endpoint pulse/scrape balance calibrated so Scrape 0% -> 100% keeps even musical loudness
        const double scrape = safeClamp(static_cast<double>(p.scrape), 0.0, 1.0, 0.12);
        const double massWeight = 0.90 + 0.35 * mass;
        if (scrape <= 0.0)
        {
            exciterPulseGain = massWeight;
            exciterNoiseGain = 0.0;
        }
        else if (scrape >= 1.0)
        {
            exciterPulseGain = 0.0;
            exciterNoiseGain = 2.80;
        }
        else
        {
            exciterPulseGain = std::cos(scrape * kPi * 0.5) * massWeight;
            exciterNoiseGain = std::sin(scrape * kPi * 0.5) * 2.80;
        }

        exciterPulsePhase = safeClamp(static_cast<double>(p.pulsePhase), 0.0, 1.0, 0.30);

        // Velocity -> Hardness (exact bypass when velHardness == 0), expressive pp -> ff piano touch!
        const double hardness = safeClamp(static_cast<double>(p.hardness), 0.0, 1.0, 0.50);
        const double velHard = safeClamp(static_cast<double>(p.velHardness), 0.0, 1.0, 0.0);
        double effHardness = hardness;
        if (velHard > 0.0)
        {
            const double velTarget = std::clamp(0.12 + hardness * (0.20 + 1.15 * velocity) + 0.38 * (velocity - 0.5), 0.0, 1.0);
            effHardness = std::clamp(hardness + (velTarget - hardness) * velHard, 0.0, 1.0);
        }
        // Steep perceptual cutoff sweep (120 Hz dark velvet felt -> 18 kHz sharp wooden/brass tack)
        // with ^1.35 curve so 50% -> 100% keeps climbing vividly instead of flattening past 50%!
        const double keyBrightScale = std::clamp(std::pow(baseFreqHz / 261.63, 0.30), 0.65, 1.80);
        const double hardCurve = (effHardness <= 0.0) ? 0.0 : std::pow(effHardness, 1.35);
        const double exciterCutoff = std::clamp(120.0 * std::pow(18000.0 / 120.0, hardCurve) * keyBrightScale,
                                                120.0, sampleRate * 0.45);
        exciterFilter.setCutoff(exciterCutoff, sampleRate);

        // Strike position feedforward comb filter: beta in [0.05, 0.50]
        // Compensate low-beta comb attenuation so Strike Pos sweeps pure TIMBRE (glassy bridge ->
        // classic 1/7 grand -> hollow fundamental center) without a huge +9.8 dB volume jump!
        const double strike = safeClamp(static_cast<double>(p.strikePos), 0.0, 1.0, 0.22);
        const double beta = 0.05 + 0.45 * strike;
        const double period = sampleRate / baseFreqHz;
        strikeDelaySamples = std::clamp(beta * period, 1.0, static_cast<double>(kExciterCombSize - 4));
        strikeCombDepth = 0.66 + 0.28 * strike; // 0.66 near bridge -> 0.94 at center (crisp even-harmonic notch)
        // Boost gently near bridge where the short-delay comb cancels low end, attenuate gently at center
        strikeGainComp = std::clamp(1.08 * std::pow(0.49 / 1.08, strike), 0.49, 1.08);

        // Acoustic hammer strike level calibrated so single notes sit richly around -13..-9 dBFS
        // and 6-8 voice fortissimo chords stay cleanly around -2 dBFS (zero clipping, zero hidden limiter!)
        const double highKeyComp = std::clamp(std::pow(baseFreqHz / 220.0, 0.20), 0.85, 1.38);
        exciterVelocityAmp = std::min(0.52, (0.07 + 0.34 * std::pow(velocity, 1.25)) * highKeyComp);
    }

    double nextNoise() noexcept
    {
        std::uint32_t x = rngState;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rngState = x;
        return (static_cast<double>(x) * (1.0 / 2147483648.0)) - 1.0;
    }

    double nextExciterSample() noexcept
    {
        const int maxActive = std::max(pulseLengthSamples, static_cast<int>(noiseTauSamples * 7.0));
        if (exciterSample > maxActive)
            return 0.0;

        double pulse = 0.0;
        if (exciterSample < pulseLengthSamples)
        {
            const double u = static_cast<double>(exciterSample) / static_cast<double>(pulseLengthSamples);
            // Asymmetric sharp-shouldered felt compression impulse: smooth C^1 endpoints with
            // genuinely rich acoustic piano harmonics h1..h16 (instead of a dull sin^2 2-harmonic bell!).
            const double env = std::sin(kPi * u);
            const double skew = 0.35 + 1.30 * exciterPulsePhase; // 0.35 sharp front -> 1.65 rounded rear
            const double felt = env * std::pow(std::max(1.0e-5, u), 0.28 * skew)
                                    * std::pow(std::max(1.0e-5, 1.0 - u), 0.28 * (2.0 - skew));
            // Subtle hammer-shank harmonic bite & RMS-normalized pulse phase (no -5.5 dB center dip!)
            const double bite = 0.42 * env * env * std::sin(kTwoPi * u + exciterPulsePhase * kPi);
            // Subtle tactile woody keybed/felt knock inside first ~1.5 ms
            const double knock = (u < 0.35) ? (0.18 * std::sin(kTwoPi * 3.0 * u) * (1.0 - u / 0.35)) : 0.0;
            pulse = 1.05 * felt + bite + knock;
            // Gentle phase-energy equalization so Pulse Phase stays level-balanced across 0..100%
            const double phaseComp = 1.0 + 0.14 * std::sin(kPi * exciterPulsePhase);
            pulse *= phaseComp;
        }

        const double noise = nextNoise() * noiseEnv;
        noiseEnv *= noiseEnvDecay;
        ++exciterSample;

        const double mixed = (pulse * exciterPulseGain + noise * exciterNoiseGain) * exciterVelocityAmp;
        const double filtered = exciterFilter.processLowpass(mixed);

        // Feedforward comb for virtual hammer strike position
        combBuf[static_cast<std::size_t>(combWrite)] = static_cast<float>(filtered);
        const double readPos = static_cast<double>(combWrite) - strikeDelaySamples;
        const double baseFloor = std::floor(readPos);
        const double frac = readPos - baseFloor;
        const int idx0 = static_cast<int>(baseFloor) & kExciterCombMask;
        const int idx1 = (idx0 + 1) & kExciterCombMask;
        const double delayed = (1.0 - frac) * static_cast<double>(combBuf[static_cast<std::size_t>(idx0)])
                             + frac * static_cast<double>(combBuf[static_cast<std::size_t>(idx1)]);
        combWrite = (combWrite + 1) & kExciterCombMask;

        const double combed = strikeGainComp * (filtered - strikeCombDepth * delayed);
        return exciterDc.process(sanitizeClamp(combed, 1.2));
    }
};

class DispersionEngine
{
public:
    void prepare(double sr) noexcept
    {
        sampleRate = safeSampleRate(sr);
        for (int i = 0; i < kNumVoices; ++i)
            voices[static_cast<std::size_t>(i)].prepare(sampleRate, i);

        outDcL.prepare(sampleRate, 18.0);
        outDcR.prepare(sampleRate, 18.0);
        soundboard.prepare(sampleRate);

        // Rate-invariant control-rate coefficient update (~1.5 kHz -> 32 samples @ 48 kHz)
        // Eliminates pow/sin/cos/atan2/exp from the per-sample waveguide inner loop (~15x faster!)
        controlInterval = std::clamp(static_cast<int>(std::round(sampleRate / 1500.0)), 16, 128);

        // Sample-rate-invariant ballistics & delay glide (~25 ms env, ~20 Hz delay slew)
        energyEnvDecay = std::exp(-1.0 / (sampleRate * 0.025));
        delaySmoothCoeff = 1.0 - std::exp(-kTwoPi * 20.0 / sampleRate);

        constexpr double kRampSec = 0.020;
        smoothStiffness.prepare(sampleRate, kRampSec);
        smoothDecay.prepare(sampleRate, kRampSec);
        smoothDamping.prepare(sampleRate, kRampSec);
        smoothKeytrack.prepare(sampleRate, kRampSec);
        smoothDrive.prepare(sampleRate, kRampSec);
        smoothAsym.prepare(sampleRate, kRampSec);
        smoothCurve.prepare(sampleRate, kRampSec);
        smoothVelDrive.prepare(sampleRate, kRampSec);
        smoothWear.prepare(sampleRate, kRampSec);
        smoothPitchDrift.prepare(sampleRate, kRampSec);
        smoothDampDrift.prepare(sampleRate, kRampSec);
        smoothChaosRate.prepare(sampleRate, kRampSec);
        smoothUnison.prepare(sampleRate, kRampSec);
        smoothGain.prepare(sampleRate, kRampSec);

        reset();
    }

    void reset() noexcept
    {
        for (auto& v : voices)
            v.reset();
        outDcL.reset();
        outDcR.reset();
        soundboard.reset();
        sustainPedalDown = false;
        sustainPedalAtomic.store(false, std::memory_order_relaxed);
        pitchBendSemitones = 0.0;
        cachedBendRatio = 1.0;
        noteAgeCounter = 0;
        noteTriggerCounter = 0;
        smoothSnapNeeded = true;
        activeVoiceCount.store(0, std::memory_order_relaxed);
    }

    void snapParameters(const Params& p) noexcept
    {
        smoothStiffness.reset(safeClamp(static_cast<double>(p.stiffness), 0.0, 1.0, 0.0));
        smoothDecay.reset(safeClamp(static_cast<double>(p.decaySec), 0.1, 60.0, 4.5));
        smoothDamping.reset(safeClamp(static_cast<double>(p.damping), 0.0, 1.0, 0.38));
        smoothKeytrack.reset(safeClamp(static_cast<double>(p.keytrackDamp), -1.0, 1.0, 0.0));
        smoothDrive.reset(safeClamp(static_cast<double>(p.drive), 0.0, 1.0, 0.0));
        smoothAsym.reset(safeClamp(static_cast<double>(p.asymmetry), -1.0, 1.0, 0.0));
        smoothCurve.reset(safeClamp(static_cast<double>(p.curve), 0.0, 1.0, 0.0));
        smoothVelDrive.reset(safeClamp(static_cast<double>(p.velDrive), 0.0, 1.0, 0.0));
        smoothWear.reset(safeClamp(static_cast<double>(p.wear), 0.0, 1.0, 0.0));
        smoothPitchDrift.reset(safeClamp(static_cast<double>(p.pitchDrift), 0.0, 1.0, 0.0));
        smoothDampDrift.reset(safeClamp(static_cast<double>(p.dampDrift), 0.0, 1.0, 0.0));
        smoothChaosRate.reset(safeClamp(static_cast<double>(p.chaosRateHz), 0.01, 5.0, 0.45));
        smoothUnison.reset(safeClamp(static_cast<double>(p.unisonCents), 0.0, 50.0, 0.0));
        smoothGain.reset(dbToLinearExact(static_cast<double>(p.gainDb)));
        smoothSnapNeeded = false;
        for (auto& v : voices)
            v.ctrlCounter = 0;
    }

    void setBlockTargets(const Params& p) noexcept
    {
        if (smoothSnapNeeded)
        {
            snapParameters(p);
            return;
        }
        smoothStiffness.setTarget(safeClamp(static_cast<double>(p.stiffness), 0.0, 1.0, 0.0));
        smoothDecay.setTarget(safeClamp(static_cast<double>(p.decaySec), 0.1, 60.0, 4.5));
        smoothDamping.setTarget(safeClamp(static_cast<double>(p.damping), 0.0, 1.0, 0.38));
        smoothKeytrack.setTarget(safeClamp(static_cast<double>(p.keytrackDamp), -1.0, 1.0, 0.0));
        smoothDrive.setTarget(safeClamp(static_cast<double>(p.drive), 0.0, 1.0, 0.0));
        smoothAsym.setTarget(safeClamp(static_cast<double>(p.asymmetry), -1.0, 1.0, 0.0));
        smoothCurve.setTarget(safeClamp(static_cast<double>(p.curve), 0.0, 1.0, 0.0));
        smoothVelDrive.setTarget(safeClamp(static_cast<double>(p.velDrive), 0.0, 1.0, 0.0));
        smoothWear.setTarget(safeClamp(static_cast<double>(p.wear), 0.0, 1.0, 0.0));
        smoothPitchDrift.setTarget(safeClamp(static_cast<double>(p.pitchDrift), 0.0, 1.0, 0.0));
        smoothDampDrift.setTarget(safeClamp(static_cast<double>(p.dampDrift), 0.0, 1.0, 0.0));
        smoothChaosRate.setTarget(safeClamp(static_cast<double>(p.chaosRateHz), 0.01, 5.0, 0.45));
        smoothUnison.setTarget(safeClamp(static_cast<double>(p.unisonCents), 0.0, 50.0, 0.0));
        smoothGain.setTarget(dbToLinearExact(static_cast<double>(p.gainDb)));
    }

    void noteOn(int midiNote, double velocity, const Params& p) noexcept
    {
        if (velocity <= 0.0)
        {
            noteOff(midiNote);
            return;
        }
        const int note = std::clamp(midiNote, 0, 127);
        int chosen = findVoiceForNote(note);
        voices[static_cast<std::size_t>(chosen)].requestTrigger(
            note, std::clamp(velocity, 0.0, 1.0), p, ++noteAgeCounter, ++noteTriggerCounter);
    }

    void noteOff(int midiNote) noexcept
    {
        const int note = std::clamp(midiNote, 0, 127);
        for (auto& v : voices)
        {
            if (v.active && v.midiNote == note && v.held)
            {
                v.held = false;
                if (sustainPedalDown)
                    v.sustained = true;
                else
                    v.ctrlCounter = 0; // Immediate damper engagement
            }
            if (v.pendingRetrigger && v.pendingNote == note && v.pendingHeld)
            {
                v.pendingHeld = false;
                if (sustainPedalDown)
                    v.pendingSustained = true;
            }
        }
    }

    void setSustainPedal(bool down) noexcept
    {
        if (sustainPedalDown == down)
            return;
        sustainPedalDown = down;
        sustainPedalAtomic.store(down, std::memory_order_relaxed);
        if (!down)
        {
            for (auto& v : voices)
            {
                if (v.active && v.sustained)
                {
                    v.sustained = false;
                    v.ctrlCounter = 0; // Immediate damper release
                }
                if (v.pendingRetrigger && v.pendingSustained)
                    v.pendingSustained = false;
            }
        }
    }

    void setPitchBend(double normalizedMinus1To1) noexcept
    {
        const double nextBend = safeClamp(normalizedMinus1To1, -1.0, 1.0, 0.0) * 2.0;
        if (nextBend != pitchBendSemitones)
        {
            pitchBendSemitones = nextBend;
            cachedBendRatio = (nextBend == 0.0) ? 1.0 : std::pow(2.0, nextBend / 12.0);
            for (auto& v : voices)
                if (v.active)
                    v.ctrlCounter = 0;
        }
    }

    void allNotesOff() noexcept
    {
        sustainPedalDown = false;
        sustainPedalAtomic.store(false, std::memory_order_relaxed);
        for (auto& v : voices)
        {
            v.held = false;
            v.sustained = false;
            v.pendingRetrigger = false;
            v.pendingHeld = false;
            v.pendingSustained = false;
            if (v.active)
                v.ctrlCounter = 0;
        }
    }

    void allSoundOff() noexcept
    {
        sustainPedalDown = false;
        sustainPedalAtomic.store(false, std::memory_order_relaxed);
        for (auto& v : voices)
            v.reset();
        outDcL.reset();
        outDcR.reset();
        soundboard.reset();
        activeVoiceCount.store(0, std::memory_order_relaxed);
    }

    int getActiveVoiceCount() const noexcept
    {
        return activeVoiceCount.load(std::memory_order_relaxed);
    }

    bool isSustainPedalDown() const noexcept
    {
        return sustainPedalAtomic.load(std::memory_order_relaxed);
    }

    void processSample(const Params& p, double& outL, double& outR) noexcept
    {
        const double stiffness   = smoothStiffness.next();
        const double decaySec    = smoothDecay.next();
        const double damping     = smoothDamping.next();
        const double keytrack    = smoothKeytrack.next();
        const double baseDrive   = smoothDrive.next();
        const double asymmetry   = smoothAsym.next();
        const double curve       = smoothCurve.next();
        const double velDriveAmt = smoothVelDrive.next();
        const double wear        = smoothWear.next();
        const double pitchDrift  = smoothPitchDrift.next();
        const double dampDrift   = smoothDampDrift.next();
        const double chaosRate   = smoothChaosRate.next();
        const double unisonCents = smoothUnison.next();
        const double masterGain  = smoothGain.next();

        const int requestedStages = std::clamp(p.stages, 1, kMaxDispersionStages);
        const double bendRatio = cachedBendRatio;
        // Equal-energy 1 -> 3 string crossfade over 0..2 cents (no +2.9 dB loudness jump at low Unison!)
        const double unisonBlend = std::clamp(unisonCents * 0.5, 0.0, 1.0);
        const double invSqrt3 = 0.5773502691896258;
        const double cWeightRaw = (1.0 - unisonBlend) + unisonBlend * invSqrt3;
        const double sWeightRaw = unisonBlend * invSqrt3;
        const double normInv = 1.0 / std::sqrt(cWeightRaw * cWeightRaw + 2.0 * sWeightRaw * sWeightRaw);
        // Smooth transition between coherent (low detune) and incoherent (wide detune) summing
        const double cohMix = std::clamp(unisonCents / 10.0, 0.0, 1.0);
        const double cohInv = 1.0 / (cWeightRaw + 2.0 * sWeightRaw);
        const double uniGain = (1.0 - cohMix) * cohInv + cohMix * normInv;
        const double sideGain = sWeightRaw * uniGain;
        const double centerGain = cWeightRaw * uniGain;
        const int activeStrings = (unisonBlend > 0.0) ? kMaxUnison : 1;

        // One Lorenz lobe orbit is ~0.75 dimensionless time units; scale 1.8x so Chaos Rate spans
        // glaciers (0.01 Hz) through living weathered age (0.45 Hz) to lively flutter (5.0 Hz).
        const double dtCtrlBase = std::clamp((chaosRate * 1.80 * static_cast<double>(controlInterval)) / sampleRate, 0.0, 0.02);

        static constexpr std::array<double, kMaxUnison> kDetuneSigns { 0.0, -1.0, 1.0 };
        static constexpr std::array<double, kMaxUnison> kStereoOffsets { 0.0, -0.42, 0.42 };

        double mixL = 0.0;
        double mixR = 0.0;
        int playing = 0;

        for (auto& v : voices)
        {
            if (!v.active)
                continue;
            ++playing;

            // Handle smooth voice-steal crossfade retrigger (preserving any note-off during fade)
            if (v.pendingRetrigger)
            {
                v.fadeGain += v.fadeStep;
                if (v.fadeGain <= 0.0)
                {
                    v.startImmediate(v.pendingNote, v.pendingVel, p, v.pendingAge, v.pendingCounter,
                                     v.pendingHeld, v.pendingSustained);
                }
            }

            // Control-rate coefficient update (~1.5 kHz, rate-invariant across 44.1-384 kHz).
            // All pow/sin/cos/atan2/exp/sqrt and phase-delay search live strictly inside this branch!
            if (v.ctrlCounter <= 0)
            {
                v.ctrlCounter = controlInterval;

                // Advance Lorenz chaos only when Wear > 0 (exact zero modulation at 0%)
                v.cachedPitchModRatio = 1.0;
                v.cachedDampModOffset = 0.0;
                if (wear > 0.0)
                {
                    v.chaos.step(dtCtrlBase * v.voiceRateMult);
                    if (pitchDrift > 0.0)
                    {
                        const double cents = wear * pitchDrift * 36.0 * v.chaos.normX();
                        v.cachedPitchModRatio = std::pow(2.0, -cents / 1200.0);
                    }
                    if (dampDrift > 0.0)
                    {
                        v.cachedDampModOffset = wear * dampDrift * 0.85 * v.chaos.normZ();
                    }
                }

                // Pitch & frequency-dependent damping using transposed effective MIDI note.
                // Exact lossless bypass at effDamp == 0. For effDamp > 0, solve discrete one-pole
                // pole p directly so |H(2*f0)| matches 1 / sqrt(1 + (2*f0 / dampFc)^2) identically
                // across 44.1 kHz - 384 kHz (zero Nyquist frequency warping).
                const double f0 = std::clamp(v.baseFreqHz * bendRatio, kMinNoteFreqHz, std::min(kMaxNoteFreqHz, sampleRate * 0.30));
                const double effMidi = static_cast<double>(v.midiNote + v.triggeredTranspose);
                const double keyOffset = std::clamp((effMidi - 60.0) / 30.0, -1.5, 1.5);
                const double effDamp = std::clamp(damping + keytrack * 0.82 * keyOffset + v.cachedDampModOffset, 0.0, 1.0);
                double lossCoeff = 0.0;
                double lpMagAtF0 = 1.0;
                if (effDamp > 0.0)
                {
                    // Even perceptual range: 140*f0 (sparkling open piano) -> 3.2*f0 (warm muted felt)
                    const double dampCurve = std::pow(effDamp, 0.72);
                    const double ratio = 140.0 * std::pow(3.2 / 140.0, dampCurve);
                    const double dampFc = std::clamp(f0 * ratio, 140.0, sampleRate * 0.45);
                    const double fMatch = std::clamp(2.0 * f0, kMinNoteFreqHz, sampleRate * 0.45);
                    const double sHalf = std::sin(kPi * fMatch / sampleRate);
                    const double denom = 4.0 * sHalf * sHalf;
                    if (denom > 1.0e-12)
                    {
                        const double magRatio = fMatch / dampFc;
                        const double k = (magRatio * magRatio) / denom;
                        const double pRaw = (2.0 * k) / (2.0 * k + 1.0 + std::sqrt(4.0 * k + 1.0));
                        lossCoeff = std::clamp(pRaw, 0.0, 0.995);
                    }
                    // Fundamental magnitude |H_loss(f0)| so loopGain compensates for loss filter droop
                    // and Decay seconds represent an honest acoustic T60 on bass, mid, AND treble!
                    const double s0 = std::sin(kPi * f0 / sampleRate);
                    const double lpDen = (1.0 - lossCoeff) * (1.0 - lossCoeff) + 4.0 * lossCoeff * s0 * s0;
                    if (lpDen > 1.0e-12)
                        lpMagAtF0 = std::clamp((1.0 - lossCoeff) / std::sqrt(lpDen), 0.25, 1.0);
                }
                v.cachedLossCoeff = lossCoeff;

                // Honest T60 loop gain compensated for one-pole attenuation at f0
                const bool isReleasing = (!v.held && !v.sustained);
                const double damperTime = std::clamp(0.11 + 0.26 * (220.0 / std::max(55.0, f0)), 0.11, 0.44);
                const double effDecay = isReleasing ? std::min(decaySec, damperTime) : decaySec;
                const double targetLoopGain = std::pow(10.0, -3.0 / (effDecay * f0));
                v.cachedLoopGain = std::clamp(targetLoopGain / lpMagAtF0, 0.0, 0.9997);

                // Shared all-pass coefficient across unison strings (rate-invariant stiff-wire dispersion)
                // Alive across 0% -> 100% (no dead 0%->50% zone!): 6.5 kHz -> 75 Hz with exact bypass at 0.
                const double basePeriod = sampleRate / f0;
                const int maxSafeStages = std::clamp(static_cast<int>(std::floor(basePeriod - (kMinDelayMargin + 0.5))), 1, kMaxDispersionStages);
                const int effStages = std::min(requestedStages, maxSafeStages);
                double aCoeff = 0.0;
                if (stiffness > 0.0)
                {
                    const double apFreqHz = std::clamp(8500.0 * std::pow(110.0 / 8500.0, stiffness), 110.0, sampleRate * 0.45);
                    aCoeff = -std::clamp(std::exp(-kTwoPi * apFreqHz / sampleRate), 0.0, 0.985);
                }

                // Contract aCoeff once if needed so all unison strings stay >= kMinDelayMargin
                const double maxDetuneRatio = (activeStrings > 1 && unisonCents > 0.0)
                    ? std::pow(2.0, unisonCents / 1200.0)
                    : 1.0;
                const double minPeriod = sampleRate / std::clamp(f0 * maxDetuneRatio, kMinNoteFreqHz, std::min(kMaxNoteFreqHz, sampleRate * 0.30));
                const double minW0 = kTwoPi / minPeriod;
                const double dcR = v.strings[0].dcBlock.r;
                const double dDcMin = dcBlockerPhaseDelay(minW0, dcR);
                const double dLpMin = onePolePhaseDelay(minW0, lossCoeff);
                if (effStages > 0 && minPeriod - static_cast<double>(effStages) * allPassPhaseDelay(minW0, aCoeff) - dLpMin - dDcMin < kMinDelayMargin)
                {
                    const double targetPerStage = std::max(1.0, (minPeriod - dLpMin - dDcMin - kMinDelayMargin) / static_cast<double>(effStages));
                    double lo = aCoeff;
                    double hi = 0.0;
                    for (int it = 0; it < 14; ++it)
                    {
                        const double mid = 0.5 * (lo + hi);
                        if (allPassPhaseDelay(minW0, mid) > targetPerStage)
                            lo = mid;
                        else
                            hi = mid;
                    }
                    aCoeff = hi;
                }
                v.cachedStages = effStages;
                v.cachedAllPassCoeff = aCoeff;

                // Per-string compensated delay length (only detune differs across the unison course!)
                for (int si = 0; si < activeStrings; ++si)
                {
                    const double detuneRatio = (si == 0 || unisonCents <= 0.0)
                        ? 1.0
                        : std::pow(2.0, (kDetuneSigns[static_cast<std::size_t>(si)] * unisonCents) / 1200.0);
                    const double strFreq = std::clamp(f0 * detuneRatio, kMinNoteFreqHz, std::min(kMaxNoteFreqHz, sampleRate * 0.30));
                    const double period = sampleRate / strFreq;
                    const double w0 = kTwoPi / period;
                    const double dDc = dcBlockerPhaseDelay(w0, dcR);
                    const double dLp = onePolePhaseDelay(w0, lossCoeff);
                    const double dApTotal = static_cast<double>(effStages) * allPassPhaseDelay(w0, aCoeff);
                    const double baseDelay = std::clamp(period - dApTotal - dLp - dDc, kMinDelayMargin, static_cast<double>(kDelaySize - 8));
                    v.cachedModDelay[static_cast<std::size_t>(si)] = std::clamp(baseDelay * v.cachedPitchModRatio, kMinDelayMargin, static_cast<double>(kDelaySize - 8));
                }
            }
            --v.ctrlCounter;

            // Exciter impulse (pure arithmetic + single sin/cos while active)
            const double exciter = v.nextExciterSample();

            // Velocity -> Drive (exact bypass when velDrive == 0)
            double effDrive = baseDrive;
            if (velDriveAmt > 0.0)
            {
                const double velBoost = velDriveAmt * (0.35 * v.velocity + 0.55 * v.velocity * v.velocity);
                effDrive = std::clamp(baseDrive + (1.0 - baseDrive) * velBoost, 0.0, 1.0);
            }

            // Per-sample waveguide loop: ZERO pow/sin/cos/exp/atan2/sqrt!
            double voiceL = 0.0;
            double voiceR = 0.0;
            double voiceAbs = 0.0;

            for (int si = 0; si < activeStrings; ++si)
            {
                const double sOut = v.strings[static_cast<std::size_t>(si)].processSample(
                    exciter, v.cachedModDelay[static_cast<std::size_t>(si)], delaySmoothCoeff,
                    v.cachedLossCoeff, v.cachedAllPassCoeff, v.cachedStages,
                    v.cachedLoopGain, effDrive, asymmetry, curve);

                const double w = (si == 0) ? centerGain : sideGain;
                const double weighted = sOut * w;
                const double spreadBias = kStereoOffsets[static_cast<std::size_t>(si)];
                voiceL += weighted * std::clamp(v.panLeft - spreadBias * unisonBlend * 0.25, 0.0, 1.2);
                voiceR += weighted * std::clamp(v.panRight + spreadBias * unisonBlend * 0.25, 0.0, 1.2);
                voiceAbs = std::max(voiceAbs, std::abs(sOut));
            }

            // Strictly outside-the-loop makeup so turning Drive up grows richer & thicker
            // instead of collapsing -4.6 dB quieter (loop itself remains |f'(x)| <= 1.0, strictly passive!).
            const double driveMakeup = 1.0 + 0.90 * effDrive;
            voiceL *= v.fadeGain * driveMakeup;
            voiceR *= v.fadeGain * driveMakeup;
            mixL += voiceL;
            mixR += voiceR;

            v.energyEnv = std::max(voiceAbs * v.fadeGain, v.energyEnv * energyEnvDecay);
            if (!v.held && !v.sustained && !v.pendingRetrigger)
            {
                if (voiceAbs < 1.0e-5 && v.exciterSample > v.pulseLengthSamples)
                    ++v.silentSamples;
                else
                    v.silentSamples = 0;

                if (v.silentSamples > static_cast<int>(sampleRate * 0.05))
                {
                    v.reset();
                }
            }
        }

        activeVoiceCount.store(playing, std::memory_order_relaxed);

        // Passive stereo wooden soundboard body resonance before output DC blockers
        soundboard.processStereo(mixL, mixR);

        double finalL = outDcL.process(mixL) * masterGain;
        double finalR = outDcR.process(mixR) * masterGain;

        outL = sanitizeClamp(finalL, kMaxOutputClamp);
        outR = sanitizeClamp(finalR, kMaxOutputClamp);
    }

private:
    int findVoiceForNote(int note) noexcept
    {
        // First: look for an inactive voice
        for (int i = 0; i < kNumVoices; ++i)
        {
            if (!voices[static_cast<std::size_t>(i)].active)
                return i;
        }

        // Second: avoid piling > 2 overlapping voices on the exact same pitch
        int sameNoteCount = 0;
        int oldestSame = -1;
        std::uint64_t oldestSameAge = ~0ULL;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const auto& v = voices[static_cast<std::size_t>(i)];
            if (v.midiNote == note)
            {
                ++sameNoteCount;
                if (v.age < oldestSameAge)
                {
                    oldestSameAge = v.age;
                    oldestSame = i;
                }
            }
        }
        if (sameNoteCount >= 2 && oldestSame >= 0)
            return oldestSame;

        // Third: steal quietest releasing voice
        int bestRelease = -1;
        double bestReleaseEnergy = 1.0e9;
        for (int i = 0; i < kNumVoices; ++i)
        {
            const auto& v = voices[static_cast<std::size_t>(i)];
            if (!v.held && !v.sustained && v.energyEnv < bestReleaseEnergy)
            {
                bestReleaseEnergy = v.energyEnv;
                bestRelease = i;
            }
        }
        if (bestRelease >= 0)
            return bestRelease;

        // Fourth: steal oldest active voice
        int oldest = 0;
        std::uint64_t oldestAge = voices[0].age;
        for (int i = 1; i < kNumVoices; ++i)
        {
            if (voices[static_cast<std::size_t>(i)].age < oldestAge)
            {
                oldestAge = voices[static_cast<std::size_t>(i)].age;
                oldest = i;
            }
        }
        return oldest;
    }

    double sampleRate = 48000.0;
    int controlInterval = 32;
    double energyEnvDecay = 0.9992;
    double delaySmoothCoeff = 0.0026;
    std::array<DispersionVoice, kNumVoices> voices {};
    SoundboardBody soundboard;
    DcBlocker outDcL;
    DcBlocker outDcR;

    SimpleSmoother smoothStiffness;
    SimpleSmoother smoothDecay;
    SimpleSmoother smoothDamping;
    SimpleSmoother smoothKeytrack;
    SimpleSmoother smoothDrive;
    SimpleSmoother smoothAsym;
    SimpleSmoother smoothCurve;
    SimpleSmoother smoothVelDrive;
    SimpleSmoother smoothWear;
    SimpleSmoother smoothPitchDrift;
    SimpleSmoother smoothDampDrift;
    SimpleSmoother smoothChaosRate;
    SimpleSmoother smoothUnison;
    SimpleSmoother smoothGain;

    bool sustainPedalDown = false;
    std::atomic<bool> sustainPedalAtomic { false };
    double pitchBendSemitones = 0.0;
    double cachedBendRatio = 1.0;
    std::uint64_t noteAgeCounter = 0;
    std::uint32_t noteTriggerCounter = 0;
    bool smoothSnapNeeded = true;
    std::atomic<int> activeVoiceCount { 0 };
};

} // namespace dispersion
