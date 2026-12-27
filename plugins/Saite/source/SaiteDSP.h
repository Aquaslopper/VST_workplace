#pragma once

// Saite DSP core. Pure C++20, no JUCE dependency (the headless tests compile
// this header on its own). See DESIGN.md for the parameter record and the
// loop-energy argument.
//
// A bank of mono feedback-comb strings, each tuned to a note of the selected
// scale, excited by the mono-summed input. Every loop follows the canonical
// order of docs/DSP_RULES.md §1: fractional read (convex weights, never
// boosting) -> in-loop DC blocker -> in-loop damping -> soft-clip of the
// feedback product -> plus clamped excitation -> sanitised write.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sait
{

inline constexpr int kMaxStrings = 8;
inline constexpr int kMinRootMidi = 36; // C2
inline constexpr int kMaxRootMidi = 72; // C5
inline constexpr double kMaxDecay = 0.98; // loop-gain cap; see DESIGN.md
inline constexpr double kSoftClipCeiling = 0.40; // tanh ceiling inside loops (-7.96 dBFS)
inline constexpr double kMaxExciteGain = 0.25; // excitation gain at Excite 100 %
inline constexpr double kExciteClamp = 0.25; // hard clamp on the excitation term
inline constexpr double kMaxStrumSeconds = 0.25; // total stagger at Strum 100 %
inline constexpr double kDcBlockerHz = 15.0; // in-loop DC blocker (DSP_RULES §3)
inline constexpr double kRampSeconds = 0.020; // continuous-parameter ramp
inline constexpr double kRetuneFadeSeconds = 0.005; // half of the retune dip
inline constexpr double kPi = 3.14159265358979323846;

// Bitwise exponent test: false for NaN, Inf and magnitudes >= 128. Safe under
// /fp:fast, unlike std::isnan/std::isinf (AGENTS.md §7).
inline bool isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000 }) < std::uint64_t { 0x4060000000000000 };
}

inline double sanitiseClamp(double x, double lo, double hi) noexcept
{
    return isSane(x) ? std::clamp(x, lo, hi) : 0.0;
}

// Bounded-state guard for recursive states (DSP_RULES §4: ceiling <= 2.0).
inline double stateGuard(double x) noexcept
{
    return (isSane(x) && x >= -2.0 && x <= 2.0) ? x : 0.0;
}

// The single dB<->gain definition for this plugin (parameter-rules §2.1).
inline double dbToGain(double db) noexcept
{
    return std::pow(10.0, db / 20.0);
}

// Gain-normalised soft clip: |out| <= |in| and |out| <= ceiling, slope <= 1.
inline double softClipFeedback(double x) noexcept
{
    return kSoftClipCeiling * std::tanh(x / kSoftClipCeiling);
}

inline double midiToFreq(int midi) noexcept
{
    return 440.0 * std::pow(2.0, static_cast<double>(midi - 69) / 12.0);
}

struct Scale
{
    const char* name;
    std::array<int, 12> degrees; // semitone offsets, zero-padded past length
    int length;
};

// Choice order is saved state (parameter-rules §2.3) — frozen at v1.
inline constexpr std::array<Scale, 7> kScales {{
    { "Major",            { 0, 2, 4, 5, 7, 9, 11, 0, 0, 0, 0, 0 }, 7 },
    { "Minor",            { 0, 2, 3, 5, 7, 8, 10, 0, 0, 0, 0, 0 }, 7 },
    { "Pentatonic Maj",   { 0, 2, 4, 7, 9, 0, 0, 0, 0, 0, 0, 0 }, 5 },
    { "Pentatonic Min",   { 0, 3, 5, 7, 10, 0, 0, 0, 0, 0, 0, 0 }, 5 },
    { "Harmonic Min",     { 0, 2, 3, 5, 7, 8, 11, 0, 0, 0, 0, 0 }, 7 },
    { "Whole Tone",       { 0, 2, 4, 6, 8, 10, 0, 0, 0, 0, 0, 0 }, 6 },
    { "Chromatic",        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, 12 },
}};

// Semitone offset of string `index` in scale `scaleIndex` (both clamped).
inline int stringSemitones(int scaleIndex, int index) noexcept
{
    const auto scaleIdx = std::clamp(scaleIndex, 0, static_cast<int>(kScales.size()) - 1);
    const auto& scale = kScales[static_cast<size_t>(scaleIdx)];
    const int len = std::max(1, scale.length);
    const int i = std::clamp(index, 0, kMaxStrings - 1);
    return scale.degrees[static_cast<size_t>(i % len)] + 12 * (i / len);
}

