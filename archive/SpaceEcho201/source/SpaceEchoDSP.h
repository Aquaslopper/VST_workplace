#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace space_echo
{
struct ModeConfig
{
    bool head1;
    bool head2;
    bool head3;
    bool reverb;
};

inline constexpr std::array<ModeConfig, 12> kModeTable {{
    { true,  false, false, false }, // Mode 1:  Head 1
    { false, true,  false, false }, // Mode 2:  Head 2
    { false, false, true,  false }, // Mode 3:  Head 3
    { false, true,  true,  false }, // Mode 4:  Head 2 + 3
    { true,  false, false, true  }, // Mode 5:  Head 1 + Reverb
    { false, true,  false, true  }, // Mode 6:  Head 2 + Reverb
    { false, false, true,  true  }, // Mode 7:  Head 3 + Reverb
    { true,  true,  false, true  }, // Mode 8:  Head 1 + 2 + Reverb
    { false, true,  true,  true  }, // Mode 9:  Head 2 + 3 + Reverb
    { true,  false, true,  true  }, // Mode 10: Head 1 + 3 + Reverb
    { true,  true,  true,  true  }, // Mode 11: Head 1 + 2 + 3 + Reverb
    { false, false, false, true  }  // Mode 12: Reverb Only
}};

template <typename SampleType>
class SpaceEchoDSP final
{
public:
    struct Params
    {
        int modeIndex = 7;          // 0..11 (RE-201 Modes 1..12)
        double repeatRate = 0.45;   // 0..1 (tape motor speed)
        double intensity = 0.42;    // 0..1.10 (feedback, >0.9 self-oscillates)
        double echoVol = 0.65;      // 0..1
        double reverbVol = 0.38;    // 0..1
        double bassDb = 0.0;        // -12..+12 dB
        double trebleDb = 0.0;      // -12..+12 dB
        double inputDrive = 0.35;   // 0..1
        double tapeAge = 0.30;      // 0..1 (wow/flutter & HF wear)
        bool directDry = true;      // false = 100% wet kill-dry
    };

    void prepare(double newSampleRate, int maxChannels)
    {
        sampleRate = std::max(8000.0, newSampleRate);
        const int channels = std::clamp(maxChannels, 1, 2);

        // Pre-allocate 2.5 seconds of tape loop buffer per channel (no processBlock allocs)
        tapeBufferSize = static_cast<int>(std::ceil(sampleRate * 2.5)) + 16;
        for (int ch = 0; ch < 2; ++ch)
            tapeBuffer[static_cast<std::size_t>(ch)].assign(static_cast<std::size_t>(tapeBufferSize), SampleType(0));

        // Pre-allocate spring reverb tank buffers
        const double srScale = sampleRate / 44100.0;
        springPreDelayLen = std::max(8, static_cast<int>(std::round(0.014 * sampleRate)));
        springPreDelay.assign(static_cast<std::size_t>(springPreDelayLen), SampleType(0));

        constexpr std::array<int, 4> kAllpassBase {{ 142, 211, 307, 419 }};
        constexpr std::array<int, 4> kTankBase {{ 1291, 1637, 1933, 2347 }};

        for (std::size_t i = 0; i < 4; ++i)
        {
            apLen[i] = std::max(8, static_cast<int>(std::round(kAllpassBase[i] * srScale)));
            apBuf[i].assign(static_cast<std::size_t>(apLen[i]), SampleType(0));
            apIdx[i] = 0;

            tankLen[i] = std::max(16, static_cast<int>(std::round(kTankBase[i] * srScale)));
            tankBuf[i].assign(static_cast<std::size_t>(tankLen[i]), SampleType(0));
            tankIdx[i] = 0;
            tankLp[i] = SampleType(0);
            tankHp[i] = SampleType(0);
        }

        // Smoothing coefficients
        const double motorTau = 0.11; // 110ms capstan inertia
        motorCoeff = static_cast<SampleType>(1.0 - std::exp(-1.0 / (motorTau * sampleRate)));
        paramCoeff = static_cast<SampleType>(1.0 - std::exp(-1.0 / (0.015 * sampleRate)));
        vuAttack = static_cast<SampleType>(1.0 - std::exp(-1.0 / (0.012 * sampleRate)));
        vuRelease = static_cast<SampleType>(1.0 - std::exp(-1.0 / (0.280 * sampleRate)));

        (void) channels;
        reset();
    }

    void reset()
    {
        for (auto& buf : tapeBuffer)
            std::fill(buf.begin(), buf.end(), SampleType(0));

        writePos = 0;
        feedbackSample = { SampleType(0), SampleType(0) };
        fbDcPrevIn = { SampleType(0), SampleType(0) };
        fbDcPrevOut = { SampleType(0), SampleType(0) };
        fbLpState = { SampleType(0), SampleType(0) };

        bassShelf.reset();
        trebleShelf.reset();

        std::fill(springPreDelay.begin(), springPreDelay.end(), SampleType(0));
        springPreDelayIdx = 0;

        for (std::size_t i = 0; i < 4; ++i)
        {
            std::fill(apBuf[i].begin(), apBuf[i].end(), SampleType(0));
            apIdx[i] = 0;
            std::fill(tankBuf[i].begin(), tankBuf[i].end(), SampleType(0));
            tankIdx[i] = 0;
            tankLp[i] = SampleType(0);
            tankHp[i] = SampleType(0);
        }

        currentDelaySamples = static_cast<SampleType>(0.145 * sampleRate);
        smoothedIntensity = SampleType(0.42);
        smoothedEchoVol = SampleType(0.65);
        smoothedReverbVol = SampleType(0.38);
        smoothedDrive = SampleType(0.35);
        smoothedAge = SampleType(0.30);

        wowPhase = 0.0;
        flutterPhase = 0.0;
        noiseState = 0x52453230u;

        vuMeterEnv = SampleType(0);
        peakHold = false;
        lastBassDb = 999.0;
        lastTrebleDb = 999.0;
    }

    void process(SampleType* const* channelData, int numChannels, int numSamples, const Params& p)
    {
        if (numChannels <= 0 || numSamples <= 0 || tapeBufferSize <= 8)
            return;

        const int modeIdx = std::clamp(p.modeIndex, 0, 11);
        const auto mode = kModeTable[static_cast<std::size_t>(modeIdx)];

        // RE-201 base Head 1 time: fast (60ms) -> slow (245ms)
        const double clampedRate = std::clamp(p.repeatRate, 0.0, 1.0);
        const double targetDelayMs = 245.0 - clampedRate * 185.0;
        const SampleType targetDelaySamples = static_cast<SampleType>(targetDelayMs * 0.001 * sampleRate);

        const SampleType targetIntensity = static_cast<SampleType>(std::clamp(p.intensity, 0.0, 1.12));
        const SampleType targetEchoVol = static_cast<SampleType>(std::clamp(p.echoVol, 0.0, 1.0));
        const SampleType targetReverbVol = static_cast<SampleType>(std::clamp(p.reverbVol, 0.0, 1.0));
        const SampleType targetDrive = static_cast<SampleType>(std::clamp(p.inputDrive, 0.0, 1.0));
        const SampleType targetAge = static_cast<SampleType>(std::clamp(p.tapeAge, 0.0, 1.0));

        // Update Baxandall-style tone shelves only when changed
        if (std::abs(p.bassDb - lastBassDb) > 1.0e-4)
        {
            bassShelf.setLowShelf(sampleRate, 180.0, 0.707, p.bassDb);
            lastBassDb = p.bassDb;
        }
        if (std::abs(p.trebleDb - lastTrebleDb) > 1.0e-4)
        {
            trebleShelf.setHighShelf(sampleRate, 3200.0, 0.707, p.trebleDb);
            lastTrebleDb = p.trebleDb;
        }

        const double wowInc = (2.0 * kPi * 0.67) / sampleRate;
        const double flutterInc = (2.0 * kPi * 5.63) / sampleRate;
        const SampleType dcCoeff = static_cast<SampleType>(1.0 - (2.0 * kPi * 92.0 / sampleRate));
        const SampleType springLpCoeff = static_cast<SampleType>(1.0 - std::exp(-2.0 * kPi * 3800.0 / sampleRate));
        const SampleType springHpCoeff = static_cast<SampleType>(1.0 - std::exp(-2.0 * kPi * 135.0 / sampleRate));

        const int activeChannels = std::min(numChannels, 2);
        bool blockPeak = false;

        for (int n = 0; n < numSamples; ++n)
        {
            // Smooth parameters & capstan tape motor speed
            currentDelaySamples += motorCoeff * (targetDelaySamples - currentDelaySamples);
            smoothedIntensity += paramCoeff * (targetIntensity - smoothedIntensity);
            smoothedEchoVol += paramCoeff * (targetEchoVol - smoothedEchoVol);
            smoothedReverbVol += paramCoeff * (targetReverbVol - smoothedReverbVol);
            smoothedDrive += paramCoeff * (targetDrive - smoothedDrive);
            smoothedAge += paramCoeff * (targetAge - smoothedAge);

            // Tape wow & flutter LFOs
            wowPhase += wowInc;
            if (wowPhase >= 2.0 * kPi) wowPhase -= 2.0 * kPi;
            flutterPhase += flutterInc;
            if (flutterPhase >= 2.0 * kPi) flutterPhase -= 2.0 * kPi;

            const double modRaw = 0.65 * std::sin(wowPhase) + 0.35 * std::sin(flutterPhase);
            const SampleType modDepth = static_cast<SampleType>((0.00025 + 0.0024 * static_cast<double>(smoothedAge)) * sampleRate);
            const SampleType delayMod = static_cast<SampleType>(modRaw) * modDepth;

            // Tape oxide & head-gap HF roll-off (fresh 6.2kHz -> worn 2.1kHz)
            const double cutoffHz = 6200.0 - 4100.0 * static_cast<double>(smoothedAge);
            const SampleType tapeLpCoeff = static_cast<SampleType>(1.0 - std::exp(-2.0 * kPi * cutoffHz / sampleRate));

            // Preamp gain (0.4x to 3.2x)
            const SampleType preampGain = SampleType(0.4) + smoothedDrive * SampleType(2.8);
            const SampleType echoGain = smoothedEchoVol * smoothedEchoVol * SampleType(1.45);
            const SampleType revGain = smoothedReverbVol * smoothedReverbVol * SampleType(0.95);

            // Subtle tape hiss proportional to tape age
            const SampleType hissLevel = smoothedAge * SampleType(0.00018);

            SampleType monoToSpring = SampleType(0);
            std::array<SampleType, 2> drivenIn {{ SampleType(0), SampleType(0) }};
            std::array<SampleType, 2> echoOut {{ SampleType(0), SampleType(0) }};

            // Authentic uneven RE-201 head spacing ratios
            const SampleType d1 = std::max(SampleType(4), currentDelaySamples * SampleType(1.00) + delayMod);
            const SampleType d2 = std::max(SampleType(4), currentDelaySamples * SampleType(1.93) + delayMod * SampleType(1.15));
            const SampleType d3 = std::max(SampleType(4), currentDelaySamples * SampleType(2.89) + delayMod * SampleType(1.25));

            for (int ch = 0; ch < activeChannels; ++ch)
            {
                const std::size_t c = static_cast<std::size_t>(ch);
                const SampleType rawIn = channelData[ch][n];

                // Track VU level & peak before output mix
                const SampleType preGainIn = rawIn * preampGain;
                const SampleType absLvl = std::abs(preGainIn);
                if (absLvl > SampleType(0.94))
                    blockPeak = true;

                const SampleType vuCoeff = (absLvl > vuMeterEnv) ? vuAttack : vuRelease;
                vuMeterEnv += vuCoeff * (absLvl - vuMeterEnv);

                // Asymmetric JFET / magnetic tape preamp saturation
                const SampleType biased = preGainIn + SampleType(0.045) * preGainIn * preGainIn;
                const SampleType satIn = std::tanh(biased);
                drivenIn[c] = satIn;

                // Read 3 playback heads with cubic Hermite interpolation
                const SampleType h1 = mode.head1 ? readTapeCubic(c, d1) : SampleType(0);
                const SampleType h2 = mode.head2 ? readTapeCubic(c, d2) : SampleType(0);
                const SampleType h3 = mode.head3 ? readTapeCubic(c, d3) : SampleType(0);

                const int activeHeadCount = (mode.head1 ? 1 : 0) + (mode.head2 ? 1 : 0) + (mode.head3 ? 1 : 0);
                const SampleType headNorm = activeHeadCount > 1
                    ? SampleType(1) / std::sqrt(static_cast<SampleType>(activeHeadCount))
                    : SampleType(1);

                const SampleType headSum = (h1 + h2 + h3) * headNorm;
                echoOut[c] = headSum;

                // Feedback path: DC-block -> tape HF loss -> soft magnetic saturation
                SampleType fb = headSum * smoothedIntensity;

                // High-pass DC & sub-rumble filter
                const SampleType dcOut = dcCoeff * (fbDcPrevOut[c] + fb - fbDcPrevIn[c]);
                fbDcPrevIn[c] = fb;
                fbDcPrevOut[c] = dcOut;

                // Tape head HF roll-off
                fbLpState[c] += tapeLpCoeff * (dcOut - fbLpState[c]);

                // Hysteresis soft-limiter stabilizes self-oscillation above 90%
                feedbackSample[c] = std::tanh(fbLpState[c] * SampleType(1.12)) / SampleType(1.12);

                monoToSpring += satIn + headSum * SampleType(0.35);
            }

            // Write to tape buffer with tiny stereo cross-bleed & tape hiss
            const SampleType noise = nextNoiseSample() * hissLevel;
            for (int ch = 0; ch < activeChannels; ++ch)
            {
                const std::size_t c = static_cast<std::size_t>(ch);
                const std::size_t other = (activeChannels == 2) ? static_cast<std::size_t>(1 - ch) : c;
                const SampleType crossFb = feedbackSample[c] * SampleType(0.94) + feedbackSample[other] * SampleType(0.06);
                const SampleType toTape = std::tanh((drivenIn[c] + crossFb + noise) * SampleType(0.95));
                tapeBuffer[c][static_cast<std::size_t>(writePos)] = toTape;
            }

            if (++writePos >= tapeBufferSize)
                writePos = 0;

            // Spring reverb tank (driven by mono sum of input + subtle echo)
            SampleType springL = SampleType(0);
            SampleType springR = SampleType(0);
            if (mode.reverb)
            {
                monoToSpring /= static_cast<SampleType>(activeChannels);
                processSpringTank(monoToSpring * SampleType(0.55), springLpCoeff, springHpCoeff, springL, springR);
            }
            else
            {
                // Still decay tank silently so switching modes has no stuck click
                processSpringTank(SampleType(0), springLpCoeff, springHpCoeff, springL, springR);
            }

            // Apply Bass & Treble EQ to Echo bus + mix final output
            for (int ch = 0; ch < activeChannels; ++ch)
            {
                const std::size_t c = static_cast<std::size_t>(ch);
                SampleType eqEcho = bassShelf.process(c, echoOut[c]);
                eqEcho = trebleShelf.process(c, eqEcho);

                const SampleType revChan = (ch == 0) ? springL : springR;
                const SampleType dryRaw = channelData[ch][n];

                // Gentle DC filter on dry path not needed, just clean dry/wet mix
                const SampleType dryContribution = p.directDry
                    ? dryRaw * (SampleType(0.75) + smoothedDrive * SampleType(0.35))
                    : SampleType(0);

                SampleType out = dryContribution + eqEcho * echoGain + revChan * revGain;

                // Soft analog output ceiling
                out = std::tanh(out * SampleType(0.92)) / SampleType(0.92);
                channelData[ch][n] = out;
            }
        }

        peakHold = blockPeak;
    }

    float getVuNormalized() const noexcept
    {
        // Map linear level to VU meter travel (0 VU = 0.707, +3 VU = 1.0)
        const double level = std::max(1.0e-6, static_cast<double>(vuMeterEnv));
        const double db = 20.0 * std::log10(level);
        const double travel = std::pow(10.0, (db - 3.0) / 20.0);
        return static_cast<float>(std::clamp(travel, 0.0, 1.0));
    }

    bool isPeakOverload() const noexcept
    {
        return peakHold;
    }

private:
    static constexpr double kPi = 3.14159265358979323846;

    struct Biquad
    {
        std::array<SampleType, 2> z1 {{ SampleType(0), SampleType(0) }};
        std::array<SampleType, 2> z2 {{ SampleType(0), SampleType(0) }};
        SampleType b0 = SampleType(1), b1 = SampleType(0), b2 = SampleType(0);
        SampleType a1 = SampleType(0), a2 = SampleType(0);

        void reset()
        {
            z1 = { SampleType(0), SampleType(0) };
            z2 = { SampleType(0), SampleType(0) };
        }

        void setLowShelf(double sr, double freq, double q, double gainDb)
        {
            const double A = std::pow(10.0, gainDb / 40.0);
            const double w0 = 2.0 * kPi * freq / sr;
            const double cosw = std::cos(w0);
            const double sinw = std::sin(w0);
            const double alpha = sinw / (2.0 * q);
            const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;

            const double a0 = (A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha;
            b0 = static_cast<SampleType>((A * ((A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha)) / a0);
            b1 = static_cast<SampleType>((2.0 * A * ((A - 1.0) - (A + 1.0) * cosw)) / a0);
            b2 = static_cast<SampleType>((A * ((A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha)) / a0);
            a1 = static_cast<SampleType>((-2.0 * ((A - 1.0) + (A + 1.0) * cosw)) / a0);
            a2 = static_cast<SampleType>(((A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha) / a0);
        }

        void setHighShelf(double sr, double freq, double q, double gainDb)
        {
            const double A = std::pow(10.0, gainDb / 40.0);
            const double w0 = 2.0 * kPi * freq / sr;
            const double cosw = std::cos(w0);
            const double sinw = std::sin(w0);
            const double alpha = sinw / (2.0 * q);
            const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;

            const double a0 = (A + 1.0) - (A - 1.0) * cosw + twoSqrtAAlpha;
            b0 = static_cast<SampleType>((A * ((A + 1.0) + (A - 1.0) * cosw + twoSqrtAAlpha)) / a0);
            b1 = static_cast<SampleType>((-2.0 * A * ((A - 1.0) + (A + 1.0) * cosw)) / a0);
            b2 = static_cast<SampleType>((A * ((A + 1.0) + (A - 1.0) * cosw - twoSqrtAAlpha)) / a0);
            a1 = static_cast<SampleType>((2.0 * ((A - 1.0) - (A + 1.0) * cosw)) / a0);
            a2 = static_cast<SampleType>(((A + 1.0) - (A - 1.0) * cosw - twoSqrtAAlpha) / a0);
        }

        SampleType process(std::size_t ch, SampleType x) noexcept
        {
            const SampleType y = b0 * x + z1[ch];
            z1[ch] = b1 * x - a1 * y + z2[ch];
            z2[ch] = b2 * x - a2 * y;
            return y;
        }
    };

    SampleType readTapeCubic(std::size_t ch, SampleType delaySamples) const noexcept
    {
        const SampleType maxDelay = static_cast<SampleType>(tapeBufferSize - 4);
        const SampleType clamped = std::clamp(delaySamples, SampleType(2), maxDelay);

        const int intDelay = static_cast<int>(clamped);
        const SampleType frac = clamped - static_cast<SampleType>(intDelay);

        auto wrap = [this](int idx) noexcept -> int
        {
            int r = idx % tapeBufferSize;
            return (r < 0) ? (r + tapeBufferSize) : r;
        };

        const int base = writePos - intDelay;
        const SampleType y0 = tapeBuffer[ch][static_cast<std::size_t>(wrap(base + 1))];
        const SampleType y1 = tapeBuffer[ch][static_cast<std::size_t>(wrap(base))];
        const SampleType y2 = tapeBuffer[ch][static_cast<std::size_t>(wrap(base - 1))];
        const SampleType y3 = tapeBuffer[ch][static_cast<std::size_t>(wrap(base - 2))];

        // 4-point cubic Hermite interpolation
        const SampleType c0 = y1;
        const SampleType c1 = SampleType(0.5) * (y2 - y0);
        const SampleType c2 = y0 - SampleType(2.5) * y1 + SampleType(2.0) * y2 - SampleType(0.5) * y3;
        const SampleType c3 = SampleType(0.5) * (y3 - y0) + SampleType(1.5) * (y1 - y2);

        return ((c3 * frac + c2) * frac + c1) * frac + c0;
    }

    void processSpringTank(SampleType input, SampleType lpCoeff, SampleType hpCoeff, SampleType& outL, SampleType& outR) noexcept
    {
        // Pre-delay
        const SampleType pre = springPreDelay[static_cast<std::size_t>(springPreDelayIdx)];
        springPreDelay[static_cast<std::size_t>(springPreDelayIdx)] = input;
        if (++springPreDelayIdx >= springPreDelayLen)
            springPreDelayIdx = 0;

        // 4-stage cascaded dispersive allpass network (spring chirp)
        SampleType dispersed = pre;
        constexpr SampleType apG = SampleType(0.62);
        for (std::size_t i = 0; i < 4; ++i)
        {
            const std::size_t idx = static_cast<std::size_t>(apIdx[i]);
            const SampleType bufVal = apBuf[i][idx];
            const SampleType v = dispersed - apG * bufVal;
            dispersed = bufVal + apG * v;
            apBuf[i][idx] = v;
            if (++apIdx[i] >= apLen[i])
                apIdx[i] = 0;
        }

        // 4-line Hadamard FDN tank
        std::array<SampleType, 4> tOut {};
        for (std::size_t i = 0; i < 4; ++i)
        {
            const std::size_t idx = static_cast<std::size_t>(tankIdx[i]);
            SampleType s = tankBuf[i][idx];
            tankLp[i] += lpCoeff * (s - tankLp[i]);
            tankHp[i] += hpCoeff * (tankLp[i] - tankHp[i]);
            tOut[i] = tankLp[i] - tankHp[i];
        }

        // Normalized 4x4 Hadamard matrix * decay factor 0.78
        constexpr SampleType g = SampleType(0.5 * 0.78);
        const SampleType s0 = (tOut[0] + tOut[1] + tOut[2] + tOut[3]) * g;
        const SampleType s1 = (tOut[0] - tOut[1] + tOut[2] - tOut[3]) * g;
        const SampleType s2 = (tOut[0] + tOut[1] - tOut[2] - tOut[3]) * g;
        const SampleType s3 = (tOut[0] - tOut[1] - tOut[2] + tOut[3]) * g;

        const std::array<SampleType, 4> nextIn {{
            dispersed + s0,
            dispersed * SampleType(0.7) + s1,
            dispersed * SampleType(-0.7) + s2,
            dispersed + s3
        }};

        for (std::size_t i = 0; i < 4; ++i)
        {
            const std::size_t idx = static_cast<std::size_t>(tankIdx[i]);
            tankBuf[i][idx] = nextIn[i];
            if (++tankIdx[i] >= tankLen[i])
                tankIdx[i] = 0;
        }

        outL = (tOut[0] + tOut[2]) * SampleType(0.65);
        outR = (tOut[1] + tOut[3]) * SampleType(0.65);
    }

    SampleType nextNoiseSample() noexcept
    {
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        const double norm = static_cast<double>(noiseState & 0xFFFFu) / 32768.0 - 1.0;
        return static_cast<SampleType>(norm);
    }

    double sampleRate = 44100.0;
    int tapeBufferSize = 0;
    int writePos = 0;
    std::array<std::vector<SampleType>, 2> tapeBuffer;

    std::array<SampleType, 2> feedbackSample {};
    std::array<SampleType, 2> fbDcPrevIn {};
    std::array<SampleType, 2> fbDcPrevOut {};
    std::array<SampleType, 2> fbLpState {};

    Biquad bassShelf;
    Biquad trebleShelf;
    double lastBassDb = 999.0;
    double lastTrebleDb = 999.0;

    std::vector<SampleType> springPreDelay;
    int springPreDelayLen = 0;
    int springPreDelayIdx = 0;

    std::array<std::vector<SampleType>, 4> apBuf;
    std::array<int, 4> apLen {};
    std::array<int, 4> apIdx {};

    std::array<std::vector<SampleType>, 4> tankBuf;
    std::array<int, 4> tankLen {};
    std::array<int, 4> tankIdx {};
    std::array<SampleType, 4> tankLp {};
    std::array<SampleType, 4> tankHp {};

    SampleType motorCoeff = SampleType(0.001);
    SampleType paramCoeff = SampleType(0.005);
    SampleType vuAttack = SampleType(0.01);
    SampleType vuRelease = SampleType(0.001);

    SampleType currentDelaySamples = SampleType(6400);
    SampleType smoothedIntensity = SampleType(0.42);
    SampleType smoothedEchoVol = SampleType(0.65);
    SampleType smoothedReverbVol = SampleType(0.38);
    SampleType smoothedDrive = SampleType(0.35);
    SampleType smoothedAge = SampleType(0.30);

    double wowPhase = 0.0;
    double flutterPhase = 0.0;
    unsigned int noiseState = 0x52453230u;

    SampleType vuMeterEnv = SampleType(0);
    bool peakHold = false;
};
} // namespace space_echo
