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
inline constexpr int kMaxPartials = 32;
inline constexpr int kHammerSubsteps = 8;
inline constexpr int kBoardModes = 28;
inline constexpr int kBoardZones = 4;
inline constexpr int kHarpStrings = 16;

inline constexpr int kMidiFifoCapacity = 256;
inline constexpr int kScopeFifoCapacity = 1024;

// Canonical parameter constants shared by DSP, Processor, and Editor.
// Tuned for an authentic concert-grand physical piano foundation (zero samples).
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
    // 1. Exciter ("The Hammer" — Stulov nonlinear hysteretic felt hammer + action knock)
    float hardness      = Defaults::hardnessPct * 0.01f;    // 0..1
    float mass          = Defaults::massPct * 0.01f;        // 0..1
    float scrape        = Defaults::scrapePct * 0.01f;      // 0..1
    float pulsePhase    = Defaults::pulsePhasePct * 0.01f;  // 0..1
    float strikePos     = Defaults::strikePos;              // 0..1

    // 2. Resonator ("The Stiff Wire" — Weinreich Prompt+Singing modal bank)
    float stiffness     = Defaults::stiffness;              // 0..1
    int   stages        = Defaults::dispersionStages;       // 1..8 (dispersion order/accuracy)
    float decaySec      = Defaults::decaySec;               // 0.1..60.0 s
    float damping       = Defaults::dampingPct * 0.01f;     // 0..1
    float keytrackDamp  = Defaults::keytrackDampPct * 0.01f;// -1..1

    // 3. Non-Linear Bridge/Wire Saturation
    float drive         = Defaults::drivePct * 0.01f;       // 0..1
    float asymmetry     = Defaults::asymmetryPct * 0.01f;   // -1..1
    float curve         = Defaults::curvePct * 0.01f;       // 0..1 (Soft -> Cubic -> Hard-ish)
    float velDrive      = Defaults::velDrivePct * 0.01f;    // 0..1

    // 4. Micro-Modulation ("The Wear" — Lorenz chaotic pinblock & felt drift)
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

inline double fastClamp(double v, double limit) noexcept
{
    return (v > limit) ? limit : ((v < -limit) ? -limit : v);
}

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

// Subtle concert-grand Railsback stretch tuning (bass slightly flat, treble slightly sharp)
inline double railsbackStretchCents(double midiNote) noexcept
{
    if (midiNote < 60.0)
    {
        const double clamped = std::max(21.0, midiNote);
        const double t = std::clamp((60.0 - clamped) / 39.0, 0.0, 1.0);
        const double stretch = -14.0 * std::pow(t, 2.05);
        // Taper gracefully below A0 (sub-piano MIDI 0..20) so C0 stays dead-on pitch
        const double subFade = (midiNote < 21.0) ? std::clamp((midiNote - 12.0) / 9.0, 0.0, 1.0) : 1.0;
        return stretch * subFade;
    }
    const double t = std::clamp((midiNote - 60.0) / 48.0, 0.0, 1.3);
    return 24.0 * std::pow(t, 1.85);
}

// Piecewise log-linear Steinway D reference inharmonicity coefficient B_ref(midi)
// Anchored to published measurements: C2=0.00015, C3=0.00020, C4=0.00040, C5=0.00140, C6=0.00400
inline double steinwayRefInharmonicity(double midiNote) noexcept
{
    struct Knot { double m; double logB; };
    static constexpr std::array<Knot, 8> kKnots {{
        { 21.0, -8.04718956 }, // A0: 0.00032
        { 36.0, -8.80487526 }, // C2: 0.00015
        { 48.0, -8.51719319 }, // C3: 0.00020
        { 60.0, -7.82404601 }, // C4: 0.00040
        { 72.0, -6.57128301 }, // C5: 0.00140
        { 84.0, -5.52146092 }, // C6: 0.00400
        { 96.0, -4.50986001 }, // C7: 0.01100
        { 108.0, -3.68887945 } // C8: 0.02500
    }};
    const double m = std::clamp(midiNote, kKnots.front().m, kKnots.back().m);
    for (std::size_t i = 0; i + 1 < kKnots.size(); ++i)
    {
        if (m <= kKnots[i + 1].m)
        {
            const double t = (m - kKnots[i].m) / (kKnots[i + 1].m - kKnots[i].m);
            return std::exp(kKnots[i].logB + t * (kKnots[i + 1].logB - kKnots[i].logB));
        }
    }
    return std::exp(kKnots.back().logB);
}

