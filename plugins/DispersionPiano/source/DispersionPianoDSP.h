#pragma once

// DispersionPianoDSP.h — 100% procedural (zero-sample) coupled concert-grand physical engine.
//
// Core acoustic model vendored from p-schulz/AETHERHAMMER (MIT License, Copyright (c) 2026
// Patrick Schulz — see source/aether/LICENSE-AETHERHAMMER-MIT.txt):
//   - 88-key calibrated concert-grand scale design (8 single, 18 double, 62 triple choruses = 230 strings)
//   - Implicit Stulov nonlinear hysteretic felt hammers solved with string compliance
//   - Coupled two-plane digital waveguide strings (A0-B5) with Thiran fractional delay,
//     one-pole loss/damper, and 2-8 fitted biquad allpass dispersion sections
//   - Coupled two-plane modal strings (C6-C8)
//   - Rear duplex scale coupling
//   - Orthotropic Sitka spruce soundboard plate coupled bidirectionally across 4 bridge zones
//   - Action/keybed knock, hammer back-check, damper friction, and pedal noises
//   - ORTF/AB stereo radiation imaging + subtle calibrated room FDN
//
// Zero-allocation audio thread (opt.workers = 0, single-threaded deterministic execution).
// Mandatory AGENTS.md §7 safety: /fp:fast-safe checks, 8 Hz output DC blocker, [-2.0, 2.0] clamp,
// NO hidden output limiter/compressor/AGC.
//
// Post-core stages use native juce::dsp primitives (StateVariableTPTFilter output DC
// blockers, DelayLine wear drift, SmoothedValue<double> ramps), prepared in prepare()
// and reset in reset(). The vendored core keeps its fitted waveguide/modal coefficients:
// those are calibrated instrument design data, not hand-written generic filters.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>

#include <juce_dsp/juce_dsp.h>

#include "aether/AetherCore.hpp"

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

inline constexpr int kMidiFifoCapacity = 256;
inline constexpr int kScopeFifoCapacity = 1024;

// Canonical parameter constants shared by DSP, Processor, and Editor (23 frozen v1 parameters).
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
    // 1. Exciter ("The Hammer" — Stulov nonlinear hysteretic felt hammer + action noises)
    float hardness      = Defaults::hardnessPct * 0.01f;    // 0..1
    float mass          = Defaults::massPct * 0.01f;        // 0..1
    float scrape        = Defaults::scrapePct * 0.01f;      // 0..1
    float pulsePhase    = Defaults::pulsePhasePct * 0.01f;  // 0..1
    float strikePos     = Defaults::strikePos;              // 0..1

    // 2. Resonator ("The Stiff Wire" — coupled waveguide/modal chorus + spruce soundboard)
    float stiffness     = Defaults::stiffness;              // 0..1
    int   stages        = Defaults::dispersionStages;       // 1..8
    float decaySec      = Defaults::decaySec;               // 0.1..60.0 s
    float damping       = Defaults::dampingPct * 0.01f;     // 0..1
    float keytrackDamp  = Defaults::keytrackDampPct * 0.01f;// -1..1

    // 3. Non-Linear Bridge/Output Saturation (transparent bypass at drive=0, asym=0)
    float drive         = Defaults::drivePct * 0.01f;       // 0..1
    float asymmetry     = Defaults::asymmetryPct * 0.01f;   // -1..1
    float curve         = Defaults::curvePct * 0.01f;       // 0..1 (Soft -> Cubic -> Hard-ish)
    float velDrive      = Defaults::velDrivePct * 0.01f;    // 0..1

    // 4. Micro-Modulation ("The Wear" — Lorenz chaotic drift)
    float wear          = Defaults::wearPct * 0.01f;        // 0..1
    float pitchDrift    = Defaults::pitchDriftPct * 0.01f;  // 0..1
    float dampDrift     = Defaults::dampDriftPct * 0.01f;   // 0..1
    float chaosRateHz   = Defaults::chaosRateHz;            // 0.01..5.0 Hz
    float chaosSpread   = Defaults::chaosSpreadPct * 0.01f; // 0..1

    // 5. Global & Performance
    float velHardness   = Defaults::velHardnessPct * 0.01f; // 0..1
    float unisonCents   = Defaults::unisonDetuneCt;         // 0..50 cents, literal detune-pattern amplitude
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

// Linear double ramps for every audible post-core control (juce::SmoothedValue
// default type); state advances once per sample in processSample().
using LinearSmoother = juce::SmoothedValue<double>;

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

// Output DC blocker: TPT state-variable high-pass with the §7 state sanitisation
// wrapped around it (bounded input, blowup output resets the filter state).
struct DcBlocker
{
    juce::dsp::StateVariableTPTFilter<double> filter;

    void prepare(double sampleRate, double cutoffHz, int maxBlockSize = 512)
    {
        const double fc = std::clamp(cutoffHz, 2.0, std::min(40.0, sampleRate * 0.45));
        filter.prepare({ sampleRate,
                         static_cast<juce::uint32>(std::max(1, maxBlockSize)),
                         1 });
        filter.setType(juce::dsp::StateVariableTPTFilterType::highpass);
        filter.setCutoffFrequency(fc);
        filter.setResonance(0.7071067811865476); // Butterworth Q point (JUCE-documented)
        filter.reset();
    }

    void reset() noexcept
    {
        filter.reset();
    }

    double process(double x) noexcept
    {
        const double safeX = (x >= -8.0 && x <= 8.0) ? x : 0.0;
        double y = filter.processSample(0, safeX);
        if (!(y >= -4.0 && y <= 4.0))
        {
            filter.reset();
            y = 0.0;
        }
        return y;
    }
};

// C^1 bounded waveshaper used for optional drive/asymmetry/curve coloration.
// Satisfies f(0) == 0, |f'(x)| <= 1.0, and |f(x)| <= 0.98 when driven.
// At drive == 0 and asymmetry == 0 it is an exact transparent bypass: the
// saturation is an explicitly requested effect, so it must never limit on its own.
inline double applyLoopSaturation(double x, double drive, double asymmetry, double curve) noexcept
{
    const double s = sanitizeClamp(x, 2.0);
    const double d = safeClamp(drive, 0.0, 1.0, 0.0);
    const double asym = safeClamp(asymmetry, -1.0, 1.0, 0.0);
    const double crv = safeClamp(curve, 0.0, 1.0, 0.0);

    if (d <= 0.0 && asym == 0.0)
        return s;

    const double dCurve = (d <= 0.0) ? 0.0 : std::pow(d, 0.65);
    const double c = 0.96 * std::pow(0.13 / 0.96, dCurve);

    const auto shapeAt = [&](double uu) {
        // Algebraic soft knee u/sqrt(1+u^2): same slope/asymptote class as
        // tanh but a wider cubic term, so the Soft endpoint separates from
        // Hard in the midrange (tanh-vs-hard measured only 0.058 relDiff;
        // threshold scaling measured worse at 0.042 because the endpoints
        // cross in level). |f'| = (1+u^2)^-3/2 <= 1.
        const double ySoft = uu / std::sqrt(1.0 + uu * uu);
        const double yCubic = (uu >= 1.5) ? 1.0 : ((uu <= -1.5) ? -1.0 : (uu - (4.0 / 27.0) * uu * uu * uu));
        // Sharper knee than the old algebraic shape: stays near-linear to
        // |u| ~ 0.7, then bends hard to the asymptote (clearly distinct
        // from Soft/Cubic in the midrange, not only at peaks).
        const double yHard = uu / std::pow(1.0 + std::pow(std::abs(uu), 14.0), 1.0 / 14.0);
        return (crv <= 0.5) ? (ySoft + (crv * 2.0) * (yCubic - ySoft))
                            : (yCubic + ((crv - 0.5) * 2.0) * (yHard - yCubic));
    };

    // Asymmetry as a biased operating point, recentred so f(0) == 0 exactly.
    // A threshold-only skew is inaudible below the knee (the shaper is
    // near-linear there); the bias injects even harmonics at all levels.
    // Still non-expansive: |f'| = |shape'| <= 1, and |f| <= 0.98 by clamp.
    const double bias = asym * c * (0.30 + 0.45 * dCurve);
    const double y = shapeAt((s + bias) / c) * c - shapeAt(bias / c) * c;
    return fastClamp(y, 0.98);
}