// Physical-unit parameter snapshot. Defaults are the DESIGN.md record.
struct Params
{
    int rootMidi = 48; // C3
    int scale = 0; // Major
    int numStrings = 8;
    double decay = 0.85; // loop gain, used as given (0..kMaxDecay)
    double bright = 0.5; // 0..1
    double exciteGain = 0.10; // 0..kMaxExciteGain (Excite % x kMaxExciteGain)
    double strumSeconds = 0.075; // 0..kMaxStrumSeconds (Strum % x kMaxStrumSeconds)
    double spread = 0.7; // 0..1
    double mix = 0.35; // 0..1, parallel by design
    double outputGain = 1.0; // linear, from dB via dbToGain
};

// Clamp every field to its legal domain. Applied in setTargets() so hostile
// automation or state can never reach the loops out of range.
inline Params clampParams(const Params& p) noexcept
{
    Params c = p;
    c.rootMidi = std::clamp(c.rootMidi, kMinRootMidi, kMaxRootMidi);
    c.scale = std::clamp(c.scale, 0, static_cast<int>(kScales.size()) - 1);
    c.numStrings = std::clamp(c.numStrings, 1, kMaxStrings);
    c.decay = sanitiseClamp(c.decay, 0.0, kMaxDecay);
    c.bright = sanitiseClamp(c.bright, 0.0, 1.0);
    c.exciteGain = sanitiseClamp(c.exciteGain, 0.0, kMaxExciteGain);
    c.strumSeconds = sanitiseClamp(c.strumSeconds, 0.0, kMaxStrumSeconds);
    c.spread = sanitiseClamp(c.spread, 0.0, 1.0);
    c.mix = sanitiseClamp(c.mix, 0.0, 1.0);
    c.outputGain = sanitiseClamp(c.outputGain, dbToGain(-24.0), dbToGain(24.0));
    return c;
}

// Linear ramp with an exact landing: the final step snaps to the target by
// branch, never by cancelling arithmetic (parameter-rules §2.1). Setting the
// same target again is a no-op, which keeps constant-parameter renders
// bit-identical at any host block size (audit bar B1).
struct Ramp
{
    double cur = 0.0;
    double tgt = 0.0;
    double inc = 0.0;
    int remaining = 0;

    void snap(double v) noexcept
    {
        cur = tgt = v;
        inc = 0.0;
        remaining = 0;
    }

    void resetToTarget() noexcept
    {
        cur = tgt;
        inc = 0.0;
        remaining = 0;
    }

    void setTarget(double v, int rampSamples) noexcept
    {
        if (v == tgt)
            return;
        tgt = v;
        remaining = std::max(0, rampSamples);
        inc = remaining > 0 ? (tgt - cur) / static_cast<double>(remaining) : 0.0;
        if (remaining == 0)
            resetToTarget();
    }

    double next() noexcept
    {
        if (remaining > 0)
        {
            cur += inc;
            if (--remaining == 0)
            {
                cur = tgt;
                inc = 0.0;
            }
        }
        return cur;
    }
};

class Engine
{
public:
    void prepare(double sampleRate)
    {
        // Range check only (NaN/Inf fail the comparisons): isSane() is a
        // ±128 signal guard and must not be applied to a sample rate.
        sampleRate_ = (sampleRate >= 8000.0 && sampleRate <= 768000.0) ? sampleRate : 44100.0;

        // Lowest string is always the root at its minimum (kMinRootMidi).
        lineCap_ = std::max(16, static_cast<int>(std::ceil(sampleRate_ / midiToFreq(kMinRootMidi))) + 8);
        excCap_ = std::max(16, static_cast<int>(std::ceil((kMaxStrumSeconds + 0.02) * sampleRate_)) + 4);
        lines_.assign(static_cast<size_t>(kMaxStrings) * static_cast<size_t>(lineCap_), 0.0);
        excLine_.assign(static_cast<size_t>(excCap_), 0.0);

        dcCoef_ = 1.0 - std::exp(-2.0 * kPi * kDcBlockerHz / sampleRate_);
        rampSamples_ = std::max(1, static_cast<int>(std::lround(kRampSeconds * sampleRate_)));
        fadeSamples_ = std::max(1, static_cast<int>(std::lround(kRetuneFadeSeconds * sampleRate_)));

        applyTuning(rootMidi_, scale_, numStrings_, 0);
        reset();
    }

    // Zero all audio state and land every ramp on its target. After
    // setTargets()+snapToTargets() this renders exactly like a fresh engine.
    void reset()
    {
        std::fill(lines_.begin(), lines_.end(), 0.0);
        std::fill(excLine_.begin(), excLine_.end(), 0.0);
        dcLp_.fill(0.0);
        damp_.fill(0.0);
        writePos_ = 0;
        excWritePos_ = 0;
        fading_ = false;
        fadePhase_ = 0;
        decayRamp_.resetToTarget();
        brightRamp_.resetToTarget();
        exciteRamp_.resetToTarget();
        strumRamp_.resetToTarget();
        spreadRamp_.resetToTarget();
        mixRamp_.resetToTarget();
        outputRamp_.resetToTarget();
    }