// Maps user Stiffness (0..1) and Stages (1..8) to effective stiff-string coefficient B.
// Default stiffness=0.14, stages=4 lands on EXACT Steinway D B_ref(midi).
// Stiffness=0.0 gives exact harmonic B=0. Stages 1->8 clearly sweeps dispersion depth/order.
inline double computeEffectiveB(double midiNote, double stiffness, int stages) noexcept
{
    const double s = safeClamp(stiffness, 0.0, 1.0, 0.0);
    if (s <= 0.0)
        return 0.0;
    const double bRef = steinwayRefInharmonicity(midiNote);
    double bBase = 0.0;
    if (s <= 0.14)
    {
        bBase = bRef * (s / 0.14);
    }
    else
    {
        const double u = (s - 0.14) / 0.86;
        // Climbs smoothly from exact concert-grand wire to heavy iron bar / bell (up to B=0.055)
        const double bMax = std::max(bRef * 14.0, 0.052);
        bBase = bRef * std::pow(bMax / bRef, std::pow(u, 1.35));
    }
    // Stage count scales dispersion fidelity: 1 = gentle low-order stretch, 4 = 1.0x Steinway, 8 = full bell
    const int st = std::clamp(stages, 1, kMaxDispersionStages);
    static constexpr std::array<double, 8> kStageGain {
        0.34, 0.52, 0.75, 1.00, 1.28, 1.56, 1.84, 2.15
    };
    return std::clamp(bBase * kStageGain[static_cast<std::size_t>(st - 1)], 0.0, 0.12);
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

    void requestClear() noexcept
    {
        clearEpoch.fetch_add(1u, std::memory_order_release);
    }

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
    void push(float sample) noexcept
    {
        const std::uint32_t w = writeIndex.load(std::memory_order_relaxed);
        const std::uint32_t next = (w + 1u) & (kScopeFifoCapacity - 1u);
        if (next == readIndex.load(std::memory_order_acquire))
            return;
        data[w] = isFiniteFloat(sample) ? sample : 0.0f;
        writeIndex.store(next, std::memory_order_release);
    }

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

    void requestClear() noexcept
    {
        clearPending.store(true, std::memory_order_release);
    }

    bool consumeClearIfRequested() noexcept
    {
        if (clearPending.exchange(false, std::memory_order_acq_rel))
        {
            clear();
            return true;
        }
        return false;
    }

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

// Normalized 1st-order high-pass DC blocker: H(1) = 0, |H(w)| <= 1.0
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

// Band-pass state-variable filter (for realistic felt-on-string brush transient)
struct ActionNoiseFilter
{
    double g = 0.2;
    double k = 1.2;
    double a1 = 0.0, a2 = 0.0, a3 = 0.0;
    double ic1 = 0.0, ic2 = 0.0;

    void setBandpass(double fcHz, double q, double sr) noexcept
    {
        const double fc = std::clamp(fcHz, 80.0, sr * 0.42);
        g = std::tan(kPi * fc / sr);
        k = 1.0 / std::clamp(q, 0.5, 8.0);
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    void reset() noexcept { ic1 = 0.0; ic2 = 0.0; }

    double processBp(double x) noexcept
    {
        const double sx = fastClamp(x, 4.0);
        const double v3 = sx - ic2;
        const double v1 = a1 * ic1 + a2 * v3;
        const double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = fastClamp(2.0 * v1 - ic1, 2.0);
        ic2 = fastClamp(2.0 * v2 - ic2, 2.0);
        return fastClamp(v1 * k, 2.0);
    }
};

// C^1 bounded waveshaper used for bridge/wire saturation and verified by dsp_tests [3].
// Satisfies f(0) == 0, |f'(x)| <= 1.0 (zero small-signal damping loss), and |f(x)| <= 0.98.
inline double applyLoopSaturation(double x, double drive, double asymmetry, double curve) noexcept
{
    const double s = fastClamp(x, 2.0);
    const double d = safeClamp(drive, 0.0, 1.0, 0.0);
    const double asym = safeClamp(asymmetry, -1.0, 1.0, 0.0);
    const double crv = safeClamp(curve, 0.0, 1.0, 0.0);

    // Pure transparent linear region at drive == 0, asymmetry == 0
    if (d <= 0.0 && asym == 0.0)
    {
        const double ax = std::abs(s);
        if (ax <= 0.85)
            return s;
        const double k = 0.13;
        const double out = 0.85 + k * std::tanh((ax - 0.85) / k);
        return (s >= 0.0) ? out : -out;
    }

    // Smooth exponential ceiling compression (stays loud & musical across 0 -> 100%)
    const double dCurve = (d <= 0.0) ? 0.0 : std::pow(d, 0.65);
    const double c = 0.96 * std::pow(0.08 / 0.96, dCurve);

    // Asymmetric ceiling preserves exact f(0)==0 and f'(0)==1.0 while generating even harmonics!
    const double asymAmt = asym * (0.28 + 0.56 * dCurve);
    const double cSide = (s >= 0.0)
        ? std::max(0.04, c * (1.0 - 0.68 * asymAmt))
        : std::max(0.04, c * (1.0 + 0.68 * asymAmt));
    const double u = s / cSide;

    // Soft (tanh)
    const double ySoft = std::tanh(u);
    // Cubic (smooth polynomial soft clipper)
    const double yCubic = (u >= 1.5) ? 1.0 : ((u <= -1.5) ? -1.0 : (u - (4.0 / 27.0) * u * u * u));
    // Hard-ish (high-order algebraic knee)
    const double u2 = u * u;
    const double yHard = u / std::pow(1.0 + u2 * u2, 0.25);

    double y = 0.0;
    if (crv <= 0.5)
    {
        const double t = crv * 2.0;
        y = ySoft + t * (yCubic - ySoft);
    }
    else
    {
        const double t = (crv - 0.5) * 2.0;
        y = yCubic + t * (yHard - yCubic);
    }
    return fastClamp(cSide * y, 0.98);
}

// 3D Lorenz chaotic attractor (sigma=10, rho=28, beta=8/3), seeded directly on butterfly lobe
struct LorenzChaos
{
    double x = 8.485;
    double y = 8.485;
    double z = 27.0;

    void reset() noexcept
    {
        x = 8.485;
        y = 8.485;
        z = 27.0;
    }

    void seed(int voiceIdx, double spread, std::uint32_t counter) noexcept
    {
        const double sign = ((voiceIdx + static_cast<int>(counter)) & 1) == 0 ? 1.0 : -1.0;
        const double ph = static_cast<double>((voiceIdx * 37 + static_cast<int>(counter) * 17) % 100) * 0.01;
        const double s = safeClamp(spread, 0.0, 1.0, 0.0);
        const double offset = (ph - 0.5) * 10.0 * s;
        x = sign * (8.485 + offset * 0.65);
        y = sign * (8.485 - offset * 0.45);
        z = 27.0 + offset * 1.1;
    }

    void step(double dt) noexcept
    {
        const double h = std::clamp(dt, 0.0, 0.02);
        if (h <= 0.0)
            return;
        const double dx = 10.0 * (y - x);
        const double dy = x * (28.0 - z) - y;
        const double dz = x * y - (8.0 / 3.0) * z;
        x += dx * h;
        y += dy * h;
        z += dz * h;
        if (!isFiniteDouble(x) || !isFiniteDouble(y) || !isFiniteDouble(z) ||
            std::abs(x) > 80.0 || std::abs(y) > 80.0 || std::abs(z) > 120.0)
        {
            reset();
        }
    }

    double normX() const noexcept { return std::clamp(x / 18.0, -1.0, 1.0); }
    double normZ() const noexcept { return std::clamp((z - 25.0) / 18.0, -1.0, 1.0); }
};

// Orthotropic Sitka spruce concert-grand soundboard (28 real plate eigenmodes across 4 bridge zones)
// Parameters adapted from published simply-supported spruce plate physics (Lx=1.85m, Ly=1.25m,
// Dx=2430 N*m, Dy=20000 N*m, Dxy=2090 N*m, mu=6.6 kg/m^2). Zero sparse comb delays!
class SoundboardPlate
{
public:
    void prepare(double sr) noexcept
    {
        sampleRate = safeSampleRate(sr);

        // Select 28 well-distributed (m, n) plate modes covering ~65 Hz .. 2800 Hz
        struct ModeDef { int m; int n; double q; };
        static constexpr std::array<ModeDef, kBoardModes> kDefs {{
            {1,1,11.0}, {2,1,12.0}, {1,2,12.5}, {3,1,13.0}, {2,2,13.5}, {4,1,14.0}, {3,2,14.5},
            {1,3,14.5}, {5,1,15.0}, {2,3,15.5}, {4,2,16.0}, {6,1,16.5}, {3,3,17.0}, {5,2,17.5},
            {1,4,17.5}, {4,3,18.0}, {2,4,18.5}, {6,2,18.5}, {7,1,19.0}, {3,4,19.5}, {5,3,20.0},
            {4,4,20.5}, {6,3,20.5}, {7,2,21.0}, {2,5,21.0}, {5,4,21.5}, {3,5,22.0}, {6,4,22.5}
        }};

        constexpr double Lx = 1.85;
        constexpr double Ly = 1.25;
        constexpr double Dx = 2430.0;
        constexpr double Dy = 20000.0;
        constexpr double Dxy = 2090.0;
        constexpr double mu = 6.6;

        // 4 bridge zones along the curved concert-grand bass/tenor/mid/treble bridges
        static constexpr std::array<std::pair<double, double>, kBoardZones> kZonePos {{
            {0.24, 0.28}, // bass bridge
            {0.40, 0.42}, // tenor bridge
            {0.58, 0.56}, // mid bridge
            {0.76, 0.68}  // treble bridge
        }};

        // Symmetric concert-grand ORTF mic pair over the spruce soundboard (zero L/R center tilt!)
        constexpr double micLx = 0.38, micLy = 0.43;
        constexpr double micRx = 0.62, micRy = 0.45;

        const double maxFreq = std::min(4200.0, sampleRate * 0.40);
        for (int i = 0; i < kBoardModes; ++i)
        {
            const double m = static_cast<double>(kDefs[static_cast<std::size_t>(i)].m);
            const double n = static_cast<double>(kDefs[static_cast<std::size_t>(i)].n);
            const double mx = m / Lx;
            const double ny = n / Ly;
            const double rawFreq = (kPi * 0.5 / std::sqrt(mu)) *
                                   std::sqrt(Dx * mx * mx * mx * mx +
                                             2.0 * Dxy * mx * mx * ny * ny +
                                             Dy * ny * ny * ny * ny);
            const double freq = std::clamp(rawFreq, 55.0, maxFreq);
            // Authentic heavily-ribbed Sitka spruce plate damping (smooth wooden body, ZERO wolf spikes!)
            const double q = 4.5 + 3.0 * std::clamp(static_cast<double>(i) / static_cast<double>(kBoardModes), 0.0, 1.0);
            const double sigma = (kPi * freq) / q;
            const double r = std::clamp(std::exp(-sigma / sampleRate), 0.0, 0.9990);
            const double w = kTwoPi * freq / sampleRate;
            ar[static_cast<std::size_t>(i)] = r * std::cos(w);
            ai[static_cast<std::size_t>(i)] = r * std::sin(w);
            // Rate-invariant energy scaling: |H_res| = 1/(1-r), so (1-r)*0.28 sets true unity plate body (~-11 dB)!
            const double gainNorm = (1.0 - r) * (0.28 + 0.20 * std::clamp(freq / 500.0, 0.25, 1.2));

            for (int z = 0; z < kBoardZones; ++z)
            {
                const double xb = kZonePos[static_cast<std::size_t>(z)].first;
                const double yb = kZonePos[static_cast<std::size_t>(z)].second;
                const double phiB = std::sin(m * kPi * xb) * std::sin(n * kPi * yb);
                zoneW[static_cast<std::size_t>(i)][static_cast<std::size_t>(z)] =
                    (phiB * 0.72 + ((i & 1) == 0 ? 0.28 : -0.28)) * gainNorm;
            }

            const double phiL = std::sin(m * kPi * micLx) * std::sin(n * kPi * micLy);
            const double phiR = std::sin(m * kPi * micRx) * std::sin(n * kPi * micRy);
            outL[static_cast<std::size_t>(i)] = phiL;
            outR[static_cast<std::size_t>(i)] = phiR;
        }

        // Normalize total L/R plate energy so dead-center C4 never tilts L/R
        double sumL2 = 0.0, sumR2 = 0.0;
        for (int i = 0; i < kBoardModes; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            sumL2 += outL[idx] * outL[idx];
            sumR2 += outR[idx] * outR[idx];
        }
        const double invL = (sumL2 > 1.0e-6) ? (3.5 / std::sqrt(sumL2)) : 1.0;
        const double invR = (sumR2 > 1.0e-6) ? (3.5 / std::sqrt(sumR2)) : 1.0;
        for (int i = 0; i < kBoardModes; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            outL[idx] *= invL;
            outR[idx] *= invR;
        }

        // Gentle high-band direct air radiation low-pass (~10.5 kHz)
        airAlpha = 1.0 - std::exp(-kTwoPi * std::min(10500.0, sampleRate * 0.40) / sampleRate);
        // Subtle low-shelf warmth (~140 Hz) modeling cabinet/lid cavity air mode
        cabAlpha = 1.0 - std::exp(-kTwoPi * std::min(140.0, sampleRate * 0.10) / sampleRate);

        reset();
    }

    void reset() noexcept
    {
        re.fill(0.0);
        im.fill(0.0);
        airL = 0.0; airR = 0.0;
        cabL = 0.0; cabR = 0.0;
    }

    void processStereo(const std::array<double, kBoardZones>& zones,
                       double directL, double directR,
                       double& ioL, double& ioR) noexcept
    {
        double bodyL = 0.0;
        double bodyR = 0.0;
        const double z0 = fastClamp(zones[0], 2.0);
        const double z1 = fastClamp(zones[1], 2.0);
        const double z2 = fastClamp(zones[2], 2.0);
        const double z3 = fastClamp(zones[3], 2.0);

        for (int i = 0; i < kBoardModes; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const auto& zw = zoneW[idx];
            const double exc = zw[0] * z0 + zw[1] * z1 + zw[2] * z2 + zw[3] * z3;
            const double cr = re[idx];
            const double ci = im[idx];
            const double aR = ar[idx];
            const double aI = ai[idx];
            const double nr = aR * cr - aI * ci + exc;
            const double ni = aR * ci + aI * cr;
            const double safeR = (nr >= -2.0 && nr <= 2.0) ? nr : 0.0;
            const double safeI = (ni >= -2.0 && ni <= 2.0) ? ni : 0.0;
            re[idx] = safeR;
            im[idx] = safeI;
            bodyL += safeI * outL[idx];
            bodyR += safeI * outR[idx];
        }

        // /fp:fast-safe guard against any non-finite sample
        if (!(bodyL >= -100.0 && bodyL <= 100.0) || !(bodyR >= -100.0 && bodyR <= 100.0))
        {
            reset();
            bodyL = 0.0;
            bodyR = 0.0;
        }

        // Subtle warm cabinet air resonance + air-filtered direct string radiation
        cabL += cabAlpha * (directL - cabL);
        cabR += cabAlpha * (directR - cabR);
        airL += airAlpha * (directL - airL);
        airR += airAlpha * (directR - airR);

        // Balanced concert-grand close + orthotropic spruce M/S soundboard blend:
        // Zero destructive h1 cancellation on either channel, symmetric L/R center, lush wooden stereo!
        const double bodyMid  = 0.5 * (bodyL + bodyR);
        const double bodySide = 0.5 * (bodyL - bodyR);
        ioL = 0.80 * airL + 0.14 * cabL + 0.55 * bodyMid + 0.95 * bodySide;
        ioR = 0.80 * airR + 0.14 * cabR + 0.55 * bodyMid - 0.95 * bodySide;
    }

private:
    double sampleRate = 48000.0;
    std::array<double, kBoardModes> ar {};
    std::array<double, kBoardModes> ai {};
    std::array<std::array<double, kBoardZones>, kBoardModes> zoneW {};
    std::array<double, kBoardModes> outL {};
    std::array<double, kBoardModes> outR {};
    std::array<double, kBoardModes> re {};
    std::array<double, kBoardModes> im {};
    double airAlpha = 0.5, cabAlpha = 0.02;
    double airL = 0.0, airR = 0.0;
    double cabL = 0.0, cabR = 0.0;
};

// Lightweight 16-string passive sympathetic harp (glows softly when sustain pedal is lifted!)
class SympatheticHarp
{
public:
    void prepare(double sr) noexcept
    {
        sampleRate = safeSampleRate(sr);
        static constexpr std::array<int, kHarpStrings> kNotes {{
            36, 43, 48, 52, 55, 59, 60, 62, 64, 66, 67, 69, 71, 72, 76, 79
        }};
        for (int i = 0; i < kHarpStrings; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const double m = static_cast<double>(kNotes[idx]);
            const double f0 = midiNoteToHz(m) * std::pow(2.0, railsbackStretchCents(m) / 1200.0);
            const double w = kTwoPi * std::min(f0, sampleRate * 0.40) / sampleRate;
            cosW[idx] = std::cos(w);
            sinW[idx] = std::sin(w);
            // Damper-down: quiet short muting; pedal-up: lush 2.8-5.0 s sympathetic bloom!
            rDown[idx] = std::clamp(std::exp(-6.907755 / (0.18 * sampleRate)), 0.0, 0.9990);
            rUp[idx]   = std::clamp(std::exp(-6.907755 / (std::clamp(4.2 * std::pow(220.0 / f0, 0.25), 2.2, 6.0) * sampleRate)), 0.0, 0.99975);
            const double pan = std::clamp((m - 60.0) / 36.0, -0.75, 0.75);
            const double ang = (pan * 0.5 + 0.5) * (kPi * 0.5);
            panL[idx] = std::cos(ang);
            panR[idx] = std::sin(ang);
        }
        reset();
    }

    void reset() noexcept
    {
        re.fill(0.0);
        im.fill(0.0);
    }

    void process(double bridgeDrive, bool pedalDown, double& outL, double& outR) noexcept
    {
        // Exact peak-resonance normalization: |H_res| = 1 / (1 - r), so scaling input by (1 - r)
        // keeps max resonant gain strictly bounded <= kHarpGain at EVERY pitch, decay time, and sample rate!
        const double safeDrive = (bridgeDrive >= -100.0 && bridgeDrive <= 100.0) ? bridgeDrive : 0.0;
        const double boundedDrive = std::tanh(safeDrive * 0.85);
        const double kHarpGain = pedalDown ? 0.085 : 0.008;
        double sL = 0.0;
        double sR = 0.0;
        for (int i = 0; i < kHarpStrings; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const double r = pedalDown ? rUp[idx] : rDown[idx];
            const double drive = boundedDrive * kHarpGain * (1.0 - r);
            const double ar = r * cosW[idx];
            const double ai = r * sinW[idx];
            const double cr = re[idx];
            const double ci = im[idx];
            const double nr = ar * cr - ai * ci + drive;
            const double ni = ar * ci + ai * cr;
            const double safeR = (nr >= -1.0 && nr <= 1.0) ? nr : 0.0;
            const double safeI = (ni >= -1.0 && ni <= 1.0) ? ni : 0.0;
            re[idx] = safeR;
            im[idx] = safeI;
            sL += safeI * panL[idx];
            sR += safeI * panR[idx];
        }
        if (!(sL >= -100.0 && sL <= 100.0) || !(sR >= -100.0 && sR <= 100.0))
        {
            reset();
            sL = 0.0;
            sR = 0.0;
        }
        outL = sL;
        outR = sR;
    }

private:
    double sampleRate = 48000.0;
    std::array<double, kHarpStrings> cosW {};
    std::array<double, kHarpStrings> sinW {};
    std::array<double, kHarpStrings> rDown {};
    std::array<double, kHarpStrings> rUp {};
    std::array<double, kHarpStrings> panL {};
    std::array<double, kHarpStrings> panR {};
    std::array<double, kHarpStrings> re {};
    std::array<double, kHarpStrings> im {};
};

// One coupled physical piano voice:
// - Stulov nonlinear hysteretic felt hammer ODE coupled implicitly to string modes (0.4..5 ms)
// - Up to 32 partials obeying EXACT stiff-string law f_n = n * f0 * sqrt((1 + B n^2)/(1 + B))
// - Weinreich two-stage decay: Prompt (vertical, fast) + Singing A/B (horizontal/unison, slow)
// - Wooden keybed knock + band-passed felt scrape transient
// - Lorenz chaotic pinblock & felt drift
// - Per-voice bridge saturation (exact transparent bypass at drive=0, asym=0)
class DispersionVoice
{
public:
    bool active = false;
    bool held = false;
    bool sustained = false;
    int midiNote = 60;
    int triggeredTranspose = 0;
    int voiceIndex = 0;
    int zoneIndex = 2;
    double velocity = 0.0;
    double baseFreqHz = 261.63;
    double panLeft = 0.7071;
    double panRight = 0.7071;
    std::uint64_t age = 0;
    double energyEnv = 0.0;
    int silentSamples = 0;
    double sampleRate = 48000.0;

    // Active partial table (velocity-scaled modal coordinates: v_n = q_dot, w_n = omega_n * q_n)
    int numPartials = 0;
    std::array<double, kMaxPartials> phi {};          // Exact spatial mode shape sin(n * pi * beta)
    std::array<double, kMaxPartials> modeSign {};     // (-1)^(n+1) bridge force sign
    std::array<double, kMaxPartials> modeOutGain {};  // Balanced bridge-to-radiation weight
    std::array<double, kMaxPartials> modeOmega {};    // Rad/s (at note-on)
    std::array<double, kMaxPartials> modeFreqRatio {};// f_n / f0

    // Prompt (vertical polarization — strong bridge coupling, fast decay)
    std::array<double, kMaxPartials> pV {};
    std::array<double, kMaxPartials> pW {};
    std::array<double, kMaxPartials> pAr {};
    std::array<double, kMaxPartials> pAi {};
    std::array<double, kMaxPartials> pOneMinusR {}; // 1 - rP for strictly passive sympathetic coupling

    // Singing A (horizontal polarization / -detune — weak bridge coupling, slow singing aftersound)
    std::array<double, kMaxPartials> sAV {};
    std::array<double, kMaxPartials> sAW {};
    std::array<double, kMaxPartials> sAAr {};
    std::array<double, kMaxPartials> sAAi {};
    std::array<double, kMaxPartials> sOneMinusR {}; // 1 - rS for strictly passive sympathetic coupling

    // Singing B (3rd chorus string / +detune — active when unison > 0)
    std::array<double, kMaxPartials> sBV {};
    std::array<double, kMaxPartials> sBW {};
    std::array<double, kMaxPartials> sBAr {};
    std::array<double, kMaxPartials> sBAi {};

    // Real Stulov nonlinear hysteretic felt hammer state (active only during ~0.4-5 ms strike!)
    bool hammerActive = false;
    int hammerSamples = 0;
    int maxHammerSamples = 400;
    int hammerOffCount = 0;
    double hammerY = 0.0;      // Hammer displacement (m)
    double hammerV = 0.0;      // Hammer velocity (m/s)
    double hammerMass = 0.0087;// Physical mass (kg)
    double hammerK = 2.0e9;    // Felt stiffness (N / m^p)
    double hammerP = 2.6;      // Felt power-law exponent
    double hammerTau = 0.00012;// Stulov short-memory hysteresis time (s)
    double stringMass = 0.0068;// Physical string mass (kg)
    double modalPhiSqSum = 1.0;// Sum of phi_n^2 for implicit Stulov stability
    double hammerOutScale = 1.0;
    double hammerWeightFactor = 1.0;
    double lastContactTimeMs = 0.0; // Observable diagnostic for physics tests

    // Subtle mechanical action knock (wooden keybed thump) + band-passed felt scrape
    int mechSample = 0;
    int mechMaxSamples = 2000;
    double knockPhase = 0.0;
    double knockFreqRad = 0.0;
    double knockEnv = 0.0;
    double knockDecay = 0.99;
    double scrapeEnv = 0.0;
    double scrapeDecay = 0.99;
    double scrapeGain = 0.0;
    double knockGain = 0.0;
    double scrapeScale = 0.0;
    ActionNoiseFilter scrapeFilter;
    std::uint32_t rngState = 0x12345678u;

    // Smooth voice-steal crossfade / retrigger
    double fadeGain = 1.0;
    double fadeStep = 0.0;
    bool pendingRetrigger = false;
    bool pendingHeld = true;
    bool pendingSustained = false;
    int pendingNote = 60;
    double pendingVel = 0.0;
    std::uint64_t pendingAge = 0;
    std::uint32_t pendingCounter = 0;

    // Lorenz wear & control-rate cache
    LorenzChaos chaos;
    double voiceRateMult = 1.0;
    int ctrlCounter = 0;
    double cachedPitchMod = 1.0;
    double cachedDampMod = 0.0;
    double cachedDrive = 0.0;
    double cachedAsym = 0.0;
    double cachedCurve = 0.25;
    double cachedUnisonBlend = 0.0;
    double tensionGlideEnv = 0.0;
    double tensionGlideDecay = 0.999;

    // Cached harmonicity & register state
    double effectiveMidi = 60.0;
    double strikeBeta = 0.145;
    double lastStiffness = -1.0;
    int lastStages = -1;
    double lastDecay = -1.0;
    double lastDamping = -1.0;
    double lastKeytrack = -1.0;
    double lastUnison = -1.0;
    double lastBend = 0.0;
    bool lastReleasing = false;

    void prepare(double sr, int idx) noexcept
    {
        sampleRate = safeSampleRate(sr);
        voiceIndex = idx;
        tensionGlideDecay = std::exp(-1.0 / (sampleRate * 0.055));
        reset();
    }

    void reset() noexcept
    {
        active = false;
        held = false;
        sustained = false;
        numPartials = 0;
        energyEnv = 0.0;
        silentSamples = 0;
        hammerActive = false;
        hammerSamples = 0;
        hammerOffCount = 0;
        hammerY = 0.0;
        hammerV = 0.0;
        lastContactTimeMs = 0.0;
        mechSample = 0;
        knockEnv = 0.0;
        scrapeEnv = 0.0;
        fadeGain = 1.0;
        fadeStep = 0.0;
        pendingRetrigger = false;
        pendingHeld = true;
        pendingSustained = false;
        tensionGlideEnv = 0.0;
        ctrlCounter = 0;
        lastStiffness = -1.0;
        lastStages = -1;
        lastDecay = -1.0;
        lastDamping = -1.0;
        lastKeytrack = -1.0;
        lastUnison = -1.0;
        lastBend = 0.0;
        lastReleasing = false;

        pV.fill(0.0); pW.fill(0.0); pAr.fill(0.0); pAi.fill(0.0); pOneMinusR.fill(0.0);
        sAV.fill(0.0); sAW.fill(0.0); sAAr.fill(0.0); sAAi.fill(0.0); sOneMinusR.fill(0.0);
        sBV.fill(0.0); sBW.fill(0.0); sBAr.fill(0.0); sBAi.fill(0.0);
        scrapeFilter.reset();
        chaos.reset();
    }

    void requestTrigger(int note, double vel, const Params& p, std::uint64_t orderAge, std::uint32_t noteCounter) noexcept
    {
        if (active && energyEnv > 0.01)
        {
            pendingRetrigger = true;
            pendingHeld = true;
            pendingSustained = false;
            pendingNote = note;
            pendingVel = vel;
            pendingAge = orderAge;
            pendingCounter = noteCounter;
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
        fadeStep = 0.0;

        effectiveMidi = static_cast<double>(midiNote + triggeredTranspose);
        const double stretchCents = railsbackStretchCents(effectiveMidi);
        baseFreqHz = std::clamp(midiNoteToHz(effectiveMidi) * std::pow(2.0, stretchCents / 1200.0),
                                kMinNoteFreqHz, std::min(kMaxNoteFreqHz, sampleRate * 0.36));

        // Map key position along curved bass/tenor/mid/treble bridges
        if (midiNote < 38) zoneIndex = 0;
        else if (midiNote < 54) zoneIndex = 1;
        else if (midiNote < 72) zoneIndex = 2;
        else zoneIndex = 3;

        // Subtle concert-grand keyboard panning (bass left, treble right)
        const double panNorm = std::clamp((static_cast<double>(midiNote) - 60.0) / 48.0, -0.78, 0.78);
        const double angle = (panNorm * 0.5 + 0.5) * (kPi * 0.5);
        panLeft = std::cos(angle);
        panRight = std::sin(angle);

        // Clear modal state cleanly for crisp strike
        pV.fill(0.0); pW.fill(0.0);
        sAV.fill(0.0); sAW.fill(0.0);
        sBV.fill(0.0); sBW.fill(0.0);

        // Seed deterministic per-voice PRNG + Lorenz butterfly lobe
        const double spread = safeClamp(static_cast<double>(p.chaosSpread), 0.0, 1.0, 0.0);
        rngState = 0x9E3779B9u ^ (static_cast<std::uint32_t>(voiceIndex + 1) * 2654435761u)
                 ^ (noteCounter * 2246822519u);
        if (rngState == 0u)
            rngState = 0x13579BDFu;
        chaos.seed(voiceIndex, spread, noteCounter);
        const double offset = (static_cast<double>(voiceIndex % 7) - 3.0) * 0.12;
        voiceRateMult = 1.0 + spread * offset;

        // Physical Steinway D hammer & string chorus scale design (Chabassier & Durufle / INRIA RT-425)
        // Bass (<30): single wound string; Tenor (30..45): double chorus; Mid/Treble (>45): triple chorus!
        const double mNorm = std::clamp((effectiveMidi - 21.0) / 87.0, 0.0, 1.0);
        const double singleStringMass = 0.095 * std::pow(0.00055 / 0.095, std::pow(mNorm, 0.90));
        const double chorusCount = (effectiveMidi < 30.0) ? 1.0 : ((effectiveMidi < 46.0) ? 2.0 : 3.0);
        stringMass = singleStringMass * chorusCount;
        const double baseHammerMass = 0.0111 + (0.0057 - 0.0111) * std::pow(mNorm, 0.85);
        const double massKnob = safeClamp(static_cast<double>(p.mass), 0.0, 1.0, 0.50);
        // Mass knob spans light agile mallet (0.35x) -> heavy thunderous concert bass hammer (2.60x)
        hammerMass = baseHammerMass * (0.35 * std::pow(2.60 / 0.35, massKnob));
        // Weight tilt reinforces physical low-end fullness without a huge +15 dB loudness jump
        hammerWeightFactor = 0.78 + 0.44 * massKnob;

        // Expressive Hardness + Velocity -> Hardness shaping Stulov felt stiffness K, exponent p,
        // and Chaigne-Askenfelt spatial felt contact width fFelt
        const double hardness = safeClamp(static_cast<double>(p.hardness), 0.0, 1.0, 0.50);
        const double velHard = safeClamp(static_cast<double>(p.velHardness), 0.0, 1.0, 0.0);
        double effHardness = hardness;
        if (velHard > 0.0)
        {
            const double velTarget = std::clamp(0.08 + hardness * (0.28 + 1.10 * velocity) + 0.34 * (velocity - 0.5), 0.0, 1.0);
            effHardness = std::clamp(hardness + (velTarget - hardness) * velHard, 0.0, 1.0);
        }

        // Per-key felt stiffness anchored to real Steinway D values (M60 ~ 1.8e8..1.6e9 N/m^p)
        const double baseK = 1.6e8 * std::pow(2.4e11 / 1.6e8, std::pow(mNorm, 0.96));
        hammerK = baseK * (0.18 * std::pow(24.0 / 0.18, std::pow(effHardness, 1.05)));
        hammerP = 2.00 + 0.65 * mNorm + 0.35 * effHardness;

        // Pulse Phase shifts Stulov felt hysteresis / contact skew & bite (tau_h)
        const double pulsePhase = safeClamp(static_cast<double>(p.pulsePhase), 0.0, 1.0, 0.30);
        const double baseTau = 0.000012 + 0.000045 * (1.0 - 0.55 * mNorm);
        hammerTau = baseTau * (0.08 + 3.40 * pulsePhase);

        // Initial hammer velocity (real piano pp ~ 0.35 m/s -> ff ~ 4.4 m/s; vel < 0.015 = silent key hold!)
        const double vScale = (velocity < 0.015) ? 0.0 : (0.18 + 4.22 * std::pow(velocity, 1.35));
        hammerV = vScale;
        hammerY = 0.0;
        hammerActive = (vScale > 0.0);
        hammerSamples = 0;
        hammerOffCount = 0;
        maxHammerSamples = std::max(16, static_cast<int>(sampleRate * 0.009)); // 9 ms safety cap
        lastContactTimeMs = 0.0;

        // Strike position: beta=0.045 (glassy bridge), default 0.22 -> 0.145 (~1/6.9 Steinway!), 1.0 -> 0.50 (hollow center)
        const double strike = safeClamp(static_cast<double>(p.strikePos), 0.0, 1.0, 0.22);
        strikeBeta = 0.045 + 0.455 * strike;

        // Subtle nonlinear tension pitch flare on loud bass/mid hits (real piano attack bark)
        tensionGlideEnv = (velocity < 0.015) ? 0.0 : (std::pow(velocity, 1.8) * std::clamp(1.1 - 0.85 * mNorm, 0.12, 1.0));

        // Mechanical keybed/hammer-shank knock + band-passed felt scrape transient
        // Exact zero at scrape == 0.0 or silent key hold!
        const double scrape = safeClamp(static_cast<double>(p.scrape), 0.0, 1.0, 0.12);
        scrapeScale = scrape;
        if (scrape > 0.0 && velocity >= 0.015)
        {
            const double woodFreq = 165.0 + 180.0 * mNorm + 35.0 * (nextNoise());
            knockFreqRad = kTwoPi * woodFreq / sampleRate;
            knockPhase = 0.0;
            knockEnv = 1.0;
            knockDecay = std::exp(-1.0 / (sampleRate * 0.0065));
            knockGain = scrape * (0.065 + 0.14 * velocity) * (1.0 - 0.35 * mNorm);

            const double bpFc = std::clamp(650.0 + 3600.0 * (0.4 * effHardness + 0.6 * mNorm), 400.0, sampleRate * 0.38);
            scrapeFilter.reset();
            scrapeFilter.setBandpass(bpFc, 1.6, sampleRate);
            scrapeEnv = 1.0;
            scrapeDecay = std::exp(-1.0 / (sampleRate * (0.010 + 0.014 * (1.0 - 0.5 * mNorm))));
            scrapeGain = scrape * (0.09 + 0.18 * velocity);
            mechMaxSamples = std::max(32, static_cast<int>(sampleRate * 0.09));
        }
        else
        {
            knockGain = 0.0;
            scrapeGain = 0.0;
            mechMaxSamples = 0;
        }
        mechSample = 0;

        // Build active partial table with EXACT stiff-string law, real spatial mode shapes,
        // and continuous Chaigne-Askenfelt felt contact spectrum (soft wool -> concert grand -> hard tack!)
        const double B = computeEffectiveB(effectiveMidi, p.stiffness, p.stages);
        const double maxPartialHz = std::min(18500.0, sampleRate * 0.44);
        const double bNorm = std::sqrt(1.0 + B);
        // Pitch-tracked felt spectral corner (fundamental always preserved at 1.0!)
        const double keyFeltScale = std::clamp(std::pow(baseFreqHz / 261.63, 0.42), 0.50, 2.50);
        const double fFelt = 260.0 * std::pow(16000.0 / 260.0, std::pow(effHardness, 1.05)) * keyFeltScale;
        // Mass slightly thickens the hammer contact footprint (heavier bass felt = warmer top end)
        const double massFeltScale = 1.25 - 0.42 * massKnob;
        const double invFelt = 1.0 / std::max(120.0, fFelt * massFeltScale);

        int count = 0;
        double phiSq = 0.0;
        for (int n = 1; n <= kMaxPartials; ++n)
        {
            const double nd = static_cast<double>(n);
            const double fn = nd * baseFreqHz * std::sqrt(1.0 + B * nd * nd) / bNorm;
            if (fn >= maxPartialHz)
                break;
            const auto idx = static_cast<std::size_t>(count);
            const double sVal = std::sin(nd * kPi * strikeBeta);
            phi[idx] = sVal;
            phiSq += sVal * sVal;
            modeSign[idx] = ((n & 1) == 1) ? 1.0 : -1.0;

            // Spatial felt compression rolloff (h1 == 1.0 exact; upper partials bloom vividly with Hardness & velocity!)
            const double df = std::max(0.0, fn - baseFreqHz) * invFelt;
            const double feltGain = std::exp(-0.42 * df * df);
            // Bright upper-partial bridge radiation balance (lifts h3..h10 so default M60 sings like a real Steinway!)
            const double hammerLift = (n <= 1) ? 1.0 : (1.0 + 0.55 * effHardness + 0.45 * std::min(1.0, (nd - 1.0) * 0.25));
            modeOutGain[idx] = (feltGain * hammerLift) / std::pow(nd, 0.10);
            modeOmega[idx] = kTwoPi * fn;
            modeFreqRatio[idx] = fn / baseFreqHz;
            ++count;
        }
        numPartials = std::max(1, count);
        modalPhiSqSum = std::max(0.25, phiSq);

        // Velocity-consistent acoustic output normalization (leaves >0 dBFS headroom, zero hidden limiter!)
        // Single notes sit richly around -15..-11 dBFS; 6-note fortissimo chords stay cleanly ~0.82 (-1.7 dBFS).
        const double regGain = std::clamp(std::pow(baseFreqHz / 261.63, 0.14), 0.78, 1.32);
        const double strikeComp = std::clamp(1.22 - 0.36 * strike, 0.86, 1.22);
        const double massNorm = std::clamp(1.0 / std::pow(hammerMass / baseHammerMass, 0.18), 0.78, 1.22);
        const double outVelDen = (vScale > 0.0) ? vScale : 1.0;
        hammerOutScale = (0.24 / outVelDen) * (0.22 + 0.78 * std::pow(std::max(0.05, velocity), 1.15))
                       * regGain * strikeComp * massNorm * hammerWeightFactor;

        // Force full coefficient calculation on sample 0
        ctrlCounter = 0;
        lastStiffness = -1.0;
        lastStages = -1;
        lastDecay = -1.0;
        lastDamping = -1.0;
        lastKeytrack = -1.0;
        lastUnison = -1.0;
        lastBend = 0.0;
        lastReleasing = (!held && !sustained);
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

    // Recomputes modal frequencies & Weinreich Prompt/Singing decay rates at control rate
    void updateModalCoeffs(double stiffness, int stages, double decaySec, double damping,
                           double keytrack, double unisonCents, double bendRatio) noexcept
    {
        const bool isReleasing = (!held && !sustained);
        const double B = computeEffectiveB(effectiveMidi, stiffness, stages);
        const double bNorm = std::sqrt(1.0 + B);

        // Register-dependent fundamental decay scaling (bass rings longer, treble crisper but natural!)
        const double mNorm = std::clamp((effectiveMidi - 21.0) / 87.0, 0.0, 1.0);
        const double regDecayMult = std::clamp(1.45 * std::pow(0.28 / 1.45, std::pow(mNorm, 1.15)), 0.24, 1.55);
        const double damperTime = std::clamp(0.095 + 0.24 * (220.0 / std::max(55.0, baseFreqHz)), 0.095, 0.36);
        const double baseT60 = isReleasing
            ? std::min(decaySec * regDecayMult, damperTime)
            : std::max(0.10, decaySec * regDecayMult);

        // Per-partial frequency-dependent damping (Bank / Chaigne / Steinway D law)
        // Damping 0% = almost pure open bell-like sustain; 30% = authentic warm Steinway; 100% = soft felt mute
        const double keyOffset = std::clamp((effectiveMidi - 60.0) / 30.0, -1.5, 1.5);
        const double effDamp = std::clamp(damping + keytrack * 0.72 * keyOffset + cachedDampMod, 0.0, 1.0);
        const double dampCurve = std::pow(effDamp, 1.25);
        // Controls how quickly upper partials decay relative to the fundamental (real acoustic warmth!)
        const double alpha1 = 0.04 + 1.45 * dampCurve;     // linear internal loss
        const double alpha2 = 0.005 + 0.125 * dampCurve;   // quadratic air/felt loss

        // Subtle nonlinear tension pitch flare on loud ff attacks (relaxes downward as energy fades)
        const double glideRatio = 1.0 + 0.0032 * tensionGlideEnv;
        const double f0 = std::clamp(baseFreqHz * bendRatio * cachedPitchMod * glideRatio,
                                     kMinNoteFreqHz, std::min(kMaxNoteFreqHz, sampleRate * 0.42));

        // Natural subtle vertical/horizontal polarization frequency split + user Unison detune
        const double polSplitHz = 0.16 + 0.32 * mNorm;
        const double uniDetuneRatio = (unisonCents > 0.0) ? std::pow(2.0, unisonCents / 1200.0) : 1.0;
        const double uniInvRatio = 1.0 / uniDetuneRatio;

        // Real Weinreich two-stage decay ratio:
        // Prompt (vertical, strongly coupled to bridge) decays fast (~14-20 dB/s on C4);
        // Singing (horizontal, weakly coupled) carries a long singing aftersound (~3.5-5.5 dB/s)!
        const double promptMult = isReleasing ? 1.15 : 2.15;
        const double singingMult = isReleasing ? 1.05 : 0.34;
        const double sigma0 = 6.907755 / baseT60;
        const double maxOmega = kPi * sampleRate * 0.88;
        // Sample-rate-invariant passivity ceiling (allows full 60 s Decay up to 384 kHz, strictly < 1.0!)
        const double rMax = std::min(0.9999998, std::exp(-6.907755 / (120.0 * sampleRate)));

        for (int i = 0; i < numPartials; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            const double nd = static_cast<double>(i + 1);
            const double fRel = nd * std::sqrt(1.0 + B * nd * nd) / bNorm;
            const double fn = f0 * fRel;
            const double omega = std::min(kTwoPi * fn, maxOmega);
            modeOmega[idx] = omega;
            modeFreqRatio[idx] = fRel;

            // High partials drop faster under felt damper release too (like real wool dampers!)
            const double dampMult = isReleasing ? (1.0 + 0.25 * (nd - 1.0)) : 1.0;
            const double lossFactor = (1.0 + alpha1 * (fRel - 1.0) + alpha2 * (fRel * fRel - 1.0)) * dampMult;
            const double sigmaBase = sigma0 * lossFactor;

            const double rP = std::clamp(std::exp(-(sigmaBase * promptMult) / sampleRate), 0.0, rMax);
            const double wP = omega / sampleRate;
            pAr[idx] = rP * std::cos(wP);
            pAi[idx] = rP * std::sin(wP);
            pOneMinusR[idx] = 1.0 - rP;

            const double rS = std::clamp(std::exp(-(sigmaBase * singingMult) / sampleRate), 0.0, rMax);
            const double wA = std::min(omega * uniInvRatio + kTwoPi * polSplitHz, maxOmega) / sampleRate;
            sAAr[idx] = rS * std::cos(wA);
            sAAi[idx] = rS * std::sin(wA);
            sOneMinusR[idx] = 1.0 - rS;

            const double wB = std::min(omega * uniDetuneRatio - kTwoPi * (polSplitHz * 0.6), maxOmega) / sampleRate;
            sBAr[idx] = rS * std::cos(wB);
            sBAi[idx] = rS * std::sin(wB);
        }

        lastStiffness = stiffness;
        lastStages = stages;
        lastDecay = decaySec;
        lastDamping = damping;
        lastKeytrack = keytrack;
        lastUnison = unisonCents;
        lastBend = bendRatio;
        lastReleasing = isReleasing;
    }

    // One-sample advance: Stulov hammer substepping (while contacting) + Weinreich modal rotation
    double processSample(double sympExcite, double& outBridgeDrive) noexcept
    {
        // Step 1: Rotate modes and accumulate physical modal sum
        double vStr = 0.0;
        double yStr = 0.0;
        double promptOut = 0.0;
        double singAOut = 0.0;
        double singBOut = 0.0;
        double peakAbs = 0.0;

        const bool useUnisonB = (cachedUnisonBlend > 0.0);
        const int nP = numPartials;

        if (hammerActive)
        {
            // Implicitly substepped Stulov nonlinear hysteretic felt hammer ODE!
            // Zero heap allocs, strictly non-negative force (hammer pushes, never pulls),
            // unconditionally stable under backward damping even at 8 kHz & Hardness = 100%!
            const double dt = 1.0 / (sampleRate * static_cast<double>(kHammerSubsteps));
            const double invHm = 1.0 / hammerMass;
            const double invSm2 = 2.0 / stringMass;
            const double effMassInv = invHm + invSm2 * modalPhiSqSum;
            const double maxForce = 2200.0;
            const double stepRot = 1.0 / static_cast<double>(kHammerSubsteps);

            for (int sub = 0; sub < kHammerSubsteps; ++sub)
            {
                // Estimate string displacement & velocity at exact strike point beta
                yStr = 0.0;
                vStr = 0.0;
                for (int i = 0; i < nP; ++i)
                {
                    const auto idx = static_cast<std::size_t>(i);
                    const double ph = phi[idx];
                    const double w = pW[idx];
                    const double v = pV[idx];
                    const double om = std::max(1.0, modeOmega[idx]);
                    yStr += ph * (w / om);
                    vStr += ph * v;
                }

                const double u = hammerY - yStr;
                double F = 0.0;
                if (u > 0.0)
                {
                    const double uSafe = std::min(u, 0.008); // physical 8 mm max felt compression guard
                    const double fSpring = hammerK * std::pow(uSafe, hammerP);
                    const double dFdu = (uSafe > 1.0e-7) ? (hammerP * fSpring / uSafe) : 0.0;
                    const double vRel = hammerV - vStr;
                    // Exact short-memory implicit Stulov felt damping (stable at any substep dt)
                    const double dampDen = 1.0 + std::max(0.0, hammerTau * dFdu * effMassInv * dt);
                    F = (fSpring + hammerTau * dFdu * vRel) / dampDen;
                    F = std::clamp(F, 0.0, maxForce);
                    hammerOffCount = 0;
                }
                else
                {
                    ++hammerOffCount;
                }

                // Update hammer kinematics (semi-implicit Euler)
                hammerV -= F * invHm * dt;
                hammerY += hammerV * dt;

                // Apply impulse to Prompt (vertical) and Singing A/B (subtle angled crown unevenness)
                const double kickBase = F * invSm2 * dt;
                for (int i = 0; i < nP; ++i)
                {
                    const auto idx = static_cast<std::size_t>(i);
                    const double omSub = modeOmega[idx] * dt;
                    const double cSub = std::cos(omSub);
                    const double sSub = std::sin(omSub);
                    const double kick = kickBase * phi[idx];

                    // Prompt (vertical main strike)
                    double pv = pV[idx] + kick;
                    double pw = pW[idx];
                    const double npv = cSub * pv - sSub * pw;
                    const double npw = sSub * pv + cSub * pw;
                    pV[idx] = fastClamp(npv, 40.0);
                    pW[idx] = fastClamp(npw, 40.0);

                    // Singing A (horizontal polarization + chorus string 2)
                    double av = sAV[idx] + kick * 0.88;
                    double aw = sAW[idx];
                    const double nav = cSub * av - sSub * aw;
                    const double naw = sSub * av + cSub * aw;
                    sAV[idx] = fastClamp(nav, 40.0);
                    sAW[idx] = fastClamp(naw, 40.0);

                    if (useUnisonB)
                    {
                        // Singing B (chorus string 3 — slightly asymmetric hammer crown impulse!)
                        double bv = sBV[idx] + kick * 0.82;
                        double bw = sBW[idx];
                        const double nbv = cSub * bv - sSub * bw;
                        const double nbw = sSub * bv + cSub * bw;
                        sBV[idx] = fastClamp(nbv, 40.0);
                        sBW[idx] = fastClamp(nbw, 40.0);
                    }
                }
                (void)stepRot;
            }

            ++hammerSamples;
            // End contact cleanly once hammer rebounds off the string for >0.25 ms or safety cap reached
            const int offLimit = std::max(8, static_cast<int>(sampleRate * 0.00025));
            if ((hammerOffCount >= offLimit && hammerV < 0.0) || hammerSamples >= maxHammerSamples)
            {
                hammerActive = false;
                lastContactTimeMs = (1000.0 * static_cast<double>(hammerSamples)) / sampleRate;
            }
            // Always emit modal output (including exact exit sample — zero impulse click!)
            for (int i = 0; i < nP; ++i)
            {
                const auto idx = static_cast<std::size_t>(i);
                const double og = modeOutGain[idx] * modeSign[idx];
                promptOut += pW[idx] * og;
                singAOut  += sAW[idx] * og;
                if (useUnisonB) singBOut += sBW[idx] * og;
                peakAbs = std::max(peakAbs, std::abs(pW[idx]));
            }
        }
        else
        {
            // Free vibration: strictly passive 4-mul / 2-add complex phasor rotation per mode!
            // Peak-resonance-normalized sympathetic drive: |H_res| * (1 - r) === 1.000000 at every
            // pitch, decay time (0.1..60 s), damping, and sample rate (8..384 kHz).
            const double symp = (sympExcite >= -100.0 && sympExcite <= 100.0)
                ? fastClamp(sympExcite, 1.0)
                : 0.0;
            for (int i = 0; i < nP; ++i)
            {
                const auto idx = static_cast<std::size_t>(i);
                const double sScale = (i < 4) ? (symp * phi[idx]) : 0.0;
                const double sympP = sScale * pOneMinusR[idx];
                const double sympS = sScale * sOneMinusR[idx] * 0.65;

                // Prompt (vertical, fast early decay)
                const double pv = pV[idx];
                const double pw = pW[idx];
                const double par = pAr[idx];
                const double pai = pAi[idx];
                const double npv = par * pv - pai * pw + sympP;
                const double npw = par * pw + pai * pv;
                const double spv = (npv >= -40.0 && npv <= 40.0) ? npv : 0.0;
                const double spw = (npw >= -40.0 && npw <= 40.0) ? npw : 0.0;
                pV[idx] = spv;
                pW[idx] = spw;

                // Singing A (horizontal / chorus 2, slow singing aftersound)
                const double av = sAV[idx];
                const double aw = sAW[idx];
                const double sar = sAAr[idx];
                const double sai = sAAi[idx];
                const double nav = sar * av - sai * aw + sympS;
                const double naw = sar * aw + sai * av;
                const double sav = (nav >= -40.0 && nav <= 40.0) ? nav : 0.0;
                const double saw = (naw >= -40.0 && naw <= 40.0) ? naw : 0.0;
                sAV[idx] = sav;
                sAW[idx] = saw;

                const double og = modeOutGain[idx] * modeSign[idx];
                promptOut += spw * og;
                singAOut  += saw * og;
                const double aP = std::abs(spw);
                const double aA = std::abs(saw);
                peakAbs = std::max(peakAbs, std::max(aP, aA));

                if (useUnisonB)
                {
                    const double bv = sBV[idx];
                    const double bw = sBW[idx];
                    const double sbr = sBAr[idx];
                    const double sbi = sBAi[idx];
                    const double nbv = sbr * bv - sbi * bw + sympS;
                    const double nbw = sbr * bw + sbi * bv;
                    const double sbv = (nbv >= -40.0 && nbv <= 40.0) ? nbv : 0.0;
                    const double sbw = (nbw >= -40.0 && nbw <= 40.0) ? nbw : 0.0;
                    sBV[idx] = sbv;
                    sBW[idx] = sbw;
                    singBOut += sbw * og;
                    peakAbs = std::max(peakAbs, std::abs(sbw));
                }
            }
        }

        // Authentic Weinreich bridge force sum: loud Prompt initial attack + slow Singing aftersound
        // (and smooth unison 3-string beating when unison > 0!)
        double singMix = singAOut;
        if (useUnisonB)
            singMix = (1.0 - cachedUnisonBlend) * singAOut + cachedUnisonBlend * (0.58 * singAOut + 0.58 * singBOut);
        double sig = (0.78 * promptOut + 0.34 * singMix) * hammerOutScale;

        // Add subtle mechanical wooden keybed knock + band-passed felt scrape transient
        if (mechSample < mechMaxSamples)
        {
            const double knock = std::sin(knockPhase) * knockEnv * knockGain;
            knockPhase += knockFreqRad;
            knockEnv *= knockDecay;
            const double scrape = scrapeFilter.processBp(nextNoise()) * scrapeEnv * scrapeGain;
            scrapeEnv *= scrapeDecay;
            sig += (knock + scrape) * (0.55 + 0.45 * hammerWeightFactor);
            ++mechSample;
        }

        // Linear string force feeds the shared bridge bus strictly BEFORE nonlinear saturation
        // so Drive/Asymmetry can never inject energy into the sympathetic feedback loop!
        const double linearBridge = (sig >= -100.0 && sig <= 100.0) ? fastClamp(sig, 1.8) : 0.0;

        // Apply nonlinear bridge/wire saturation (transparent at drive=0, asym=0)
        if (cachedDrive > 0.0 || cachedAsym != 0.0)
        {
            sig = applyLoopSaturation(sig, cachedDrive, cachedAsym, cachedCurve);
            sig *= (1.0 + 0.45 * cachedDrive);
        }

        if (!(sig >= -100.0 && sig <= 100.0))
        {
            reset();
            outBridgeDrive = 0.0;
            return 0.0;
        }

        tensionGlideEnv *= tensionGlideDecay;
        outBridgeDrive = linearBridge;
        return sig * fadeGain;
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

        outDcL.prepare(sampleRate, 8.0);
        outDcR.prepare(sampleRate, 8.0);
        bridgeDc.prepare(sampleRate, 15.0);
        soundboard.prepare(sampleRate);
        harp.prepare(sampleRate);

        // Rate-invariant control-rate update (~1.5 kHz -> 32 samples @ 48 kHz)
        controlInterval = std::clamp(static_cast<int>(std::round(sampleRate / 1500.0)), 16, 128);
        energyEnvDecay = std::exp(-1.0 / (sampleRate * 0.025));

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
        bridgeDc.reset();
        soundboard.reset();
        harp.reset();
        prevBridgeBus = 0.0;
        prevVoiceBridge.fill(0.0);
        prevHeldCount = 0;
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
        smoothDamping.reset(safeClamp(static_cast<double>(p.damping), 0.0, 1.0, 0.30));
        smoothKeytrack.reset(safeClamp(static_cast<double>(p.keytrackDamp), -1.0, 1.0, 0.25));
        smoothDrive.reset(safeClamp(static_cast<double>(p.drive), 0.0, 1.0, 0.0));
        smoothAsym.reset(safeClamp(static_cast<double>(p.asymmetry), -1.0, 1.0, 0.0));
        smoothCurve.reset(safeClamp(static_cast<double>(p.curve), 0.0, 1.0, 0.25));
        smoothVelDrive.reset(safeClamp(static_cast<double>(p.velDrive), 0.0, 1.0, 0.0));
        smoothWear.reset(safeClamp(static_cast<double>(p.wear), 0.0, 1.0, 0.08));
        smoothPitchDrift.reset(safeClamp(static_cast<double>(p.pitchDrift), 0.0, 1.0, 0.25));
        smoothDampDrift.reset(safeClamp(static_cast<double>(p.dampDrift), 0.0, 1.0, 0.25));
        smoothChaosRate.reset(safeClamp(static_cast<double>(p.chaosRateHz), 0.01, 5.0, 0.45));
        smoothUnison.reset(safeClamp(static_cast<double>(p.unisonCents), 0.0, 50.0, 1.6));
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
        smoothDamping.setTarget(safeClamp(static_cast<double>(p.damping), 0.0, 1.0, 0.30));
        smoothKeytrack.setTarget(safeClamp(static_cast<double>(p.keytrackDamp), -1.0, 1.0, 0.25));
        smoothDrive.setTarget(safeClamp(static_cast<double>(p.drive), 0.0, 1.0, 0.0));
        smoothAsym.setTarget(safeClamp(static_cast<double>(p.asymmetry), -1.0, 1.0, 0.0));
        smoothCurve.setTarget(safeClamp(static_cast<double>(p.curve), 0.0, 1.0, 0.25));
        smoothVelDrive.setTarget(safeClamp(static_cast<double>(p.velDrive), 0.0, 1.0, 0.0));
        smoothWear.setTarget(safeClamp(static_cast<double>(p.wear), 0.0, 1.0, 0.08));
        smoothPitchDrift.setTarget(safeClamp(static_cast<double>(p.pitchDrift), 0.0, 1.0, 0.25));
        smoothDampDrift.setTarget(safeClamp(static_cast<double>(p.dampDrift), 0.0, 1.0, 0.25));
        smoothChaosRate.setTarget(safeClamp(static_cast<double>(p.chaosRateHz), 0.01, 5.0, 0.45));
        smoothUnison.setTarget(safeClamp(static_cast<double>(p.unisonCents), 0.0, 50.0, 1.6));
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
        const int chosen = findVoiceForNote(note);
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
                    v.ctrlCounter = 0;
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
                    v.ctrlCounter = 0;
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
        bridgeDc.reset();
        soundboard.reset();
        harp.reset();
        prevBridgeBus = 0.0;
        prevVoiceBridge.fill(0.0);
        prevHeldCount = 0;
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

    // Diagnostic readouts for offline physics verification
    double getLastContactTimeMs(int midiNote) const noexcept
    {
        for (const auto& v : voices)
            if (v.active && v.midiNote == midiNote && v.lastContactTimeMs > 0.0)
                return v.lastContactTimeMs;
        return 0.0;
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
        const double unisonBlend = std::clamp(unisonCents * 0.4, 0.0, 1.0);
        const double dtCtrlBase = std::clamp((chaosRate * 1.80 * static_cast<double>(controlInterval)) / sampleRate, 0.0, 0.02);

        std::array<double, kBoardZones> zones {};
        double directL = 0.0;
        double directR = 0.0;
        double nextBridgeBus = 0.0;
        int playing = 0;

        // Sympathetic coupling bus: strictly passive, self-excluded, DC-blocked, soft-clipped,
        // and voice-count normalized (loop gain G <= 0.11 << 1.0 at ALL settings & sample rates!).
        const double kSympGain = sustainPedalDown ? 0.14 : 0.06;
        const double invHeld = 1.0 / static_cast<double>(std::max(1, prevHeldCount));
        const double sympScale = kSympGain * invHeld;
        int heldNow = 0;

        for (int vi = 0; vi < kNumVoices; ++vi)
        {
            auto& v = voices[static_cast<std::size_t>(vi)];
            if (!v.active)
            {
                prevVoiceBridge[static_cast<std::size_t>(vi)] = 0.0;
                continue;
            }
            ++playing;

            if (v.pendingRetrigger)
            {
                v.fadeGain += v.fadeStep;
                if (v.fadeGain <= 0.0)
                {
                    v.startImmediate(v.pendingNote, v.pendingVel, p, v.pendingAge, v.pendingCounter,
                                     v.pendingHeld, v.pendingSustained);
                }
            }

            if (v.ctrlCounter <= 0)
            {
                v.ctrlCounter = controlInterval;

                v.cachedPitchMod = 1.0;
                v.cachedDampMod = 0.0;
                if (wear > 0.0)
                {
                    v.chaos.step(dtCtrlBase * v.voiceRateMult);
                    if (pitchDrift > 0.0)
                    {
                        const double cents = wear * pitchDrift * 36.0 * v.chaos.normX();
                        v.cachedPitchMod = std::pow(2.0, -cents / 1200.0);
                    }
                    if (dampDrift > 0.0)
                    {
                        v.cachedDampMod = wear * dampDrift * 0.85 * v.chaos.normZ();
                    }
                }

                // Velocity -> Drive (exact bypass when velDrive == 0)
                double effDrive = baseDrive;
                if (velDriveAmt > 0.0)
                {
                    const double velBoost = velDriveAmt * (0.35 * v.velocity + 0.55 * v.velocity * v.velocity);
                    effDrive = std::clamp(baseDrive + (1.0 - baseDrive) * velBoost, 0.0, 1.0);
                }
                v.cachedDrive = effDrive;
                v.cachedAsym = asymmetry;
                v.cachedCurve = curve;
                v.cachedUnisonBlend = unisonBlend;

                v.updateModalCoeffs(stiffness, requestedStages, decaySec, damping, keytrack, unisonCents, bendRatio);
            }
            --v.ctrlCounter;

            // Undamped voices receive ONLY other voices' DC-blocked, soft-clipped bridge vibration!
            double sympIn = 0.0;
            if (v.held || v.sustained)
            {
                ++heldNow;
                double otherBridge = 0.0;
                for (int oj = 0; oj < kNumVoices; ++oj)
                    if (oj != vi)
                        otherBridge += prevVoiceBridge[static_cast<std::size_t>(oj)];
                sympIn = std::tanh(fastClamp(otherBridge, 4.0) * 0.75) * sympScale;
            }
            double voiceBridge = 0.0;
            const double voiceSig = v.processSample(sympIn, voiceBridge);
            prevVoiceBridge[static_cast<std::size_t>(vi)] = voiceBridge;

            // Stereo panning + subtle unison stereo spread
            const double spreadW = 0.22 * unisonBlend * ((v.voiceIndex & 1) == 0 ? 1.0 : -1.0);
            const double vL = voiceSig * std::clamp(v.panLeft + spreadW, 0.0, 1.25);
            const double vR = voiceSig * std::clamp(v.panRight - spreadW, 0.0, 1.25);
            directL += vL;
            directR += vR;
            zones[static_cast<std::size_t>(v.zoneIndex)] += voiceBridge;
            nextBridgeBus += voiceBridge;

            const double absSig = std::abs(voiceSig);
            v.energyEnv = std::max(absSig, v.energyEnv * energyEnvDecay);

            if (!v.held && !v.sustained && !v.pendingRetrigger && !v.hammerActive)
            {
                if (absSig < 1.0e-5 && v.energyEnv < 2.0e-5)
                    ++v.silentSamples;
                else
                    v.silentSamples = 0;

                if (v.silentSamples > static_cast<int>(sampleRate * 0.04))
                {
                    v.reset();
                    prevVoiceBridge[static_cast<std::size_t>(vi)] = 0.0;
                }
            }
        }

        activeVoiceCount.store(playing, std::memory_order_relaxed);
        prevHeldCount = heldNow;
        // Mandatory in-loop 1st-order DC blocker + soft-clipper bounding the shared bridge bus
        const double dcCleanBus = bridgeDc.process(nextBridgeBus);
        prevBridgeBus = std::tanh(fastClamp(dcCleanBus, 4.0) * 0.75) * 1.2;

        // Passive 28-mode orthotropic Sitka spruce soundboard + ORTF stereo pickups
        double boardOutL = 0.0;
        double boardOutR = 0.0;
        soundboard.processStereo(zones, directL, directR, boardOutL, boardOutR);

        // Passive 16-string sympathetic harp (blooms when sustain pedal is lifted!)
        double harpL = 0.0;
        double harpR = 0.0;
        harp.process(prevBridgeBus, sustainPedalDown, harpL, harpR);

        const double finalL = outDcL.process(boardOutL + harpL) * masterGain;
        const double finalR = outDcR.process(boardOutR + harpR) * masterGain;

        outL = sanitizeClamp(finalL, kMaxOutputClamp);
        outR = sanitizeClamp(finalR, kMaxOutputClamp);
    }

private:
    int findVoiceForNote(int note) noexcept
    {
        for (int i = 0; i < kNumVoices; ++i)
            if (!voices[static_cast<std::size_t>(i)].active)
                return i;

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
    std::array<DispersionVoice, kNumVoices> voices {};
    SoundboardPlate soundboard;
    SympatheticHarp harp;
    double prevBridgeBus = 0.0;
    std::array<double, kNumVoices> prevVoiceBridge {};
    int prevHeldCount = 0;
    DcBlocker bridgeDc;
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