// 3D Lorenz chaotic attractor (sigma=10, rho=28, beta=8/3), seeded on butterfly lobe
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

    void seed(int idx, double spread, std::uint32_t counter) noexcept
    {
        const double s = safeClamp(spread, 0.0, 1.0, 0.0);
        // Deterministic hash offsets in [-0.5, 0.5] from (note, strike count),
        // scaled by Spread: at 0 every strike reseeds to the identical
        // attractor entry point (locked drift); at 1 the entry point varies
        // maximally per note/strike. (Previously the counter parity flipped
        // the lobe sign regardless of Spread, swamping the knob.)
        std::uint32_t h = (static_cast<std::uint32_t>(idx + 1) * 2654435761u) ^ (counter * 2246822519u);
        h ^= h >> 13;
        h *= 1274126177u;
        h ^= h >> 16;
        const double u1 = static_cast<double>(h & 0xFFFFu) / 65535.0;
        const double u2 = static_cast<double>((h >> 16) & 0xFFFFu) / 65535.0;
        x = 8.485 + (u1 - 0.5) * 9.0 * s;
        y = 8.485 + (u2 - 0.5) * 9.0 * s;
        z = 27.0 + (((u1 + u2) * 0.5) - 0.5) * 11.0 * s;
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
        if (!(x >= -80.0 && x <= 80.0 && y >= -80.0 && y <= 80.0 && z >= -120.0 && z <= 120.0))
            reset();
    }

    double normX() const noexcept { return std::clamp(x / 18.0, -1.0, 1.0); }
    double normZ() const noexcept { return std::clamp((z - 25.0) / 18.0, -1.0, 1.0); }
};

class DispersionEngine
{
public:
    static constexpr int kChunkSize = 8;

    // Non-real-time: designs the instrument and prepares every juce::dsp object
    // from the host sample rate / block size. Called from prepareToPlay().
    void prepare(double sr, int maxSamplesPerBlock = 512)
    {
        sampleRate = safeSampleRate(sr);
        // Zero-lock, zero-thread real-time execution (opt.workers = 0)
        // Use real calibrated_grand.json fitted to a 74-note grand piano recording!
        if (!core)
            core = std::make_unique<aether::Engine>();

        // A background stiffness redesign may be writing through a CoeffSet
        // slot right now. Abort it cooperatively (checked per key inside
        // designAll), then take designMutex_ so prepare() can safely replace
        // the slots once the worker has left the design. The lock is held
        // until the end of prepare(); rebuildStiffness() takes the same lock,
        // so the two paths can never design into the slots concurrently.
        core->requestDesignAbort();
        std::lock_guard<std::mutex> designLock(designMutex_);
        core->clearDesignAbort();

        aether::InstrumentDesc desc = aether::makeConcertGrand();
        std::string err;
        aether::applyInstrumentOverride(desc, aether::calibratedGrandJson(), &err);
        baseInstrument = desc;
        currentStiffnessBuilt = Defaults::stiffness;
        core->setInstrument(desc);

        const bool lowRate = (sampleRate < 22050.0);
        aether::EngineOptions opt;
        opt.workers = 0;
        opt.subBlock = lowRate ? 1 : kChunkSize;
        opt.modalFromKey = lowRate ? 36 : 64; // A0-B5 waveguide at normal rates; protect Nyquist at 8 kHz
        opt.deferDesign = true;               // skip redundant default design; build calibrated grand ONCE below!
        opt.busMode = lowRate ? 0 : 2;        // residual-corrected sub-block coupling at normal rates
        opt.horizontal = true;                // two-plane polarization (authentic Weinreich double decay)
        opt.sleepEnabled = true;

        core->prepare(sampleRate, kChunkSize, opt);

        // Apply calibrated grand baseline voicing (from instruments/calibrated_grand.json)
        core->setParam(aether::ParamId::VelocityCurve, 0.85f);
        core->setParam(aether::ParamId::MicPreset, 2.0f);       // ORTF
        core->setParam(aether::ParamId::MicDistance, 1.53f);
        core->setParam(aether::ParamId::BoardLevel, 1.01f);
        core->setParam(aether::ParamId::Lid, 2.0f);             // Full open
        core->setParam(aether::ParamId::RoomOn, lowRate ? 0.0f : 1.0f);
        core->setParam(aether::ParamId::RoomSize, 0.20f);
        core->setParam(aether::ParamId::ReverbTime, 0.65f);
        core->setParam(aether::ParamId::StereoWidth, 0.85f);
        core->setParam(aether::ParamId::SympResonance, lowRate ? 0.0f : 1.0f);
        core->setParam(aether::ParamId::Duplex, lowRate ? 0.0f : 0.65f);
        core->setParam(aether::ParamId::OutputGain, -12.5f);    // Honest concert-grand gain staging (6-note fff < 0.80, +6 dB < 1.60!)
        core->setParam(aether::ParamId::Quality, 1.0f);         // Standard calibrated quality
        // Build calibrated grand coefficients ONCE (saves ~50% prepare time!)
        core->updateCoefficients();
        core->process(chunkL.data(), chunkR.data(), kChunkSize, nullptr, 0);

        // Snapshot baseline KeyCoeffs so real-time parameter scaling never drifts or compounds!
        snapshotBaseFromActive();

        // Preallocate subtle Lorenz pitch-drift micro-delays (zero audio-thread alloc!)
        const int driftLen = std::max(64, static_cast<int>(sampleRate * 0.012));
        driftSize = driftLen;
        const juce::dsp::ProcessSpec driftSpec { sampleRate,
                                                 static_cast<juce::uint32>(std::max(1, maxSamplesPerBlock)),
                                                 1 };
        driftDelayL.setMaximumDelayInSamples(driftLen);
        driftDelayR.setMaximumDelayInSamples(driftLen);
        driftDelayL.prepare(driftSpec);
        driftDelayR.prepare(driftSpec);

        outDcL.prepare(sampleRate, 8.0, maxSamplesPerBlock);
        outDcR.prepare(sampleRate, 8.0, maxSamplesPerBlock);

        constexpr double kRampSec = 0.020;
        smoothDrive.reset(sampleRate, kRampSec);
        smoothAsym.reset(sampleRate, kRampSec);
        smoothCurve.reset(sampleRate, kRampSec);
        smoothVelDrive.reset(sampleRate, kRampSec);
        smoothWear.reset(sampleRate, kRampSec);
        smoothPitchDrift.reset(sampleRate, kRampSec);
        smoothDampDrift.reset(sampleRate, kRampSec);
        smoothChaosRate.reset(sampleRate, kRampSec);
        smoothGain.reset(sampleRate, kRampSec);

        // Reset all state cleanly
        reset();
    }

    void reset() noexcept
    {
        if (core)
        {
            core->reset();
            if (haveBaseKeys)
            {
                if (auto* cs = core->activeCoeffSetMutable())
                {
                    cs->keys = baseKeys;
                    if (haveBaseBoard)
                        cs->board = baseBoard;
                }
            }
        }
        chunkL.fill(0.0f);
        chunkR.fill(0.0f);
        chunkPos = kChunkSize;
        pendingEvents.fill({});
        pendingEventCount = 0;
        flushChunkNow = false;

        driftDelayL.reset();
        driftDelayR.reset();
        driftDelaySamples = 0.0;
        driftDelayTarget = 0.0;
        chaos.reset();
        outDcL.reset();
        outDcR.reset();
        heldNoteCount = 0;
        heldNotes.fill(false);
        sustainedNotes.fill(false);
        sustainedNoteCount = 0;
        sustainPedalDown = false;
        sustainPedalAtomic.store(false, std::memory_order_relaxed);
        pitchBendNorm = 0.0;
        lastVelocity = 0.8;
        noteCounter = 0;
        soundingFor.fill(static_cast<std::int16_t>(-1));
        smoothSnapNeeded = true;
        invalidateAppliedCache();
        activeVoiceCount.store(0, std::memory_order_relaxed);
    }