    void setTargets(const Params& p)
    {
        const Params c = clampParams(p);

        decayRamp_.setTarget(c.decay, rampSamples_);
        brightRamp_.setTarget(c.bright, rampSamples_);
        exciteRamp_.setTarget(c.exciteGain, rampSamples_);
        strumRamp_.setTarget(c.strumSeconds, rampSamples_);
        spreadRamp_.setTarget(c.spread, rampSamples_);
        mixRamp_.setTarget(c.mix, rampSamples_);
        outputRamp_.setTarget(c.outputGain, rampSamples_);

        if (c.rootMidi != rootMidi_ || c.scale != scale_ || c.numStrings != numStrings_)
        {
            applyTuning(c.rootMidi, c.scale, c.numStrings, numStrings_);
            fading_ = true;
            fadePhase_ = 0;
        }
    }

    void snapToTargets()
    {
        // A snap means "become a fresh engine at these targets" (prepare /
        // state load), so any pending retune dip is cancelled with it.
        fading_ = false;
        fadePhase_ = 0;
        decayRamp_.snap(decayRamp_.tgt);
        brightRamp_.snap(brightRamp_.tgt);
        exciteRamp_.snap(exciteRamp_.tgt);
        strumRamp_.snap(strumRamp_.tgt);
        spreadRamp_.snap(spreadRamp_.tgt);
        mixRamp_.snap(mixRamp_.tgt);
        outputRamp_.snap(outputRamp_.tgt);
    }

    void processSample(double inL, double inR, double& outL, double& outR)
    {
        if (lines_.empty() || excLine_.empty())
        {
            outL = sanitiseClamp(inL, -2.0, 2.0);
            outR = sanitiseClamp(inR, -2.0, 2.0);
            return;
        }

        // Advance each shared ramp exactly once per sample (all strings and
        // both channels hear the same control trajectory — bar B1).
        const double decay = decayRamp_.next();
        const double bright = brightRamp_.next();
        const double exciteGain = exciteRamp_.next();
        const double strumSeconds = strumRamp_.next();
        const double spread = spreadRamp_.next();
        const double mix = mixRamp_.next();
        const double outputGain = outputRamp_.next();

        // Geometric mapping: a = 0.03 at Bright 0 %, exactly 1 at 100 %.
        const double aBright = bright >= 1.0 ? 1.0 : std::pow(0.03, 1.0 - bright);
        const double strumSamples = strumSeconds * sampleRate_;

        const double mono = 0.5 * (sanitiseClamp(inL, -2.0, 2.0) + sanitiseClamp(inR, -2.0, 2.0));
        excLine_[static_cast<size_t>(excWritePos_)] = mono;

        double wetL = 0.0;
        double wetR = 0.0;
        for (int i = 0; i < numStrings_; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            double* line = &lines_[idx * static_cast<size_t>(lineCap_)];

            const double tap = readFrac(line, lineCap_, static_cast<double>(writePos_) - delayLen_[idx]);
            dcLp_[idx] = stateGuard(dcLp_[idx] + dcCoef_ * (tap - dcLp_[idx]));
            const double hp = tap - dcLp_[idx];
            damp_[idx] = stateGuard(damp_[idx] + aBright * (hp - damp_[idx]));

            const double excTap = readFrac(excLine_.data(), excCap_,
                                           static_cast<double>(excWritePos_) - strumSamples * strumFrac_[idx]);
            const double exc = sanitiseClamp(exciteGain * excTap, -kExciteClamp, kExciteClamp);

            line[static_cast<size_t>(writePos_)] = sanitiseClamp(softClipFeedback(damp_[idx] * decay) + exc, -1.0, 1.0);

            const double angle = (panPos_[idx] * spread * 0.5 + 0.5) * (kPi * 0.5);
            wetL += damp_[idx] * std::cos(angle);
            wetR += damp_[idx] * std::sin(angle);
        }

        writePos_ = writePos_ + 1 >= lineCap_ ? 0 : writePos_ + 1;
        excWritePos_ = excWritePos_ + 1 >= excCap_ ? 0 : excWritePos_ + 1;

        double wetScale = 1.0;
        if (fading_)
        {
            if (fadePhase_ < fadeSamples_)
                wetScale = 1.0 - static_cast<double>(fadePhase_) / static_cast<double>(fadeSamples_);
            else if (fadePhase_ < 2 * fadeSamples_)
                wetScale = static_cast<double>(fadePhase_ - fadeSamples_) / static_cast<double>(fadeSamples_);
            else
                fading_ = false;
            ++fadePhase_;
        }
        const double norm = wetScale / static_cast<double>(std::max(1, numStrings_));
        wetL *= norm;
        wetR *= norm;

        outL = sanitiseClamp(blend(inL, wetL, mix) * outputGain, -2.0, 2.0);
        outR = sanitiseClamp(blend(inR, wetR, mix) * outputGain, -2.0, 2.0);
    }

