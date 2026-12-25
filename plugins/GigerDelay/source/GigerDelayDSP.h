#pragma once

// JUCE-free feedback-delay engine for GigerDelay (docs/architecture-layers.md:
// new engines live in a stdlib-only header so headless tests compile with
// plain g++). Parameter ranges/defaults are defined once here; the processor
// APVTS layout reads them. See DESIGN.md for the parameter record.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace gigerdelay
{

// --- Parameter record constants (single definition, DESIGN.md) -------------
constexpr double kTimeMinMs = 1.0;
constexpr double kTimeMaxMs = 2000.0;
constexpr double kTimeDefaultMs = 350.0;
constexpr double kTimeSkewCentreMs = 300.0;

constexpr double kFeedbackMinPercent = 0.0;
constexpr double kFeedbackMaxPercent = 100.0;
constexpr double kFeedbackDefaultPercent = 45.0;

constexpr double kDampingMinHz = 200.0;
constexpr double kDampingMaxHz = 18000.0;
constexpr double kDampingDefaultHz = 6000.0;
constexpr double kDampingSkewCentreHz = 2000.0;

constexpr double kPercentMin = 0.0;
constexpr double kPercentMax = 100.0;
constexpr double kWobbleDefaultPercent = 20.0;
constexpr double kGrindDefaultPercent = 0.0;
constexpr double kSliceDefaultPercent = 0.0;
constexpr double kMixDefaultPercent = 100.0;

constexpr int kTapsMin = 0;
constexpr int kTapsMax = 4;
constexpr int kTapsDefault = 2;

// --- DSP design constants (DESIGN.md) --------------------------------------
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDcBlockerHz = 15.0;          // inside loop (DSP_RULES §3)
constexpr double kGlideHz = 20.0;              // delay-time smoothing (DSP_RULES §5)
constexpr double kLoopCeiling = 0.5;           // soft-clip ceiling, -6 dBFS (DSP_RULES §2)
constexpr double kNyquistFraction = 0.45;      // cutoff clamp (AGENTS.md §7)
constexpr double kStateLimit = 2.0;            // bounded filter states (DSP_RULES §4)
constexpr double kSanityLimit = 100.0;         // /fp:fast-safe sanitisation bound
constexpr double kOutputLimit = 2.0;           // final safety clamp (AGENTS.md §7)
constexpr double kMaxDelaySeconds = 2.1;       // 2000 ms range + modulation margin
constexpr double kWobbleMaxOffsetMs = 18.0;    // at Wobble 100 % (DESIGN)
constexpr double kWobbleRateAHz = 0.37;        // DESIGN (incommensurate pair)
constexpr double kWobbleRateBHz = 1.13;        // DESIGN
constexpr double kSliceRateHz = 7.3;           // DESIGN
constexpr double kGrindMaxDrive = 3.0;         // drive = 1 + 3*g (DESIGN)
constexpr double kGrindMaxBias = 0.12;         // bias = 0.12*g (DESIGN)
constexpr double kTapWeightRatio = 0.55;       // geometric tap weights (DESIGN)
constexpr double kTapWeightSum = 0.30;         // normalised tap sum (DESIGN)
constexpr double kFeedbackRampSeconds = 0.05;  // DESIGN
constexpr double kWobbleRampSeconds = 0.05;    // DESIGN
constexpr double kGrindRampSeconds = 0.03;     // DESIGN
constexpr double kSliceRampSeconds = 0.03;     // DESIGN
constexpr double kMixRampSeconds = 0.05;       // DESIGN
constexpr double kDampingRampSeconds = 0.02;   // DESIGN (log2 Hz domain)
constexpr double kTapFadeSeconds = 0.01;       // DESIGN (discrete crossfade)

struct Controls
{
    double timeMs = kTimeDefaultMs;
    double feedbackPercent = kFeedbackDefaultPercent;
    double dampingHz = kDampingDefaultHz;
    double wobblePercent = kWobbleDefaultPercent;
    double grindPercent = kGrindDefaultPercent;
    double slicePercent = kSliceDefaultPercent;
    double mixPercent = kMixDefaultPercent;
    int taps = kTapsDefault;
};

// Linear ramp in double state; ends are exact (snaps to target). Re-setting
// the same target is a no-op, so per-block target writes cannot restart the
// ramp or make the result depend on host block size (bar B1).
class LinearRamp
{
public:
    void reset (double sampleRate, double seconds)
    {
        durationSamples = std::max (1, static_cast<int> (std::round (seconds * sampleRate)));
        current = 0.0;
        target = 0.0;
        startValue = 0.0;
        remaining = 0;
    }

    void setCurrentAndTargetValue (double value)
    {
        current = value;
        target = value;
        startValue = value;
        remaining = 0;
    }

    void setTargetValue (double value)
    {
        if (value == target)
            return;
        startValue = current;
        target = value;
        remaining = durationSamples;
    }

    double getNextValue()
    {
        if (remaining <= 0)
            return current;
        --remaining;
        if (remaining <= 0)
        {
            current = target;
            return current;
        }
        const double progress = static_cast<double> (durationSamples - remaining)
                              / static_cast<double> (durationSamples);
        current = startValue + (target - startValue) * progress;
        return current;
    }

    double getTargetValue() const noexcept { return target; }

private:
    double current = 0.0;
    double target = 0.0;
    double startValue = 0.0;
    int durationSamples = 1;
    int remaining = 0;
};

inline double sanitise (double value) noexcept
{
    // Positive-form range check: NaN fails both comparisons and becomes 0.
    // (std::isnan is unreliable under /fp:fast; see AGENTS.md §7.)
    return (value >= -kSanityLimit && value <= kSanityLimit) ? value : 0.0;
}

inline double clampState (double value) noexcept
{
    return std::clamp (sanitise (value), -kStateLimit, kStateLimit);
}

inline double safetyClamp (double value) noexcept
{
    return std::clamp (sanitise (value), -kOutputLimit, kOutputLimit);
}

template <typename Sample>
class Engine
{
public:
    void prepare (double sampleRate, int maxChannels, const Controls& initial)
    {
        sampleRate_ = std::max (8000.0, sampleRate);
        channels_ = std::clamp (maxChannels, 1, 2);

        bufferLength_ = static_cast<size_t> (std::ceil (sampleRate_ * kMaxDelaySeconds)) + 16;
        maxDelaySamples_ = static_cast<double> (bufferLength_ - 16);

        for (auto& state : states_)
        {
            state.buffer.assign (bufferLength_, Sample (0));
            state.writePos = 0;
            state.smoothedDelay = 0.0;
            state.dcPrevIn = 0.0;
            state.dcPrevOut = 0.0;
            state.dampState = 0.0;
            state.wetPrevIn = 0.0;
            state.wetPrevOut = 0.0;
        }

        dcCoeff_ = std::exp (-kTwoPi * kDcBlockerHz / sampleRate_);
        glideCoeff_ = 1.0 - std::exp (-kTwoPi * kGlideHz / sampleRate_);

        phaseA_ = 0.0;
        phaseB_ = 0.0;
        slicePhase_ = 0.0;

        feedbackRamp_.reset (sampleRate_, kFeedbackRampSeconds);
        wobbleRamp_.reset (sampleRate_, kWobbleRampSeconds);
        grindRamp_.reset (sampleRate_, kGrindRampSeconds);
        sliceRamp_.reset (sampleRate_, kSliceRampSeconds);
        mixRamp_.reset (sampleRate_, kMixRampSeconds);
        dampingLogRamp_.reset (sampleRate_, kDampingRampSeconds);
        for (auto& fade : tapFades_)
            fade.reset (sampleRate_, kTapFadeSeconds);

        double weightSum = 0.0;
        for (int tap = 0; tap < kTapsMax; ++tap)
        {
            tapWeights_[static_cast<size_t> (tap)] = std::pow (kTapWeightRatio, tap + 1);
            weightSum += tapWeights_[static_cast<size_t> (tap)];
        }
        for (auto& weight : tapWeights_)
            weight *= kTapWeightSum / weightSum;

        setControls (initial);
        snapRampsToTargets();
        baseDelaySamples_ = timeMs_ * 0.001 * sampleRate_;
        for (auto& state : states_)
            state.smoothedDelay = baseDelaySamples_;
    }

    void reset()
    {
        for (auto& state : states_)
        {
            std::fill (state.buffer.begin(), state.buffer.end(), Sample (0));
            state.writePos = 0;
            state.smoothedDelay = baseDelaySamples_;
            state.dcPrevIn = 0.0;
            state.dcPrevOut = 0.0;
            state.dampState = 0.0;
        }
        phaseA_ = 0.0;
        phaseB_ = 0.0;
        slicePhase_ = 0.0;
        snapRampsToTargets();
    }

    // Called once per block. Percent -> unit conversion happens only here.
    void setControls (const Controls& controls)
    {
        timeMs_ = std::clamp (controls.timeMs, kTimeMinMs, kTimeMaxMs);
        baseDelaySamples_ = timeMs_ * 0.001 * sampleRate_;

        const double feedback = std::clamp (controls.feedbackPercent, kFeedbackMinPercent, kFeedbackMaxPercent);
        const double wobble = std::clamp (controls.wobblePercent, kPercentMin, kPercentMax);
        const double grind = std::clamp (controls.grindPercent, kPercentMin, kPercentMax);
        const double slice = std::clamp (controls.slicePercent, kPercentMin, kPercentMax);
        const double mix = std::clamp (controls.mixPercent, kPercentMin, kPercentMax);
        const double damping = std::clamp (controls.dampingHz, kDampingMinHz, kDampingMaxHz);
        tapsCount_ = std::clamp (controls.taps, kTapsMin, kTapsMax);

        feedbackRamp_.setTargetValue (feedback * 0.01);
        wobbleRamp_.setTargetValue (wobble * 0.01);
        grindRamp_.setTargetValue (grind * 0.01);
        sliceRamp_.setTargetValue (slice * 0.01);
        mixRamp_.setTargetValue (mix * 0.01);
        dampingLogRamp_.setTargetValue (std::log2 (damping));

        for (int tap = 0; tap < kTapsMax; ++tap)
            tapFades_[static_cast<size_t> (tap)].setTargetValue (tap < tapsCount_ ? 1.0 : 0.0);
    }

    void process (Sample* const* channelData, int numChannels, int numSamples, const Controls& controls)
    {
        if (bufferLength_ == 0 || numChannels <= 0 || numSamples <= 0)
            return;

        setControls (controls);
        const int activeChannels = std::min (numChannels, channels_);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            // Shared modulation and ramps advance once per sample (not per channel).
            const double feedback = feedbackRamp_.getNextValue();
            const double wobbleDepth = wobbleRamp_.getNextValue();
            const double grind = grindRamp_.getNextValue();
            const double slice = sliceRamp_.getNextValue();
            const double mix = mixRamp_.getNextValue();
            const double dampingHz = std::clamp (std::exp2 (dampingLogRamp_.getNextValue()),
                                                 kDampingMinHz, kNyquistFraction * sampleRate_);
            const double dampCoeff = 1.0 - std::exp (-kTwoPi * dampingHz / sampleRate_);

            phaseA_ = advancePhase (phaseA_, kWobbleRateAHz);
            phaseB_ = advancePhase (phaseB_, kWobbleRateBHz);
            slicePhase_ = advancePhase (slicePhase_, kSliceRateHz);

            const double wobbleWave = wobbleDepth > 0.0
                                          ? 0.65 * std::sin (phaseA_) + 0.35 * std::sin (phaseB_)
                                          : 0.0;
            const double wobbleOffset = wobbleDepth * kWobbleMaxOffsetMs * 0.001 * sampleRate_ * wobbleWave;

            double tapGains[kTapsMax] = {};
            for (int tap = 0; tap < kTapsMax; ++tap)
            {
                const double fade = tapFades_[static_cast<size_t> (tap)].getNextValue();
                tapGains[tap] = fade * tapWeights_[static_cast<size_t> (tap)];
            }

            const double grindDrive = 1.0 + kGrindMaxDrive * grind;
            const double grindBias = kGrindMaxBias * grind;
            const double grindBiasTanh = grind > 0.0 ? std::tanh (grindBias) : 0.0;

            double sliceGain = 1.0;
            if (slice > 0.0)
            {
                const double chop = 0.5 + 0.5 * std::sin (slicePhase_);
                sliceGain = 1.0 - slice * chop * chop;
            }

            for (int channel = 0; channel < activeChannels; ++channel)
            {
                auto& state = states_[static_cast<size_t> (channel)];
                const double dry = sanitise (static_cast<double> (channelData[channel][sample]));

                // Delay-time glide (pitch glide), then linear-interpolation read.
                const double sign = channel == 1 ? -1.0 : 1.0;
                const double targetDelay = std::clamp (baseDelaySamples_ + sign * wobbleOffset,
                                                       1.0, maxDelaySamples_);
                state.smoothedDelay += glideCoeff_ * (targetDelay - state.smoothedDelay);
                state.smoothedDelay = std::clamp (state.smoothedDelay, 1.0, maxDelaySamples_);

                const double delayed = readAt (state, state.smoothedDelay);

                // Inside the loop: DC blocker, then damping band-limit (DSP_RULES §1).
                const double dcOut = clampState (delayed - state.dcPrevIn + dcCoeff_ * state.dcPrevOut);
                state.dcPrevIn = delayed;
                state.dcPrevOut = dcOut;

                state.dampState = clampState (state.dampState + dampCoeff * (dcOut - state.dampState));
                double loopSig = state.dampState;

                // Loop textures: bounded, exactly neutral at 0 % / zero input.
                if (grind > 0.0)
                {
                    const double shaped = std::tanh (loopSig * grindDrive + grindBias) - grindBiasTanh;
                    loopSig = (1.0 - grind) * loopSig + grind * shaped;
                }
                if (slice > 0.0)
                    loopSig *= sliceGain;

                loopSig = sanitise (loopSig);

                // Soft-clip the feedback product, then sum and write back (§2).
                const double clipped = kLoopCeiling * std::tanh ((loopSig * feedback) / kLoopCeiling);
                const double toWrite = sanitise (dry + clipped);
                state.buffer[state.writePos] = static_cast<Sample> (toWrite);
                state.writePos = (state.writePos + 1) % bufferLength_;

                // Wet tap: a second 15 Hz DC blocker removes any DC regenerated
                // by the asymmetric Grind shaper downstream of the loop blocker.
                // The loop path itself is untouched (canonical order above).
                const double wetMain = clampState (loopSig - state.wetPrevIn + dcCoeff_ * state.wetPrevOut);
                state.wetPrevIn = loopSig;
                state.wetPrevOut = wetMain;

                double wet = wetMain;
                for (int tap = 0; tap < kTapsMax; ++tap)
                {
                    if (tapGains[tap] == 0.0)
                        continue;
                    const double fraction = static_cast<double> (tap + 1) / static_cast<double> (kTapsMax);
                    const double tapDelay = std::max (1.0, state.smoothedDelay * fraction);
                    wet += tapGains[tap] * readAt (state, tapDelay);
                }

                double output = 0.0;
                if (mix <= 0.0)
                    output = dry;
                else if (mix >= 1.0)
                    output = wet;
                else
                    output = dry * (1.0 - mix) + wet * mix;

                channelData[channel][sample] = static_cast<Sample> (safetyClamp (output));
            }
        }
    }

private:
    struct ChannelState
    {
        std::vector<Sample> buffer;
        size_t writePos = 0;
        double smoothedDelay = 0.0;
        double dcPrevIn = 0.0;
        double dcPrevOut = 0.0;
        double dampState = 0.0;
        double wetPrevIn = 0.0;
        double wetPrevOut = 0.0;
    };

    double advancePhase (double phase, double rateHz) const noexcept
    {
        phase += kTwoPi * rateHz / sampleRate_;
        if (phase >= kTwoPi)
            phase -= kTwoPi;
        return phase;
    }

    double readAt (const ChannelState& state, double delaySamples) const
    {
        double readPos = static_cast<double> (state.writePos) - std::clamp (delaySamples, 1.0, maxDelaySamples_);
        if (readPos < 0.0)
            readPos += static_cast<double> (bufferLength_);

        const size_t index0 = static_cast<size_t> (readPos);
        const size_t index1 = (index0 + 1) % bufferLength_;
        const double frac = readPos - static_cast<double> (index0);
        const double value = (1.0 - frac) * static_cast<double> (state.buffer[index0])
                           + frac * static_cast<double> (state.buffer[index1]);
        return sanitise (value);
    }

    void snapRampsToTargets()
    {
        feedbackRamp_.setCurrentAndTargetValue (feedbackRamp_.getTargetValue());
        wobbleRamp_.setCurrentAndTargetValue (wobbleRamp_.getTargetValue());
        grindRamp_.setCurrentAndTargetValue (grindRamp_.getTargetValue());
        sliceRamp_.setCurrentAndTargetValue (sliceRamp_.getTargetValue());
        mixRamp_.setCurrentAndTargetValue (mixRamp_.getTargetValue());
        dampingLogRamp_.setCurrentAndTargetValue (dampingLogRamp_.getTargetValue());
        for (auto& fade : tapFades_)
            fade.setCurrentAndTargetValue (fade.getTargetValue());
    }

    std::array<ChannelState, 2> states_ {};
    double sampleRate_ = 44100.0;
    int channels_ = 2;
    size_t bufferLength_ = 0;
    double maxDelaySamples_ = 0.0;
    double dcCoeff_ = 0.998;
    double glideCoeff_ = 0.002;
    double timeMs_ = kTimeDefaultMs;
    double baseDelaySamples_ = 0.0;
    int tapsCount_ = kTapsDefault;

    double phaseA_ = 0.0;
    double phaseB_ = 0.0;
    double slicePhase_ = 0.0;

    LinearRamp feedbackRamp_, wobbleRamp_, grindRamp_, sliceRamp_, mixRamp_, dampingLogRamp_;
    std::array<LinearRamp, kTapsMax> tapFades_ {};
    std::array<double, kTapsMax> tapWeights_ {};
};

} // namespace gigerdelay