    void snapParameters(const Params& p) noexcept
    {
        smoothDrive.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.drive), 0.0, 1.0, 0.0));
        smoothAsym.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.asymmetry), -1.0, 1.0, 0.0));
        smoothCurve.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.curve), 0.0, 1.0, 0.25));
        smoothVelDrive.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.velDrive), 0.0, 1.0, 0.0));
        smoothWear.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.wear), 0.0, 1.0, 0.08));
        smoothPitchDrift.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.pitchDrift), 0.0, 1.0, 0.25));
        smoothDampDrift.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.dampDrift), 0.0, 1.0, 0.25));
        smoothChaosRate.setCurrentAndTargetValue(safeClamp(static_cast<double>(p.chaosRateHz), 0.01, 5.0, 0.45));
        smoothGain.setCurrentAndTargetValue(dbToLinearExact(static_cast<double>(p.gainDb)));
        smoothSnapNeeded = false;

        // 100% zero-alloc real-time coefficient update ONLY (never rebuild CoeffSet inside snapParameters()!).
        applyRealtimeCoreParams(p, 0.0);
    }

    // Non-RT Euler-Bernoulli wire-stiffness rebuild (coreDiameter scaling +
    // full coefficient redesign through the engine triple buffer). Safe to
    // call from any thread EXCEPT the audio thread: it publishes a new
    // coefficient set that the audio thread adopts (and re-snapshots as its
    // base) at the next chunk. This is the control-thread path in
    // aether::Engine's threading contract; the processor runs it on a
    // dedicated rebuild thread, debounced. Design time is ~0.1-10 s
    // depending on the target stiffness (vendored dispersion fits), so it
    // must never run inline on the audio or message thread.
    void rebuildStiffness(float stiffness)
    {
        if (!core)
            return;
        // Serialized with prepare(): while this lock is held, prepare()
        // either waits for the design to finish or aborts it first via
        // requestDesignAbort() and then waits here (see prepare()).
        std::lock_guard<std::mutex> lock(designMutex_);
        const float targetStiff = static_cast<float>(safeClamp(static_cast<double>(stiffness), 0.0, 1.0, Defaults::stiffness));
        if (std::abs(targetStiff - currentStiffnessBuilt) <= 0.02f)
            return;
        aether::InstrumentDesc desc = baseInstrument;
        // B range spans piano-like (calibrated grand, stiffness 0.14) to
        // bell-like (design doc): stiffness 1.0 multiplies B by ~120x via
        // core diameter (B ~ d^4).
        const double stiffRatio = (targetStiff <= 0.14f)
            ? std::max(0.08, static_cast<double>(targetStiff) / 0.14)
            : std::pow(120.0, (static_cast<double>(targetStiff) - 0.14) / 0.86);
        const double dScale = std::clamp(std::pow(stiffRatio, 0.25), 0.40, 3.6);
        for (int k = 0; k < aether::kNumKeys; ++k)
        {
            auto& ks = desc.keys[static_cast<std::size_t>(k)];
            ks.coreDiameter = std::clamp(ks.coreDiameter * dScale, 0.0002, 0.0045);
        }
        core->setInstrument(desc);
        if (core->updateCoefficients())
            currentStiffnessBuilt = targetStiff;
        // else: aborted by a concurrent prepare(); the built stiffness is
        // unchanged and prepare() resets it to the calibrated default.
    }

    float getCurrentStiffnessBuilt() const noexcept { return currentStiffnessBuilt; }

    // Synchronous stiffness rebuild for offline/test use only: primes one
    // chunk so the new coefficient set swaps in, then re-snapshots the base.
    // Never call while the engine is rendering on another thread.
    void setStiffnessInstrument(float stiffness)
    {
        if (!core)
            return;
        const float builtBefore = currentStiffnessBuilt;
        rebuildStiffness(stiffness);
        if (currentStiffnessBuilt == builtBefore)
            return;
        core->process(chunkL.data(), chunkR.data(), kChunkSize, nullptr, 0);
        snapshotBaseFromActive();
    }

    void setBlockTargets(const Params& p) noexcept
    {
        if (smoothSnapNeeded)
        {
            snapParameters(p);
            return;
        }
        smoothDrive.setTargetValue(safeClamp(static_cast<double>(p.drive), 0.0, 1.0, 0.0));
        smoothAsym.setTargetValue(safeClamp(static_cast<double>(p.asymmetry), -1.0, 1.0, 0.0));
        smoothCurve.setTargetValue(safeClamp(static_cast<double>(p.curve), 0.0, 1.0, 0.25));
        smoothVelDrive.setTargetValue(safeClamp(static_cast<double>(p.velDrive), 0.0, 1.0, 0.0));
        smoothWear.setTargetValue(safeClamp(static_cast<double>(p.wear), 0.0, 1.0, 0.08));
        smoothPitchDrift.setTargetValue(safeClamp(static_cast<double>(p.pitchDrift), 0.0, 1.0, 0.25));
        smoothDampDrift.setTargetValue(safeClamp(static_cast<double>(p.dampDrift), 0.0, 1.0, 0.25));
        smoothChaosRate.setTargetValue(safeClamp(static_cast<double>(p.chaosRateHz), 0.01, 5.0, 0.45));
        smoothGain.setTargetValue(dbToLinearExact(static_cast<double>(p.gainDb)));
    }

    void noteOn(int midiNote, double velocity, const Params& p) noexcept
    {
        if (!core)
            return;
        if (velocity <= 0.0)
        {
            noteOff(midiNote);
            return;
        }
        const int note = std::clamp(midiNote + std::clamp(p.transpose, -12, 12), 21, 108);
        const int keyIdx = note - aether::kFirstMidiNote;
        lastVelocity = safeClamp(velocity, 0.0, 1.0, 0.0);

        // Bind the original note to the sounding (transposed) note so the
        // matching noteOff releases exactly this key, even if the transpose
        // knob moved while the note is held. A retrigger of the same
        // original note at a different transpose releases the old key first.
        const int origNote = std::clamp(midiNote, 0, 127);
        const int prevSounding = soundingFor[static_cast<std::size_t>(origNote)];
        if (prevSounding >= 0 && prevSounding != note)
            releaseSoundingNote(prevSounding);
        soundingFor[static_cast<std::size_t>(origNote)] = static_cast<std::int16_t>(note);

        // Apply zero-alloc hammer/strike/dispersion/loss overrides for this strike!
        applyRealtimeCoreParams(p, 0.0);

        // Real silent key hold when velocity < 0.015 (allows sympathetic string ring!)
        if (lastVelocity < 0.015)
        {
            core->wakeKeySilent(keyIdx);
            return;
        }

        // Seed Lorenz butterfly phase slightly with Chaos Spread
        chaos.seed(note, safeClamp(static_cast<double>(p.chaosSpread), 0.0, 1.0, 0.0), ++noteCounter);

        if (!heldNotes[static_cast<std::size_t>(note)])
        {
            heldNotes[static_cast<std::size_t>(note)] = true;
            ++heldNoteCount;
        }
        if (sustainedNotes[static_cast<std::size_t>(note)])
        {
            sustainedNotes[static_cast<std::size_t>(note)] = false;
            sustainedNoteCount = std::max(0, sustainedNoteCount - 1);
        }
        activeVoiceCount.store(std::min(kNumVoices, heldNoteCount + sustainedNoteCount), std::memory_order_relaxed);

        aether::Event ev;
        ev.frame = 0;
        ev.type = aether::EventType::NoteOn;
        ev.data1 = static_cast<uint8_t>(note);
        ev.data2 = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(lastVelocity * 127.0)), 1, 127));
        enqueueEvent(ev);
        // Trigger immediate sub-block processing on next processSample() so note latency <= 1 sample!
        flushChunkNow = true;
    }

    void noteOff(int midiNote) noexcept
    {
        if (!core)
            return;
        const int origNote = std::clamp(midiNote, 0, 127);
        const int sounding = soundingFor[static_cast<std::size_t>(origNote)];
        if (sounding >= 0)
        {
            soundingFor[static_cast<std::size_t>(origNote)] = -1;
            releaseSoundingNote(sounding);
        }
        else
        {
            // No mapped noteOn (spurious off, or the note was bound before a
            // reset): release the clamped key itself so a pending or ringing
            // note on it can never stick.
            releaseSoundingNote(std::clamp(origNote, 21, 108));
        }
        activeVoiceCount.store(std::min(kNumVoices, heldNoteCount + sustainedNoteCount), std::memory_order_relaxed);
        flushChunkNow = true;
    }

    void setSustainPedal(bool down) noexcept
    {
        if (!core || sustainPedalDown == down)
            return;
        sustainPedalDown = down;
        sustainPedalAtomic.store(down, std::memory_order_relaxed);
        if (!down)
        {
            sustainedNotes.fill(false);
            sustainedNoteCount = 0;
            activeVoiceCount.store(std::min(kNumVoices, heldNoteCount), std::memory_order_relaxed);
        }
        aether::Event ev;
        ev.frame = 0;
        ev.type = aether::EventType::Controller;
        ev.data1 = 64;
        ev.data2 = down ? 127 : 0;
        enqueueEvent(ev);
        flushChunkNow = true;
    }

    void setPitchBend(double normalizedMinus1To1) noexcept
    {
        pitchBendNorm = safeClamp(normalizedMinus1To1, -1.0, 1.0, 0.0);
    }

    // MIDI CC 121 Reset All Controllers: recentre pitch bend and lift the
    // sustain pedal, releasing sustained notes through the normal path.
    void resetAllControllers() noexcept
    {
        pitchBendNorm = 0.0;
        setSustainPedal(false);
    }

    void allNotesOff() noexcept
    {
        if (!core)
            return;
        // Cancel not-yet-rendered note-ons: they must never sound after a
        // panic, and removing them guarantees room for the pedal-up plus
        // 88 note-offs even after a full-keyboard same-timestamp chord.
        int outIdx = 0;
        for (int i = 0; i < pendingEventCount; ++i)
        {
            const auto& ev = pendingEvents[static_cast<std::size_t>(i)];
            if (ev.type == aether::EventType::NoteOn)
                continue;
            pendingEvents[static_cast<std::size_t>(outIdx++)] = ev;
        }
        pendingEventCount = outIdx;

        sustainPedalDown = false;
        sustainPedalAtomic.store(false, std::memory_order_relaxed);
        heldNotes.fill(false);
        heldNoteCount = 0;
        sustainedNotes.fill(false);
        sustainedNoteCount = 0;
        soundingFor.fill(static_cast<std::int16_t>(-1));
        activeVoiceCount.store(0, std::memory_order_relaxed);
        aether::Event p;
        p.frame = 0;
        p.type = aether::EventType::Controller;
        p.data1 = 64;
        p.data2 = 0;
        enqueueEvent(p);
        for (int n = 21; n <= 108; ++n)
        {
            aether::Event ev;
            ev.frame = 0;
            ev.type = aether::EventType::NoteOff;
            ev.data1 = static_cast<uint8_t>(n);
            ev.data2 = 127;
            enqueueEvent(ev);
        }
        flushChunkNow = true;
    }

    void allSoundOff() noexcept
    {
        reset();
    }

    // Designed (stretched-tuning) fundamental of a key from the snapshotted
    // base coefficients. Pitch accuracy is judged against the design
    // tuning, not equal temperament: the rails stretch reaches ~+35 cents
    // at E6 under high stiffness (vendored computeTuning).
    double getDesignedKeyFreq(int midiNote) const noexcept
    {
        if (!haveBaseKeys)
            return 0.0;
        const int keyIdx = std::clamp(midiNote, aether::kFirstMidiNote, aether::kFirstMidiNote + aether::kNumKeys - 1) - aether::kFirstMidiNote;
        return static_cast<double>(baseKeys[static_cast<std::size_t>(keyIdx)].f0[0]);
    }

    int getActiveVoiceCount() const noexcept
    {
        return activeVoiceCount.load(std::memory_order_relaxed);
    }

    bool isSustainPedalDown() const noexcept
    {
        return sustainPedalAtomic.load(std::memory_order_relaxed);
    }

    double getLastContactTimeMs(int midiNote) const noexcept
    {
        if (!core)
            return 0.0;
        return core->lastContactMs(std::clamp(midiNote, 21, 108) - aether::kFirstMidiNote);
    }

    void processSample(const Params& p, double& outL, double& outR) noexcept
    {
        if (!core)
        {
            outL = 0.0;
            outR = 0.0;
            return;
        }

        const double drive      = smoothDrive.getNextValue();
        const double asym       = smoothAsym.getNextValue();
        const double curve      = smoothCurve.getNextValue();
        const double velDrive   = smoothVelDrive.getNextValue();
        const double wear       = smoothWear.getNextValue();
        const double pitchDrift = smoothPitchDrift.getNextValue();
        const double dampDrift  = smoothDampDrift.getNextValue();
        const double chaosRate  = smoothChaosRate.getNextValue();
        const double masterGain = smoothGain.getNextValue();

        // Refill sub-block chunk from real coupled concert-grand core (zero allocations!)
        if (chunkPos >= kChunkSize || flushChunkNow)
        {
            // Step Lorenz chaotic attractor once per chunk (~6 kHz @ 48 kHz)
            double dampMod = 0.0;
            if (wear > 0.0)
            {
                const double dt = std::clamp((chaosRate * 1.80 * static_cast<double>(kChunkSize)) / sampleRate, 0.0, 0.02);
                chaos.step(dt);
                if (dampDrift > 0.0)
                    dampMod = wear * dampDrift * 1.2 * chaos.normZ();
                // Target subtle vibrato delay modulation for authentic aged pinblock pitch drift!
                const double targetDelay = (pitchDrift > 0.0)
                    ? (0.0026 * sampleRate * (1.0 + 1.20 * wear * pitchDrift * chaos.normX()))
                    : 0.0;
                driftDelayTarget = std::clamp(targetDelay, 0.0, static_cast<double>(driftSize - 4));
            }
            else
            {
                driftDelayTarget = 0.0;
            }

            applyRealtimeCoreParams(p, dampMod);
            core->process(chunkL.data(), chunkR.data(), kChunkSize,
                          pendingEventCount > 0 ? pendingEvents.data() : nullptr,
                          pendingEventCount);
            pendingEventCount = 0;
            chunkPos = 0;
            flushChunkNow = false;
        }

        double l = static_cast<double>(chunkL[static_cast<std::size_t>(chunkPos)]);
        double r = static_cast<double>(chunkR[static_cast<std::size_t>(chunkPos)]);
        ++chunkPos;

        // Optional Lorenz chaotic pinblock pitch drift (pure bypass when wear == 0 or pitchDrift == 0).
        // DelayLine's read pointer advances on every pop, so push+pop run every sample
        // and only the readback is selected out when the drift is inactive.
        if (driftSize > 4)
        {
            const bool driftActive = (wear > 0.0 && pitchDrift > 0.0) || driftDelaySamples > 0.5;
            if (driftActive)
                driftDelaySamples += 0.0025 * (driftDelayTarget - driftDelaySamples);

            driftDelayL.pushSample(0, l);
            driftDelayR.pushSample(0, r);
            const double readDelay = std::clamp(driftDelaySamples, 1.0, static_cast<double>(driftSize - 2));
            const double dl = driftDelayL.popSample(0, readDelay);
            const double dr = driftDelayR.popSample(0, readDelay);
            if (driftActive)
            {
                l = dl;
                r = dr;
            }
        }

        // Optional nonlinear bridge/wire saturation (exact transparent bypass at drive=0, asym=0, velDrive=0)
        double effDrive = drive;
        if (velDrive > 0.0)
        {
            const double velBoost = velDrive * (0.35 * lastVelocity + 0.55 * lastVelocity * lastVelocity);
            effDrive = std::clamp(drive + (1.0 - drive) * velBoost, 0.0, 1.0);
        }
        if (effDrive > 0.0 || asym != 0.0)
        {
            l = applyLoopSaturation(l, effDrive, asym, curve) * (1.0 + 0.60 * effDrive);
            r = applyLoopSaturation(r, effDrive, asym, curve) * (1.0 + 0.60 * effDrive);
        }

        // Mandatory 8 Hz output DC blocker + user Gain + [-2.0, 2.0] hard safety clamp (NO hidden limiter!)
        l = outDcL.process(l) * masterGain;
        r = outDcR.process(r) * masterGain;
        outL = sanitizeClamp(l, kMaxOutputClamp);
        outR = sanitizeClamp(r, kMaxOutputClamp);
    }

