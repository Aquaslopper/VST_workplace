#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

template <typename Sample>
class XenomorphDelayDSP
{
public:
    struct Params
    {
        double timeMs = 350.0;
        double feedback = 0.45; // 0.0 to 1.0 (never > 1.0)
        double mix = 0.50;      // 0.0 to 1.0
        double bioWarp = 0.35;  // 0.0 to 1.0
        double exo = 0.25;      // 0.0 to 1.0
        double acid = 0.20;     // 0.0 to 1.0
        double dampingHz = 6000.0;
        double spread = 0.50;   // 0.0 to 1.0
    };

    XenomorphDelayDSP() = default;

    void prepare(double sampleRate, int numChannels = 2)
    {
        fs = std::max(8000.0, sampleRate);
        channels = std::max(1, numChannels);

        // Max 2000 ms + modulation margin
        const auto maxDelaySec = 2.25;
        bufferLength = static_cast<size_t>(std::ceil(fs * maxDelaySec)) + 16;

        channelStates.assign(static_cast<size_t>(channels), ChannelState {});
        for (auto& state : channelStates)
            state.buffer.assign(bufferLength, Sample(0));

        const double twoPi = 2.0 * 3.14159265358979323846;
        // 1st-order LP smoothing for delay time (~20 Hz)
        timeSmoothCoeff = 1.0 - std::exp(-twoPi * 20.0 / fs);
        // 1st-order HP DC blocker inside feedback loop (~15 Hz)
        dcCoeff = std::exp(-twoPi * 15.0 / fs);

        lfoPhaseA = 0.0;
        lfoPhaseB = 0.0;
        ringPhase = 0.0;
        reset();
    }

    void reset()
    {
        for (auto& state : channelStates)
        {
            std::fill(state.buffer.begin(), state.buffer.end(), Sample(0));
            state.writePos = 0;
            state.smoothedDelaySamples = fs * 0.35;
            state.dcPrevIn = 0.0;
            state.dcPrevOut = 0.0;
            state.dampState = 0.0;
            state.prevLoopOut = 0.0;
        }
        lfoPhaseA = 0.0;
        lfoPhaseB = 0.0;
        ringPhase = 0.0;
    }

