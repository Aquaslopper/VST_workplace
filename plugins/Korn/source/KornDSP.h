#pragma once

// Korn — granular feedback engine. JUCE-free (standard library only),
// templated on float/double so the headless suite compiles it with plain g++.
//
// Per sample, per channel:
//   input -> ring buffer -> windowed, pitch-shifted grains -> wet sum
//   wet -> DC blocker -> softClip(wet * Feedback) -> DC blocker -> damping LPF
//        -> record = input + feedback -> ring buffer
//   out = clamp(dry * (1 - mix) + wetDC * mix, -2, +2)
//
// All state is preallocated in prepare(); process() is allocation-free.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Korn
{

struct Params
{
    double sizeMs = 80.0;
    double density = 12.0;
    double timeMs = 150.0;
    double pitchSemi = 0.0;
    double spray = 0.10;
    double spread = 0.50;
    double damp = 0.50;
    double feedback = 0.20;
    double mix = 1.0;
    bool frozen = false;
};

template <typename SampleType>
class Engine
{
public:
    static constexpr double kBufferSeconds = 2.0;
    static constexpr int kMaxGrains = 64;
    static constexpr int kWindowTableSize = 8192;
    static constexpr double kRampSeconds = 0.02;
    static constexpr double kDcBlockHz = 12.0;
    static constexpr double kDampMaxHz = 20000.0;
    static constexpr double kDampMinHz = 400.0;
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double kOutputCeiling = 2.0;
    static constexpr uint32_t kRngSeed = 0x9E3779B9u;

    void prepare(double sampleRate)
    {
        sampleRate_ = (sampleRate > 1.0) ? sampleRate : 44100.0;
        const auto size = static_cast<int>(std::ceil(kBufferSeconds * sampleRate_)) + 2;
        for (auto& channel : buffer_)
            channel.assign(static_cast<size_t>(size), SampleType(0));
        bufferSize_ = size;
        posLimit_ = static_cast<double>(size);
        dcR_ = std::exp(-2.0 * kPi * kDcBlockHz / sampleRate_);
        dampCoef_ = 0.0;
        buildWindowTable();
        reset();
    }

    void reset()
    {
        for (auto& channel : buffer_)
            std::fill(channel.begin(), channel.end(), SampleType(0));
        for (auto& grain : grains_)
            grain.active = false;
        activeGrains_ = 0;

        std::fill(wetDcPrevX_.begin(), wetDcPrevX_.end(), SampleType(0));
        std::fill(wetDcPrevY_.begin(), wetDcPrevY_.end(), SampleType(0));
        std::fill(fbDcPrevX_.begin(), fbDcPrevX_.end(), SampleType(0));
        std::fill(fbDcPrevY_.begin(), fbDcPrevY_.end(), SampleType(0));
        std::fill(dampState_.begin(), dampState_.end(), SampleType(0));

        writePos_ = 0;
        samplesToNextSpawn_ = 0.0;
        coeffTick_ = 16;
        rng_ = kRngSeed;
        snapRamps();
    }

    void setParams(const Params& p)
    {
        target_.sizeMs = clampTo(p.sizeMs, 1.0, 1000.0);
        target_.density = clampTo(p.density, 0.1, 500.0);
        target_.timeMs = clampTo(p.timeMs, 1.0, kBufferSeconds * 1000.0);
        target_.pitchSemi = clampTo(p.pitchSemi, -24.0, 24.0);
        target_.spray = clampTo(p.spray, 0.0, 1.0);
        target_.spread = clampTo(p.spread, 0.0, 1.0);
        target_.damp = clampTo(p.damp, 0.0, 1.0);
        target_.feedback = clampTo(p.feedback, 0.0, 1.0);
        target_.mix = clampTo(p.mix, 0.0, 1.0);
        target_.frozen = p.frozen;
        updateRampTargets();
    }

    void process(const SampleType* const* input, SampleType* const* output,
                 int numChannels, int numSamples)
    {
        if (numSamples <= 0 || bufferSize_ <= 0)
            return;

        const int channels = std::max(1, std::min(numChannels, 2));
        const SampleType* inL = input[0];
        const SampleType* inR = (channels > 1) ? input[1] : input[0];
        SampleType* outL = output[0];
        SampleType* outR = (channels > 1) ? output[1] : output[0];

        const double sr = sampleRate_;
        const double sizeToSamples = 0.001 * sr;

        for (int n = 0; n < numSamples; ++n)
        {
            const double sizeMs = rampSize_.next();
            const double density = rampDensity_.next();
            const double timeMs = rampTime_.next();
            const double pitchSemi = rampPitch_.next();
            const double spray = rampSpray_.next();
            const double spread = rampSpread_.next();
            const double damp = rampDamp_.next();
            const double feedback = rampFeedback_.next();
            const double mix = rampMix_.next();
            const bool frozen = target_.frozen;

            if (--coeffTick_ <= 0)
            {
                const double fc = kDampMaxHz * std::pow(kDampMinHz / kDampMaxHz, damp);
                dampCoef_ = 1.0 - std::exp(-2.0 * kPi * fc / sr);
                coeffTick_ = 16;
            }

            // ---- grain scheduler (sample-accurate, block-invariant) ----
            samplesToNextSpawn_ -= 1.0;
            while (samplesToNextSpawn_ <= 0.0)
            {
                const double sizeSamples = std::max(1.0, sizeMs * sizeToSamples);
                const double timeSamples = std::max(1.0, timeMs * sizeToSamples);
                const double rate = std::exp2(pitchSemi / 12.0);
                const double overlap = std::max(1.0, density * sizeMs * 0.001);
                const double amp = 1.0 / std::sqrt(overlap);
                spawn(sizeSamples, timeSamples, spray * timeSamples, rate, amp, spread);
                samplesToNextSpawn_ += sr / std::max(0.5, density);
            }

            // ---- grain sum ----
            SampleType wetL = SampleType(0);
            SampleType wetR = SampleType(0);

            for (auto& grain : grains_)
            {
                if (!grain.active)
                    continue;

                grain.age += 1.0;
                if (grain.age >= grain.length)
                {
                    grain.active = false;
                    --activeGrains_;
                    continue;
                }

                const double frac = grain.age / grain.length;
                const double widx = frac * static_cast<double>(kWindowTableSize);
                int wi = static_cast<int>(widx);
                if (wi >= kWindowTableSize)
                    wi = kWindowTableSize - 1;
                const double wf = widx - static_cast<double>(wi);
                const double w = windowTable_[wi]
                               + (windowTable_[wi + 1] - windowTable_[wi]) * wf;

                const SampleType sL = readLinear(buffer_[0], grain.pos);
                const SampleType sR = readLinear(buffer_[1], grain.pos);
                const double a = grain.amp * w;

                wetL += static_cast<SampleType>(sL * a * grain.gainL);
                wetR += static_cast<SampleType>(sR * a * grain.gainR);

                grain.pos += grain.rate;
                while (grain.pos >= posLimit_)
                    grain.pos -= posLimit_;
            }

            // ---- output DC blocker ----
            wetL = dcBlock(wetL, 0, wetDcPrevX_, wetDcPrevY_);
            wetR = dcBlock(wetR, 1, wetDcPrevX_, wetDcPrevY_);

            // ---- feedback loop: soft-clip the product, then DC block + damp ----
            SampleType fbL = softClip(wetL * static_cast<SampleType>(feedback));
            SampleType fbR = softClip(wetR * static_cast<SampleType>(feedback));
            fbL = dcBlock(fbL, 0, fbDcPrevX_, fbDcPrevY_);
            fbR = dcBlock(fbR, 1, fbDcPrevX_, fbDcPrevY_);
            dampState_[0] += static_cast<SampleType>(dampCoef_) * (fbL - dampState_[0]);
            dampState_[1] += static_cast<SampleType>(dampCoef_) * (fbR - dampState_[1]);

            // ---- record ----
            if (!frozen)
            {
                buffer_[0][writePos_] = sanitize(inL[n] + dampState_[0]);
                buffer_[1][writePos_] = sanitize(inR[n] + dampState_[1]);
                ++writePos_;
                if (writePos_ >= bufferSize_)
                    writePos_ = 0;
            }

            // ---- dry/wet mix + output guard ----
            const SampleType dryL = sanitize(inL[n]);
            const SampleType dryR = sanitize(inR[n]);
            if (channels > 1)
            {
                outL[n] = outputClamp(dryL * static_cast<SampleType>(1.0 - mix)
                                      + wetL * static_cast<SampleType>(mix));
                outR[n] = outputClamp(dryR * static_cast<SampleType>(1.0 - mix)
                                      + wetR * static_cast<SampleType>(mix));
            }
            else
            {
                // Mono: fold the stereo wet down by averaging (inR == inL here).
                outL[n] = outputClamp(dryL * static_cast<SampleType>(1.0 - mix)
                                      + static_cast<SampleType>(0.5 * (static_cast<double>(wetL)
                                                                      + static_cast<double>(wetR)))
                                        * static_cast<SampleType>(mix));
            }
        }
    }

    int getActiveGrains() const noexcept { return activeGrains_; }
    double getSampleRate() const noexcept { return sampleRate_; }

private:
    struct Grain
    {
        bool active = false;
        double age = 0.0;
        double length = 1.0;
        double pos = 0.0;
        double rate = 1.0;
        double amp = 1.0;
        double gainL = 1.0;
        double gainR = 0.0;
    };

    struct Ramp
    {
        double current = 0.0;
        double target = 0.0;
        double step = 0.0;

        void setTarget(double value, double rampSamples)
        {
            if (value == target)
                return;
            target = value;
            const double delta = target - current;
            if (std::fabs(delta) < 1e-9)
            {
                current = target;
                step = 0.0;
            }
            else
            {
                step = delta / rampSamples;
            }
        }

        double next()
        {
            current += step;
            if (step > 0.0 && current > target)
                current = target;
            else if (step < 0.0 && current < target)
                current = target;
            return current;
        }

        void snap(double value)
        {
            current = target = value;
            step = 0.0;
        }
    };

    static double clampTo(double v, double lo, double hi)
    {
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }

    static SampleType sanitize(SampleType v)
    {
        return (v >= SampleType(-100.0) && v <= SampleType(100.0)) ? v : SampleType(0);
    }

    static SampleType outputClamp(SampleType v)
    {
        v = sanitize(v);
        return static_cast<SampleType>(clampTo(static_cast<double>(v),
                                               -kOutputCeiling, kOutputCeiling));
    }

    static SampleType softClip(SampleType v)
    {
        return static_cast<SampleType>(0.5 * std::tanh(2.0 * static_cast<double>(v)));
    }

    SampleType dcBlock(SampleType x, int channel,
                       std::array<SampleType, 2>& prevX,
                       std::array<SampleType, 2>& prevY)
    {
        const SampleType y = sanitize(x - prevX[channel]
                                     + static_cast<SampleType>(dcR_) * prevY[channel]);
        prevX[channel] = x;
        prevY[channel] = y;
        return y;
    }

    SampleType readLinear(const std::vector<SampleType>& buffer, double pos) const
    {
        int i0 = static_cast<int>(pos);
        if (i0 < 0)
            i0 = 0;
        if (i0 >= bufferSize_)
            i0 = bufferSize_ - 1;
        const double f = pos - static_cast<double>(i0);
        int i1 = i0 + 1;
        if (i1 >= bufferSize_)
            i1 = 0;
        return static_cast<SampleType>(static_cast<double>(buffer[i0])
                                       + (static_cast<double>(buffer[i1])
                                          - static_cast<double>(buffer[i0])) * f);
    }

    void buildWindowTable()
    {
        for (int i = 0; i <= kWindowTableSize; ++i)
        {
            const double phase = static_cast<double>(i) / static_cast<double>(kWindowTableSize);
            windowTable_[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * phase);
        }
    }

    void updateRampTargets()
    {
        const double rampSamples = kRampSeconds * sampleRate_;
        rampSize_.setTarget(target_.sizeMs, rampSamples);
        rampDensity_.setTarget(target_.density, rampSamples);
        rampTime_.setTarget(target_.timeMs, rampSamples);
        rampPitch_.setTarget(target_.pitchSemi, rampSamples);
        rampSpray_.setTarget(target_.spray, rampSamples);
        rampSpread_.setTarget(target_.spread, rampSamples);
        rampDamp_.setTarget(target_.damp, rampSamples);
        rampFeedback_.setTarget(target_.feedback, rampSamples);
        rampMix_.setTarget(target_.mix, rampSamples);
    }

    void snapRamps()
    {
        rampSize_.snap(target_.sizeMs);
        rampDensity_.snap(target_.density);
        rampTime_.snap(target_.timeMs);
        rampPitch_.snap(target_.pitchSemi);
        rampSpray_.snap(target_.spray);
        rampSpread_.snap(target_.spread);
        rampDamp_.snap(target_.damp);
        rampFeedback_.snap(target_.feedback);
        rampMix_.snap(target_.mix);
    }

    double randomDouble()
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<double>(rng_ & 0x00FFFFFFu) / 16777216.0;
    }

    void spawn(double sizeSamples, double timeSamples, double spraySamples,
               double rate, double amp, double spread)
    {
        int slot = -1;
        for (int i = 0; i < kMaxGrains; ++i)
        {
            if (!grains_[i].active)
            {
                slot = i;
                break;
            }
        }
        if (slot < 0)
            return;

        auto& grain = grains_[slot];
        const double jitter = (randomDouble() * 2.0 - 1.0) * spraySamples;
        const double pan = (randomDouble() * 2.0 - 1.0) * spread;

        grain.active = true;
        grain.age = 0.0;
        grain.length = std::max(1.0, sizeSamples);
        grain.pos = wrapPos(static_cast<double>(writePos_) - timeSamples + jitter);
        grain.rate = rate;
        grain.amp = amp;

        const double angle = (pan + 1.0) * kPi * 0.25;
        grain.gainL = std::cos(angle);
        grain.gainR = std::sin(angle);

        ++activeGrains_;
    }

    double wrapPos(double pos) const
    {
        pos = std::fmod(pos, posLimit_);
        if (pos < 0.0)
            pos += posLimit_;
        return pos;
    }

    double sampleRate_ = 44100.0;
    int bufferSize_ = 0;
    double posLimit_ = 1.0;
    int writePos_ = 0;
    double dcR_ = 0.0;
    double dampCoef_ = 0.0;
    int coeffTick_ = 16;
    double samplesToNextSpawn_ = 0.0;
    uint32_t rng_ = kRngSeed;
    int activeGrains_ = 0;

    Params target_;

    Ramp rampSize_;
    Ramp rampDensity_;
    Ramp rampTime_;
    Ramp rampPitch_;
    Ramp rampSpray_;
    Ramp rampSpread_;
    Ramp rampDamp_;
    Ramp rampFeedback_;
    Ramp rampMix_;

    std::array<std::vector<SampleType>, 2> buffer_;
    std::array<Grain, kMaxGrains> grains_;
    std::array<double, kWindowTableSize + 1> windowTable_ {};

    std::array<SampleType, 2> wetDcPrevX_ {};
    std::array<SampleType, 2> wetDcPrevY_ {};
    std::array<SampleType, 2> fbDcPrevX_ {};
    std::array<SampleType, 2> fbDcPrevY_ {};
    std::array<SampleType, 2> dampState_ {};
};

} // namespace Korn