private:
    void enqueueEvent(const aether::Event& ev) noexcept
    {
        if (pendingEventCount >= static_cast<int>(pendingEvents.size()))
        {
            // Queue full (pathological same-timestamp burst): note-offs and
            // controllers must never be dropped or notes stick forever, so
            // evict the oldest pending note-on instead. A dropped note-on
            // is a missing strike; a dropped note-off is a stuck drone.
            if (ev.type == aether::EventType::NoteOn)
                return;
            int victim = -1;
            for (int i = 0; i < pendingEventCount; ++i)
            {
                if (pendingEvents[static_cast<std::size_t>(i)].type == aether::EventType::NoteOn)
                {
                    victim = i;
                    break;
                }
            }
            if (victim < 0)
                return;
            for (int i = victim + 1; i < pendingEventCount; ++i)
                pendingEvents[static_cast<std::size_t>(i - 1)] = pendingEvents[static_cast<std::size_t>(i)];
            --pendingEventCount;
        }
        pendingEvents[static_cast<std::size_t>(pendingEventCount++)] = ev;
    }

    // Releases exactly one sounding key: cancels its unconsumed pending
    // NoteOn (same-sample on->off), updates held/sustained bookkeeping, and
    // queues the engine NoteOff.
    void releaseSoundingNote(int sounding) noexcept
    {
        int outIdx = 0;
        for (int i = 0; i < pendingEventCount; ++i)
        {
            const auto& ev = pendingEvents[static_cast<std::size_t>(i)];
            if (ev.type == aether::EventType::NoteOn && ev.data1 == static_cast<uint8_t>(sounding))
                continue;
            pendingEvents[static_cast<std::size_t>(outIdx++)] = ev;
        }
        pendingEventCount = outIdx;

        if (heldNotes[static_cast<std::size_t>(sounding)])
        {
            heldNotes[static_cast<std::size_t>(sounding)] = false;
            heldNoteCount = std::max(0, heldNoteCount - 1);
            if (sustainPedalDown && !sustainedNotes[static_cast<std::size_t>(sounding)])
            {
                sustainedNotes[static_cast<std::size_t>(sounding)] = true;
                ++sustainedNoteCount;
            }
        }
        aether::Event ev;
        ev.frame = 0;
        ev.type = aether::EventType::NoteOff;
        ev.data1 = static_cast<uint8_t>(sounding);
        ev.data2 = 64;
        enqueueEvent(ev);
    }

    // Adopt the currently active coefficient set as the adapter base (after
    // prepare, a synchronous test rebuild, or the automatic swap following
    // a background stiffness rebuild) and force a full re-apply.
    void snapshotBaseFromActive() noexcept
    {
        auto* cs = core ? core->activeCoeffSetMutable() : nullptr;
        if (!cs)
            return;
        // Only a fresh engine design generation may become the new base.
        // The adapter retunes the active set in place (stages/strike/unison/
        // bend); snapshotting that state would compound retunes into the
        // baseline. Same generation == same design == base already correct.
        if (haveBaseKeys && cs->generation == baseGeneration)
            return;
        baseKeys = cs->keys;
        baseBoard = cs->board;
        haveBaseBoard = true;
        haveBaseKeys = true;
        baseGeneration = cs->generation;
        invalidateAppliedCache();
    }

    void invalidateAppliedCache() noexcept
    {
        lastAppliedHardness = -1.0f;
        lastAppliedMass = -1.0f;
        lastAppliedPulse = -1.0f;
        lastAppliedStrike = -1.0f;
        lastAppliedStages = -1;
        lastAppliedDecay = -1.0f;
        lastAppliedDamping = -1.0f;
        lastAppliedKeytrack = -2.0f;
        lastAppliedStiffness = -1.0f;
        lastAppliedUnison = -1.0f;
        lastRetuneStages = -1;
        lastRetuneStrikePos = -1.0f;
        lastRetuneUnisonCents = -1.0f;
        lastRetuneBendRatio = -1.0;
    }

    // Same bisection as aether Design.inc solveThiranA (not exported):
    // finds A = (1-d)/(1+d) whose allpass phase delay at w is targetDelay.
    static double solveThiranAClone(double targetDelay, double w) noexcept
    {
        double lo = 0.3, hi = 1.7;
        for (int it = 0; it < 60; ++it)
        {
            const double d = 0.5 * (lo + hi);
            const double A = (1 - d) / (1 + d);
            if (aether::phaseDelayAllpass1(A, w) < targetDelay)
                lo = d;
            else
                hi = d;
        }
        const double d = 0.5 * (lo + hi);
        return (1 - d) / (1 + d);
    }

    // Pitch-bend range: normalised +-1 = +-2 semitones [DESIGN].
    double bendRatioNow() const noexcept
    {
        const double semis = std::clamp(pitchBendNorm, -1.0, 1.0) * 2.0;
        return std::pow(2.0, semis / 12.0);
    }

    // Real-time retune of the waveguide range (A0-B5) for Stages / Strike /
    // Unison / pitch-bend: rebuilds dispersion sections (subset or split of
    // the fitted cascade), loop integer delays and Thiran coefficients with
    // exact phase-delay compensation at each string's fundamental, and the
    // hammer tap pair. Allpass sections stay magnitude-1 for any (r, theta)
    // with r < 1, so retuning cannot add loop energy; loop loss/gain
    // coefficients are untouched here. Modal keys (C6-C8) keep their
    // designed coefficients (no bend/stages/strike/unison retune).
    void retuneWaveguide(const Params& p) noexcept
    {
        auto* cs = core ? core->activeCoeffSetMutable() : nullptr;
        if (!cs)
            return;

        const int stagesTarget = std::clamp(p.stages, 1, kMaxDispersionStages);
        const float strike = static_cast<float>(safeClamp(static_cast<double>(p.strikePos), 0.0, 1.0, Defaults::strikePos));
        const float unisonScale = static_cast<float>(safeClamp(static_cast<double>(p.unisonCents), 0.0, 50.0, Defaults::unisonDetuneCt)) / 0.6f;
        const double bendRatio = bendRatioNow();

        // Horizontal-plane pitch ratio per key (fh = fi * rho), recovered by
        // inverting the design identity on the base coefficients:
        //   sr/fh = Nh + pd1(thiranAH, wh) + Pd_base(wh)
        // with Pd_base over the full fitted cascade (string 0; the ratio is
        // a per-key constant shared by the chorus). Cached per generation.
        // The sr/f term dominates g(rho), so g is strictly decreasing and
        // scan+bisect is robust.
        if (cs->generation != hRhoGeneration)
        {
            for (int k = 0; k < aether::kNumKeys; ++k)
            {
                const auto& b = baseKeys[static_cast<std::size_t>(k)];
                double rho = 1.0;
                if (b.model == aether::StringModel::Waveguide && b.f0[0] > 1.0)
                {
                    const int fitM = std::clamp(b.dispM, 0, aether::kMaxDispSections);
                    double rB[aether::kMaxDispSections] {};
                    double thB[aether::kMaxDispSections] {};
                    for (int j = 0; j < fitM; ++j)
                    {
                        rB[j] = std::sqrt(std::max(0.0, static_cast<double>(b.dispA2[j])));
                        if (rB[j] > 1.0e-6)
                            thB[j] = std::acos(std::clamp(static_cast<double>(-b.dispA1[j]) / (2.0 * rB[j]), -1.0, 1.0));
                    }
                    const auto g = [&](double f) {
                        const double w = kTwoPi * f / sampleRate;
                        double pd = aether::phaseDelayOnePole(static_cast<double>(b.wg[0].lossA1), w)
                            + aether::phaseDelayAllpass1(static_cast<double>(b.wgH[0].thiranA), w);
                        for (int j = 0; j < fitM; ++j)
                            pd += aether::phaseDelayAllpass2(rB[j], thB[j], w);
                        return sampleRate / f - (static_cast<double>(b.wgH[0].N) + pd);
                    };
                    const double f0v = static_cast<double>(b.f0[0]);
                    double prevRho = 0.9, prevG = g(f0v * prevRho);
                    for (double cand = 0.905; cand <= 1.111; cand += 0.005)
                    {
                        const double gv = g(f0v * cand);
                        if ((prevG > 0.0 && gv <= 0.0) || (prevG <= 0.0 && gv > 0.0))
                        {
                            double lo = prevRho, hi = cand;
                            for (int it = 0; it < 50; ++it)
                            {
                                const double mid = 0.5 * (lo + hi);
                                if (g(f0v * mid) > 0.0) lo = mid; else hi = mid;
                            }
                            rho = 0.5 * (lo + hi);
                            break;
                        }
                        prevRho = cand; prevG = gv;
                    }
                }
                hRhoCache[static_cast<std::size_t>(k)] = rho;
            }
            hRhoGeneration = cs->generation;
        }

        for (int k = 0; k < aether::kNumKeys; ++k)
        {
            const auto& b = baseKeys[static_cast<std::size_t>(k)];
            if (b.model != aether::StringModel::Waveguide)
                continue;
            auto& dst = cs->keys[static_cast<std::size_t>(k)];
            const int ns = std::clamp(dst.numStrings, 1, aether::kMaxStringsPerKey);
            const int cap = aether::waveguideCapacity(sampleRate, k);
            if (cap <= 8)
                continue;

            // Chorus centre pitch = geometric mean of the designed string
            // frequencies (the design recentres detune to zero mean).
            double logSum = 0.0;
            for (int i = 0; i < ns; ++i)
                logSum += std::log2(std::max(1.0, static_cast<double>(b.f0[i])));
            const double fKey = std::pow(2.0, logSum / static_cast<double>(ns));
            const double wKey = kTwoPi * fKey / sampleRate;

            // Dispersion sections: subset of the fitted cascade when fewer
            // stages are requested; when more are requested, split the
            // strongest fitted sections into pairs (theta/2) whose radius
            // is solved so the pair preserves the original section's phase
            // delay at the key fundamental. (Splitting at equal radius
            // would roughly double the filter delay of near-DC sections -
            // the fitted cascade carries hundreds of samples of delay in
            // the bass - leaving no feasible integer loop delay.)
            const int fitM = std::clamp(b.dispM, 0, aether::kMaxDispSections);
            double rBase[aether::kMaxDispSections] {};
            double thBase[aether::kMaxDispSections] {};
            double dBase[aether::kMaxDispSections] {};
            for (int j = 0; j < fitM; ++j)
            {
                rBase[j] = std::sqrt(std::max(0.0, static_cast<double>(b.dispA2[j])));
                if (rBase[j] > 1.0e-6)
                    thBase[j] = std::acos(std::clamp(static_cast<double>(-b.dispA1[j]) / (2.0 * rBase[j]), -1.0, 1.0));
                dBase[j] = aether::phaseDelayAllpass2(rBase[j], thBase[j], wKey);
            }

            double rSec[aether::kMaxDispSections] {};
            double thSec[aether::kMaxDispSections] {};
            int secCount = 0;
            if (fitM > 0)
            {
                const int want = std::min(stagesTarget, fitM * 2);
                int nSplit = std::max(0, want - fitM);
                // Rank fitted sections by phase-delay contribution at the
                // fundamental; split the strongest ones first.
                int order[aether::kMaxDispSections] {};
                for (int j = 0; j < fitM; ++j)
                    order[j] = j;
                for (int a = 0; a < fitM; ++a)
                    for (int c = a + 1; c < fitM; ++c)
                        if (dBase[order[c]] > dBase[order[a]])
                            std::swap(order[a], order[c]);
                bool doSplit[aether::kMaxDispSections] {};
                for (int j = 0; j < nSplit; ++j)
                    doSplit[order[j]] = true;

                for (int j = 0; j < fitM && secCount < aether::kMaxDispSections; ++j)
                {
                    if (doSplit[j])
                    {
                        // Solve radius rs: 2*pd2(rs, th/2, wKey) == pd2(r, th, wKey).
                        const double target = dBase[j];
                        const double thHalf = thBase[j] * 0.5;
                        double rs = 0.0;
                        if (2.0 * aether::phaseDelayAllpass2(0.0, thHalf, wKey) < target)
                        {
                            double lo = 0.0, hi = 0.999;
                            for (int it = 0; it < 50; ++it)
                            {
                                const double mid = 0.5 * (lo + hi);
                                if (2.0 * aether::phaseDelayAllpass2(mid, thHalf, wKey) < target)
                                    lo = mid;
                                else
                                    hi = mid;
                            }
                            rs = 0.5 * (lo + hi);
                        }
                        if (secCount < aether::kMaxDispSections)
                        {
                            rSec[secCount] = rs; thSec[secCount] = thHalf; ++secCount;
                        }
                        if (secCount < aether::kMaxDispSections)
                        {
                            rSec[secCount] = rs; thSec[secCount] = thHalf; ++secCount;
                        }
                    }
                    else if (j < want)
                    {
                        rSec[secCount] = rBase[j]; thSec[secCount] = thBase[j]; ++secCount;
                    }
                }
            }
            dst.dispM = secCount;
            for (int j = 0; j < aether::kMaxDispSections; ++j)
            {
                if (j < secCount)
                {
                    dst.dispA1[j] = static_cast<float>(-2.0 * rSec[j] * std::cos(thSec[j]));
                    dst.dispA2[j] = static_cast<float>(rSec[j] * rSec[j]);
                }
                else
                {
                    dst.dispA1[j] = 0.0f;
                    dst.dispA2[j] = 0.0f;
                }
            }

            const auto filterPd = [&](double lossA1, double w) {
                double pd = aether::phaseDelayOnePole(lossA1, w);
                for (int j = 0; j < secCount; ++j)
                    pd += aether::phaseDelayAllpass2(rSec[j], thSec[j], w);
                return pd;
            };

            int nMin = cap;
            const double hRhoKey = hRhoCache[static_cast<std::size_t>(k)];
            for (int i = 0; i < ns; ++i)
            {
                const double fiBase = std::max(1.0e-6, static_cast<double>(b.f0[i]));
                const double detCents = 1200.0 * std::log2(fiBase / fKey);
                const double fi = fKey * std::pow(2.0, detCents * static_cast<double>(unisonScale) / 1200.0) * bendRatio;
                const double lossA1 = static_cast<double>(dst.wg[i].lossA1);

                const double w = kTwoPi * fi / sampleRate;
                const double R = sampleRate / fi - filterPd(lossA1, w);
                int N = std::clamp(static_cast<int>(std::floor(R - 0.5)), 4, cap - 1);
                dst.wg[i].N = N;
                dst.wg[i].thiranA = static_cast<float>(solveThiranAClone(R - static_cast<double>(N), w));
                nMin = std::min(nMin, N);

                // Horizontal plane: designed at fh = fiBase * hRhoKey
                // (hRhoKey recovered exactly above); scale by the same
                // unison/bend ratio as the vertical plane.
                const double fh = fi * hRhoKey;
                const double wh = kTwoPi * fh / sampleRate;
                const double Rh = sampleRate / fh - filterPd(lossA1, wh);
                int Nh = std::clamp(static_cast<int>(std::floor(Rh - 0.5)), 4, cap - 1);
                dst.wgH[i].N = Nh;
                dst.wgH[i].thiranA = static_cast<float>(solveThiranAClone(Rh - static_cast<double>(Nh), wh));
                nMin = std::min(nMin, Nh);
            }

            // Hammer tap pair (D2 spacing centred on the loop): strikePos
            // 0.22 reproduces the calibrated spacing exactly, 1.0 gives
            // D2 = period/2 (even-harmonic comb null), 0 = minimum spacing.
            const double d2Base = static_cast<double>(std::max(2, b.tapFar - b.tapNear));
            const double period = sampleRate / std::max(1.0, fKey * bendRatio);
            double d2 = 0.0;
            if (strike <= 0.22f)
                d2 = d2Base * (static_cast<double>(strike) / 0.22);
            else
                d2 = d2Base + (0.5 * period - d2Base) * ((static_cast<double>(strike) - 0.22) / 0.78);
            const int d2i = std::clamp(static_cast<int>(std::round(d2)), 2, std::max(2, nMin - 2));
            dst.tapNear = std::max(1, nMin / 2 - d2i / 2);
            dst.tapFar = std::min(dst.tapNear + d2i, nMin - 1);
        }
    }

    // Applies DispersionPiano's frozen real-time knobs DIRECTLY onto AETHERHAMMER's real physics
    // coefficients relative to the snapshotted calibrated_grand baseline (zero heap allocations!).
    void applyRealtimeCoreParams(const Params& p, double dampChaosMod) noexcept
    {
        if (!core || !haveBaseKeys)
            return;

        // Adopt a background-rebuilt coefficient set (stiffness thread) as
        // the new adapter base once the engine has swapped it in.
        if (auto* cs0 = core->activeCoeffSetMutable(); cs0 && cs0->generation != 0 && cs0->generation != baseGeneration)
            snapshotBaseFromActive();

        // Action noise suite directly controlled by Noise / Scrape (0 -> exact 0.0 silence!)
        // The core's unity noise gains sit ~35 dB under a forte strike, so a
        // linear 0..1 map is inaudible across most of the knob. Lift through
        // a fixed-start curve: the 12% default is (near-)unchanged, 100%
        // reaches a clearly mechanical level (core range now 0..4).
        const float scr = static_cast<float>(safeClamp(static_cast<double>(p.scrape), 0.0, 1.0, 0.12));
        const float scrGain = scr * (1.0f + 3.0f * scr * scr);
        core->setParam(aether::ParamId::NoiseKey, scrGain);
        core->setParam(aether::ParamId::NoiseHammer, scrGain);
        core->setParam(aether::ParamId::NoiseDamper, scrGain);
        core->setParam(aether::ParamId::NoisePedal, scrGain);

        // Velocity -> Hardness directly controls Stulov hammer velocity curve (0.3 .. 2.2)
        const float vh = static_cast<float>(safeClamp(static_cast<double>(p.velHardness), 0.0, 1.0, 0.65));
        core->setParam(aether::ParamId::VelocityCurve, 0.45f + 1.15f * vh);

        // Check if any KeyCoeffs need refreshing
        const float hard = static_cast<float>(safeClamp(static_cast<double>(p.hardness), 0.0, 1.0, 0.5));
        const float mass = static_cast<float>(safeClamp(static_cast<double>(p.mass), 0.0, 1.0, 0.5));
        const float pulse = static_cast<float>(safeClamp(static_cast<double>(p.pulsePhase), 0.0, 1.0, 0.3));
        const float strike = static_cast<float>(safeClamp(static_cast<double>(p.strikePos), 0.0, 1.0, 0.22));
        const int stg = std::clamp(p.stages, 1, kMaxDispersionStages);
        const float dec = static_cast<float>(safeClamp(static_cast<double>(p.decaySec), 0.1, 60.0, 4.5));
        const float dmp = static_cast<float>(safeClamp(static_cast<double>(p.damping) + dampChaosMod, 0.0, 1.0, 0.3));
        const float kt = static_cast<float>(safeClamp(static_cast<double>(p.keytrackDamp), -1.0, 1.0, 0.25));
        const float stiff = static_cast<float>(safeClamp(static_cast<double>(p.stiffness), 0.0, 1.0, 0.14));
        const float uni = static_cast<float>(safeClamp(static_cast<double>(p.unisonCents), 0.0, 50.0, 1.6));

        const bool coeffHit = (hard == lastAppliedHardness && mass == lastAppliedMass && pulse == lastAppliedPulse &&
            strike == lastAppliedStrike && stg == lastAppliedStages && dec == lastAppliedDecay &&
            dmp == lastAppliedDamping && kt == lastAppliedKeytrack && stiff == lastAppliedStiffness &&
            uni == lastAppliedUnison);
        const double bendRatio = bendRatioNow();
        const bool retuneHit = (stg == lastRetuneStages && strike == lastRetuneStrikePos &&
            uni == lastRetuneUnisonCents && std::abs(bendRatio - lastRetuneBendRatio) <= 1.0e-4);
        if (coeffHit && retuneHit)
            return;

        auto* cs = core->activeCoeffSetMutable();
        if (!cs)
            return;

        // Real physical multipliers centered EXACTLY at 1.0x on defaults (0.50, 0.50, 0.30, 0.22, stages=4, decay=4.5, damp=0.30)
        // Hardness: stiffer felt -> higher F0 (0.08x .. 25x) and slightly lower exponent -> strictly shorter contact & brighter attack!
        const double stiffMult = (hard == Defaults::hardnessPct * 0.01f) ? 1.0
            : std::pow(25.0, (static_cast<double>(hard) - 0.50) * 2.0);   // 0.04x .. 25x
        const double massMult  = (mass == Defaults::massPct * 0.01f) ? 1.0
            : std::pow(2.6, (static_cast<double>(mass) - 0.50) * 2.0);    // 0.38x .. 2.6x
        const double tauMult   = (pulse == Defaults::pulsePhasePct * 0.01f) ? 1.0
            : std::pow(4.0, (static_cast<double>(pulse) - 0.30) * 1.43);  // 0.55x .. 4.0x
        const double expBias   = (hard == Defaults::hardnessPct * 0.01f) ? 0.0
            : (0.50 - static_cast<double>(hard)) * 0.25;                  // slightly lower p for harder felt
        // Decay multiplier centered EXACTLY at 1.0x on default 4.5 s (dramatic range 0.1 s .. 60 s)
        const double decayMult = std::clamp(static_cast<double>(dec) / 4.5, 0.02, 20.0);
        // Damping centered EXACTLY at 0.0 on default 0.30
        const double dampDelta = static_cast<double>(dmp) - 0.30;
        const bool isDefaultHammer = (stiffMult == 1.0 && massMult == 1.0 && tauMult == 1.0 && expBias == 0.0);
        const bool isDefaultLoss   = (std::abs(dec - Defaults::decaySec) < 1.0e-4f &&
                                      std::abs(dmp - Defaults::dampingPct * 0.01f) < 1.0e-4f &&
                                      std::abs(kt - Defaults::keytrackDampPct * 0.01f) < 1.0e-4f);
        // Coupled resonators (soundboard modes, rear duplex segments) ring
        // on their own poles and are continuously re-excited by the string,
        // so at long Decay settings they become the audible floor: scaling
        // only the string loop measured 6.2 dB of drop at Decay=60 s vs
        // 14.0 dB default (effective T60 only ~2.3x). Scale their pole
        // radii with the same global loss law (no keytrack tilt: the board
        // is shared). Radius^effLoss preserves pole angles, stays < 1.
        const double coupledLossMult = std::clamp((1.0 + 3.0 * dampDelta) / decayMult, 0.20, 6.0);
        // Soundboard poles follow Decay only (not the string-damping law):
        // the board is a shared resonator, and scaling it by the full
        // damping law at Damping=5% left its near-fundamental modes ringing
        // through the stiffness-partials measurement window. Clamp keeps
        // board T60 within x4..x1/3 so damper release still silences it.
        const double boardLossMult = std::clamp(1.0 / decayMult, 0.18, 3.0);

        for (int k = 0; k < aether::kNumKeys; ++k)
        {
            const auto& b = baseKeys[static_cast<std::size_t>(k)];
            auto& dst = cs->keys[static_cast<std::size_t>(k)];
            const double kNorm = static_cast<double>(k) / 87.0;

            // 1. Real Stulov felt hammer physics (EXACT Design.inc piecewise-linear exponential integrator)
            if (isDefaultHammer)
            {
                dst.hammer = b.hammer;
            }
            else
            {
                dst.hammer.mass = std::clamp(b.hammer.mass * massMult, 0.001, 0.060);
                dst.hammer.F0   = std::clamp(b.hammer.F0 * stiffMult, 1.0e5, 1.0e14);
                dst.hammer.p    = std::clamp(b.hammer.p + expBias, 1.4, 4.2);
                const double newTau = std::clamp(b.hammer.tau * tauMult, 1.0e-7, 0.005);
                dst.hammer.tau = newTau;
                const double dt = 1.0 / sampleRate;
                const double a = std::exp(-dt / newTau);
                const double c1 = newTau * (1.0 - a);
                const double c2 = (newTau * newTau * (1.0 - a) - newTau * dt * a) / dt;
                dst.hammer.a = a;
                dst.hammer.cCur = c1 - c2;
                dst.hammer.cPrev = c2;
            }

            // 1b. Rear duplex segment poles follow the coupled-resonator
            //     loss law (design: a1 = 2 r cos(th), a2 = -r^2).
            if (isDefaultLoss)
            {
                dst.duplex = b.duplex;
            }
            else
            {
                dst.duplex = b.duplex;
                for (int j = 0; j < dst.duplex.numModes; ++j)
                {
                    const double rBase = std::sqrt(std::max(0.0, -static_cast<double>(b.duplex.a2[j])));
                    if (rBase > 1e-9 && rBase < 1.0)
                    {
                        const double rNew = std::clamp(std::pow(rBase, coupledLossMult), 0.0, 0.999999);
                        const double ratio = rNew / rBase;
                        dst.duplex.a1[j] = static_cast<float>(static_cast<double>(b.duplex.a1[j]) * ratio);
                        dst.duplex.a2[j] = static_cast<float>(-rNew * rNew);
                    }
                }
            }

            // 2. UNCONDITIONALLY PASSIVE one-pole loss (waveguide model).
            //    Strike taps and dispersion sections are owned by
            //    retuneWaveguide() below, not here.
            if (dst.model == aether::StringModel::Waveguide && b.wg[0].N > 4)
            {
                if (isDefaultLoss)
                {
                    for (int s = 0; s < dst.numStrings; ++s)
                    {
                        dst.wg[s].lossB0 = b.wg[s].lossB0;
                        dst.wg[s].lossA1 = b.wg[s].lossA1;
                        dst.wgH[s].lossB0 = b.wgH[s].lossB0;
                        dst.wgH[s].lossA1 = b.wgH[s].lossA1;
                    }
                    dst.yR = b.yR;
                    dst.hYR = b.hYR;
                    dst.hDH = b.hDH;
                }
                else
                {
                    // Per-period loop gain = loss filter x bridge reflection
                    // 1/(1+yR*sumZ) (x damper, separate). At low/mid keys the
                    // bridge share dominates the loss budget, so scaling only
                    // the filter saturates the long-decay/short-damping ends
                    // (measured: decay 60 s == default). Scale BOTH: the
                    // filter via the exact passivity invariant below, and the
                    // bridge admittance yR so the product hits the requested
                    // total loss. Both factors stay < 1 -> loop stays passive.
                    const double ktTiltN = static_cast<double>(kt) * (kNorm - 0.5); // -0.5..0.5
                    const double dampFactor = 1.0 + 3.0 * dampDelta;
                    const double totalMult = std::clamp(dampFactor * (1.0 + 1.7 * ktTiltN) / decayMult, 0.025, 24.0);
                    const double dcLossMult = std::clamp(totalMult, 0.03, 20.0);
                    const double hfLossMult = std::clamp(std::pow(totalMult, 0.8) * (1.0 + 0.35 * std::abs(dampDelta)), 0.03, 20.0);
                    float newB0_0 = 0.0f;
                    float newA1_0 = 0.0f;
                    for (int s = 0; s < dst.numStrings; ++s)
                    {
                        // Exact one-pole H(z) = b0 / (1 + a1 z^-1) passivity invariant:
                        //   g0  = b0 / (1 + a1)   in (0, 1)
                        //   gPi = b0 / (1 - a1)   in (0, 1)
                        // Strictly guarantees |H(e^jw)| <= max(g0, gPi) < 1.0 for ALL w and ALL knob extremes!
                        const double b0Base = static_cast<double>(b.wg[s].lossB0);
                        const double a1Base = static_cast<double>(b.wg[s].lossA1);
                        const double g0Base  = std::clamp(b0Base / std::max(1.0e-4, 1.0 + a1Base), 0.5, 0.999999);
                        const double gPiBase = std::clamp(b0Base / std::max(1.0e-4, 1.0 - a1Base), 0.2, 0.999999);
                        const double loss0   = std::max(1.0e-7, 1.0 - g0Base);
                        const double lossPi  = std::max(1.0e-7, 1.0 - gPiBase);
                        const double g0New   = 1.0 - std::clamp(loss0 * dcLossMult, 1.0e-6, 0.30);
                        const double gPiNew  = 1.0 - std::clamp(lossPi * hfLossMult, 1.0e-6, 0.55);
                        const double denom   = std::max(1.0e-4, g0New + gPiNew);
                        const double a1New   = std::clamp((gPiNew - g0New) / denom, -0.92, 0.92);
                        const double b0Raw   = (2.0 * g0New * gPiNew) / denom;
                        const double b0Max   = 0.999995 * std::min(1.0 + a1New, 1.0 - a1New);
                        const float  b0F     = static_cast<float>(std::clamp(b0Raw, 0.0, b0Max));
                        const float  a1F     = static_cast<float>(a1New);
                        dst.wg[s].lossB0 = b0F;
                        dst.wg[s].lossA1 = a1F;
                        dst.wgH[s].lossB0 = b0F;
                        dst.wgH[s].lossA1 = a1F;
                        if (s == 0)
                        {
                            newB0_0 = b0F;
                            newA1_0 = a1F;
                        }
                    }
                    // Bridge reflection targeting at the key fundamental
                    // (string 0 represents the shared junction gain split).
                    const double sumZ = static_cast<double>(b.sumZ);
                    const double yRBase = static_cast<double>(b.yR);
                    if (sumZ > 1e-9 && yRBase > 0.0)
                    {
                        const double w0 = kTwoPi * static_cast<double>(b.f0[0]) / sampleRate;
                        const double cosW = std::cos(w0);
                        const auto filtMag = [](double b0v, double a1v, double cw) {
                            const double den = 1.0 + a1v * a1v + 2.0 * a1v * cw;
                            return (den > 1e-12) ? std::abs(b0v) / std::sqrt(den) : 1.0;
                        };
                        const double gfBase = filtMag(static_cast<double>(b.wg[0].lossB0), static_cast<double>(b.wg[0].lossA1), cosW);
                        const double gfNew  = filtMag(static_cast<double>(newB0_0), static_cast<double>(newA1_0), cosW);
                        const double denomBase = 1.0 / (1.0 + yRBase * sumZ);
                        const double gTotBase  = std::clamp(gfBase * denomBase, 1e-6, 0.99999);
                        const double gTotNew   = std::clamp(1.0 - (1.0 - gTotBase) * totalMult, 0.05, 0.99998);
                        const double denomNew  = std::clamp(gfNew > 1e-9 ? gTotNew / gfNew : denomBase, 0.02, 0.99998);
                        const double yRNew     = (1.0 / denomNew - 1.0) / sumZ;
                        dst.yR = static_cast<float>(std::max(0.0, yRNew));
                        if (b.hYR > 0.0f)
                        {
                            dst.hYR = b.hYR * static_cast<float>(dst.yR / yRBase);
                            dst.hDH = static_cast<float>(1.0 / (1.0 + static_cast<double>(dst.hYR) * sumZ));
                        }
                    }
                }
            }
            else if (dst.model == aether::StringModel::Modal)
            {
                if (isDefaultLoss)
                {
                    for (int s = 0; s < dst.numStrings; ++s)
                        dst.modal[s].r = b.modal[s].r;
                }
                else
                {
                    const double ktTiltN = static_cast<double>(kt) * (kNorm - 0.5);
                    const double effLossMult = std::clamp((1.0 + 3.0 * dampDelta) * (1.0 + 1.4 * ktTiltN) / decayMult, 0.04, 12.0);
                    for (int s = 0; s < dst.numStrings; ++s)
                    {
                        for (int m = 0; m < dst.modal[s].numModes; ++m)
                        {
                            const double rBase = static_cast<double>(b.modal[s].r[static_cast<std::size_t>(m)]);
                            const double rNew = std::clamp(std::pow(std::max(1.0e-6, rBase), effLossMult), 0.0, 0.99995);
                            dst.modal[s].r[static_cast<std::size_t>(m)] = static_cast<float>(rNew);
                        }
                    }
                }
            }
        }

        // 3. Soundboard modal poles follow the coupled-resonator loss law
        //    (characteristic lambda^2 + a1 lambda + a2; complex pairs have
        //    radius sqrt(a2), scaled here with angle preserved).
        if (haveBaseBoard)
        {
            if (isDefaultLoss)
            {
                cs->board = baseBoard;
            }
            else
            {
                cs->board = baseBoard;
                const int nModes = std::min(cs->board.numModes, aether::kMaxBoardModes);
                for (int mIdx = 0; mIdx < nModes; ++mIdx)
                {
                    const double a1B = static_cast<double>(baseBoard.a1[static_cast<std::size_t>(mIdx)]);
                    const double a2B = static_cast<double>(baseBoard.a2[static_cast<std::size_t>(mIdx)]);
                    if (a2B > 0.0 && a1B * a1B < 4.0 * a2B)
                    {
                        const double rBase = std::sqrt(a2B);
                        if (rBase < 1.0)
                        {
                            const double cosTh = std::clamp(-a1B / (2.0 * rBase), -1.0, 1.0);
                            const double rNew = std::clamp(std::pow(rBase, boardLossMult), 0.0, 0.999999);
                            cs->board.a1[static_cast<std::size_t>(mIdx)] = static_cast<float>(-2.0 * rNew * cosTh);
                            cs->board.a2[static_cast<std::size_t>(mIdx)] = static_cast<float>(rNew * rNew);
                        }
                    }
                }
            }
        }

        lastAppliedHardness = hard;
        lastAppliedMass = mass;
        lastAppliedPulse = pulse;
        lastAppliedStrike = strike;
        lastAppliedStages = stg;
        lastAppliedDecay = dec;
        lastAppliedDamping = dmp;
        lastAppliedKeytrack = kt;
        lastAppliedStiffness = stiff;
        lastAppliedUnison = uni;

        if (!retuneHit)
        {
            retuneWaveguide(p);
            lastRetuneStages = stg;
            lastRetuneStrikePos = strike;
            lastRetuneUnisonCents = uni;
            lastRetuneBendRatio = bendRatio;
        }
    }

    double sampleRate = 48000.0;
    std::unique_ptr<aether::Engine> core;
    // Serializes coefficient-slot ownership between prepare() (host thread)
    // and rebuildStiffness() (control worker). Never taken on the audio
    // thread; prepare() aborts an in-flight design before waiting on it.
    std::mutex designMutex_;
    aether::InstrumentDesc baseInstrument {};
    float currentStiffnessBuilt = Defaults::stiffness;
    std::array<aether::KeyCoeffs, aether::kNumKeys> baseKeys {};
    aether::BoardCoeffs baseBoard {};
    bool haveBaseBoard = false;
    bool haveBaseKeys = false;

    std::array<float, kChunkSize> chunkL {};
    std::array<float, kChunkSize> chunkR {};
    int chunkPos = kChunkSize;
    bool flushChunkNow = false;
    std::array<aether::Event, 512> pendingEvents {};
    int pendingEventCount = 0;

    std::array<bool, 128> heldNotes {};
    int heldNoteCount = 0;
    std::array<bool, 128> sustainedNotes {};
    int sustainedNoteCount = 0;
    bool sustainPedalDown = false;
    std::atomic<bool> sustainPedalAtomic { false };
    double pitchBendNorm = 0.0;
    double lastVelocity = 0.8;
    std::uint32_t noteCounter = 0;

    // Preallocated micro-delays for Lorenz chaotic pinblock pitch drift
    using DriftLine = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>;
    DriftLine driftDelayL;
    DriftLine driftDelayR;
    int driftSize = 0;
    double driftDelaySamples = 0.0;
    double driftDelayTarget = 0.0;
    LorenzChaos chaos;

    DcBlocker outDcL;
    DcBlocker outDcR;

    LinearSmoother smoothDrive;
    LinearSmoother smoothAsym;
    LinearSmoother smoothCurve;
    LinearSmoother smoothVelDrive;
    LinearSmoother smoothWear;
    LinearSmoother smoothPitchDrift;
    LinearSmoother smoothDampDrift;
    LinearSmoother smoothChaosRate;
    LinearSmoother smoothGain;
    bool smoothSnapNeeded = true;

    float lastAppliedHardness = -1.0f;
    float lastAppliedMass = -1.0f;
    float lastAppliedPulse = -1.0f;
    float lastAppliedStrike = -1.0f;
    int   lastAppliedStages = -1;
    float lastAppliedDecay = -1.0f;
    float lastAppliedDamping = -1.0f;
    float lastAppliedKeytrack = -2.0f;
    float lastAppliedStiffness = -1.0f;
    float lastAppliedUnison = -1.0f;

    // Original MIDI note (0..127) -> sounding (transposed) note, -1 = none.
    std::array<std::int16_t, 128> soundingFor = [] {
        std::array<std::int16_t, 128> a {};
        a.fill(static_cast<std::int16_t>(-1));
        return a;
    }();
    unsigned baseGeneration = 0;
    std::array<double, aether::kNumKeys> hRhoCache {};
    unsigned hRhoGeneration = 0;
    int    lastRetuneStages = -1;
    float  lastRetuneStrikePos = -1.0f;
    float  lastRetuneUnisonCents = -1.0f;
    double lastRetuneBendRatio = -1.0;

    std::atomic<int> activeVoiceCount { 0 };
};

} // namespace dispersion