    // ---- introspection for tests (no allocation, no state change) ----
    double sampleRate() const noexcept { return sampleRate_; }
    int activeStrings() const noexcept { return numStrings_; }
    double delaySamples(int stringIndex) const noexcept
    {
        if (stringIndex < 0 || stringIndex >= kMaxStrings)
            return 0.0;
        return delayLen_[static_cast<size_t>(stringIndex)];
    }

private:
    static double blend(double dry, double wet, double mix) noexcept
    {
        if (mix <= 0.0)
            return dry;
        if (mix >= 1.0)
            return wet;
        return dry * (1.0 - mix) + wet * mix;
    }

    // Fractional read `pos` samples behind the write counter. Convex weights
    // sum to 1, so interpolation can never boost amplitude (DSP_RULES §5).
    static double readFrac(const double* buf, int cap, double pos) noexcept
    {
        const double wrapped = pos - static_cast<double>(cap) * std::floor(pos / static_cast<double>(cap));
        const int base = std::clamp(static_cast<int>(wrapped), 0, cap - 1);
        const double frac = std::clamp(wrapped - static_cast<double>(base), 0.0, 1.0);
        const double s0 = buf[static_cast<size_t>(base)];
        const double s1 = buf[static_cast<size_t>(base + 1 >= cap ? 0 : base + 1)];
        return (1.0 - frac) * s0 + frac * s1;
    }

    // Recompute string lengths/pan/strum fractions for a tuning. Lines of
    // newly activated strings are zeroed (bounded: at most kMaxStrings
    // lines, only in the block where the count changes).
    void applyTuning(int rootMidi, int scale, int count, int prevCount)
    {
        rootMidi_ = std::clamp(rootMidi, kMinRootMidi, kMaxRootMidi);
        scale_ = std::clamp(scale, 0, static_cast<int>(kScales.size()) - 1);
        numStrings_ = std::clamp(count, 1, kMaxStrings);

        for (int i = 0; i < kMaxStrings; ++i)
        {
            const size_t idx = static_cast<size_t>(i);
            const double freq = midiToFreq(rootMidi_ + stringSemitones(scale_, i));
            const double len = sampleRate_ / freq;
            delayLen_[idx] = std::clamp(len, 2.0, static_cast<double>(std::max(2, lineCap_ - 2)));
            panPos_[idx] = numStrings_ <= 1 ? 0.0 : 2.0 * static_cast<double>(i) / static_cast<double>(numStrings_ - 1) - 1.0;
            strumFrac_[idx] = numStrings_ <= 1 ? 0.0 : static_cast<double>(i) / static_cast<double>(numStrings_ - 1);
            if (i >= prevCount && i < numStrings_ && !lines_.empty())
                std::fill(&lines_[idx * static_cast<size_t>(lineCap_)],
                          &lines_[(idx + 1) * static_cast<size_t>(lineCap_)], 0.0);
        }
    }

    double sampleRate_ = 44100.0;
    int lineCap_ = 0;
    int excCap_ = 0;
    std::vector<double> lines_;
    std::vector<double> excLine_;
    std::array<double, kMaxStrings> dcLp_ {};
    std::array<double, kMaxStrings> damp_ {};
    std::array<double, kMaxStrings> delayLen_ {};
    std::array<double, kMaxStrings> panPos_ {};
    std::array<double, kMaxStrings> strumFrac_ {};
    int writePos_ = 0;
    int excWritePos_ = 0;
    double dcCoef_ = 0.0;
    int rampSamples_ = 882;
    int fadeSamples_ = 220;
    bool fading_ = false;
    int fadePhase_ = 0;

    // Current discrete tuning (authoritative; setTargets compares against it).
    int rootMidi_ = 48;
    int scale_ = 0;
    int numStrings_ = 8;

    Ramp decayRamp_ { 0.85, 0.85, 0.0, 0 }; // cur/tgt initialised to defaults, snap-equivalent
    Ramp brightRamp_ { 0.5, 0.5, 0.0, 0 };
    Ramp exciteRamp_ { 0.10, 0.10, 0.0, 0 };
    Ramp strumRamp_ { 0.075, 0.075, 0.0, 0 };
    Ramp spreadRamp_ { 0.7, 0.7, 0.0, 0 };
    Ramp mixRamp_ { 0.35, 0.35, 0.0, 0 };
    Ramp outputRamp_ { 1.0, 1.0, 0.0, 0 };
};

} // namespace sait