    // Processes one frame across up to `channels` channels in-place.
    void processFrame(Sample* const* channelData, int numChannels, const Params& p)
    {
        if (bufferLength == 0 || numChannels <= 0)
            return;

        const int activeChannels = std::min(numChannels, channels);
        const double twoPi = 2.0 * 3.14159265358979323846;

        // Advance organic dual-rate LFOs for Bio-Warp
        lfoPhaseA += twoPi * 0.37 / fs;
        if (lfoPhaseA >= twoPi) lfoPhaseA -= twoPi;
        lfoPhaseB += twoPi * 1.13 / fs;
        if (lfoPhaseB >= twoPi) lfoPhaseB -= twoPi;

        const double warpWave = 0.65 * std::sin(lfoPhaseA) + 0.35 * std::sin(lfoPhaseB);

        // Metallic ring-mod carrier for Exoskeleton (slowly breathing alien frequency)
        const double ringFreq = 68.0 + 42.0 * std::sin(lfoPhaseA * 0.5) + 180.0 * clamp01(p.exo);
        ringPhase += twoPi * ringFreq / fs;
        if (ringPhase >= twoPi) ringPhase -= twoPi;
        const double ringMod = std::sin(ringPhase);

        const double fb = clamp01(p.feedback);
        const double mix = clamp01(p.mix);
        const double bioWarp = clamp01(p.bioWarp);
        const double exo = clamp01(p.exo);
        const double acid = clamp01(p.acid);
        const double spread = clamp01(p.spread);

        const double baseDelaySamples = std::clamp(p.timeMs * 0.001 * fs, 1.0, static_cast<double>(bufferLength - 8));
        const double maxCutoff = fs * 0.45;
        const double dampHz = std::clamp(p.dampingHz, 200.0, maxCutoff);
        const double dampCoeff = 1.0 - std::exp(-twoPi * dampHz / fs);

        // Gather dry inputs & previous loop outputs for stereo cross-feed
        double drySamples[2] = { 0.0, 0.0 };
        double wetOutputs[2] = { 0.0, 0.0 };
        const int pairCount = std::min(activeChannels, 2);
        for (int ch = 0; ch < pairCount; ++ch)
            drySamples[ch] = sanitize(static_cast<double>(channelData[ch][0]));

        for (int ch = 0; ch < activeChannels; ++ch)
        {
            auto& state = channelStates[static_cast<size_t>(ch)];
            const double inSample = (ch < 2) ? drySamples[ch] : sanitize(static_cast<double>(channelData[ch][0]));

            // Stereo spread offsets the right channel delay time & modulates LFO polarity
            const double chSign = (ch == 1) ? -1.0 : 1.0;
            const double spreadOffsetSamples = (ch == 1) ? (spread * 0.14 * baseDelaySamples) : 0.0;
            const double warpOffsetSamples = bioWarp * 0.018 * fs * (warpWave * chSign);
            const double targetDelay = std::clamp(baseDelaySamples + spreadOffsetSamples + warpOffsetSamples,
                                                  1.0, static_cast<double>(bufferLength - 8));

            state.smoothedDelaySamples += timeSmoothCoeff * (targetDelay - state.smoothedDelaySamples);

            // 1. Read from ring buffer with linear interpolation (never boosts amplitude)
            double readPos = static_cast<double>(state.writePos) - state.smoothedDelaySamples;
            while (readPos < 0.0)
                readPos += static_cast<double>(bufferLength);

            const auto idx0 = static_cast<size_t>(readPos) % bufferLength;
            const auto idx1 = (idx0 + 1) % bufferLength;
            const double frac = readPos - std::floor(readPos);
            double delayed = (1.0 - frac) * static_cast<double>(state.buffer[idx0])
                           + frac * static_cast<double>(state.buffer[idx1]);
            delayed = sanitize(delayed);

            // 2. 1st-order highpass DC blocker inside the feedback loop (~15 Hz)
            const double dcOut = delayed - state.dcPrevIn + dcCoeff * state.dcPrevOut;
            state.dcPrevIn = delayed;
            state.dcPrevOut = sanitize(dcOut);

            // 3. 1st-order lowpass damping filter inside the loop
            state.dampState += dampCoeff * (state.dcPrevOut - state.dampState);
            state.dampState = sanitize(state.dampState);
            double loopSig = state.dampState;

            // 4. Biomechanical loop textures (Exoskeleton ring-mod + Acid asymmetric shaper)
            if (exo > 0.0001)
            {
                const double metallic = loopSig * ringMod;
                loopSig = loopSig * (1.0 - 0.65 * exo) + metallic * (0.65 * exo);
            }

            if (acid > 0.0001)
            {
                const double drive = 1.0 + 3.0 * acid;
                const double bias = 0.12 * acid;
                const double shaped = std::tanh(loopSig * drive + bias) - std::tanh(bias);
                loopSig = loopSig * (1.0 - acid) + shaped * acid;
            }

            loopSig = sanitize(loopSig);

            // Subtle bounded stereo cross-feed from opposite channel's previous loop output
            double cross = 0.0;
            if (activeChannels >= 2 && ch < 2)
                cross = channelStates[static_cast<size_t>(1 - ch)].prevLoopOut * (0.25 * spread);

            // 5. Soft-clip the feedback product (`delayed * feedback`)
            constexpr double clipCeiling = 0.5;
            const double rawFeedback = (loopSig + cross) * fb;
            const double clippedFeedback = clipCeiling * std::tanh(rawFeedback / clipCeiling);

            state.prevLoopOut = sanitize(clippedFeedback);

            // 6. Sum with input and write back to the ring buffer
            const double toWrite = sanitize(inSample + clippedFeedback);
            state.buffer[state.writePos] = static_cast<Sample>(toWrite);
            state.writePos = (state.writePos + 1) % bufferLength;

            if (ch < 2)
                wetOutputs[ch] = loopSig;
            else
                channelData[ch][0] = static_cast<Sample>(safetyClamp(inSample * (1.0 - mix) + loopSig * mix));
        }

        for (int ch = 0; ch < pairCount; ++ch)
        {
            const double outSample = drySamples[ch] * (1.0 - mix) + wetOutputs[ch] * mix;
            channelData[ch][0] = static_cast<Sample>(safetyClamp(outSample));
        }
    }

private:
    struct ChannelState
    {
        std::vector<Sample> buffer;
        size_t writePos = 0;
        double smoothedDelaySamples = 0.0;
        double dcPrevIn = 0.0;
        double dcPrevOut = 0.0;
        double dampState = 0.0;
        double prevLoopOut = 0.0;
    };

    static double clamp01(double v) noexcept
    {
        return std::clamp(v, 0.0, 1.0);
    }

    // /fp:fast-safe sanitization
    static double sanitize(double v) noexcept
    {
        return (v >= -100.0 && v <= 100.0) ? v : 0.0;
    }

    // Final hard safety clamp at [-2.0, 2.0] (+6 dBFS)
    static double safetyClamp(double v) noexcept
    {
        if (!(v >= -100.0 && v <= 100.0))
            return 0.0;
        return std::clamp(v, -2.0, 2.0);
    }

    double fs = 44100.0;
    int channels = 2;
    size_t bufferLength = 0;
    double timeSmoothCoeff = 0.002;
    double dcCoeff = 0.998;
    double lfoPhaseA = 0.0;
    double lfoPhaseB = 0.0;
    double ringPhase = 0.0;
    std::vector<ChannelState> channelStates;
};
