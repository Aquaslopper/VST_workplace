#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kNumFdnLines = 16;
    static constexpr int kNumEarlyTaps = 24;
    static constexpr int kNumDiffusers = 4;
    static constexpr int kNumCards = 12;
    static constexpr int kScopeSize = 96;

    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 20.0; }
    bool supportsDoublePrecisionProcessing() const override { return true; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Parameter accessors for custom editor (message thread reads/writes via host API).
    juce::AudioParameterFloat*  paramPreDelay   = nullptr;
    juce::AudioParameterFloat*  paramEarlyLevel = nullptr;
    juce::AudioParameterFloat*  paramEdge       = nullptr;
    juce::AudioParameterFloat*  paramWash       = nullptr;
    juce::AudioParameterFloat*  paramDecay      = nullptr;
    juce::AudioParameterFloat*  paramSize       = nullptr;
    juce::AudioParameterFloat*  paramDampHigh   = nullptr;
    juce::AudioParameterFloat*  paramDampMid    = nullptr;
    juce::AudioParameterFloat*  paramDampLow    = nullptr;
    juce::AudioParameterFloat*  paramPigment    = nullptr;
    juce::AudioParameterFloat*  paramModDepth   = nullptr;
    juce::AudioParameterFloat*  paramModRate    = nullptr;
    juce::AudioParameterFloat*  paramMix        = nullptr;
    juce::AudioParameterChoice* paramCard       = nullptr;
    juce::AudioParameterBool*   paramActive     = nullptr;

    // Telemetry for the editor's live tail/stereo display (relaxed atomics, never blocks).
    float getTailScopeSample(int index) const noexcept
    {
        if (index < 0 || index >= kScopeSize) return 0.0f;
        return tailScope[static_cast<size_t>(index)].load(std::memory_order_relaxed);
    }

    float getOutputPeakL() const noexcept { return outputPeakL.load(std::memory_order_relaxed); }
    float getOutputPeakR() const noexcept { return outputPeakR.load(std::memory_order_relaxed); }
    double getPreparedSampleRate() const noexcept { return currentSampleRate.load(std::memory_order_relaxed); }

private:
    struct RingBuffer
    {
        std::vector<float> data;
        int writePos = 0;
        int mask = 0;

        void allocate(int minSamples)
        {
            int size = 64;
            while (size < minSamples + 16)
                size <<= 1;
            data.assign(static_cast<size_t>(size), 0.0f);
            mask = size - 1;
            writePos = 0;
        }

        void clear()
        {
            std::fill(data.begin(), data.end(), 0.0f);
            writePos = 0;
        }

        inline void push(float x) noexcept
        {
            data[static_cast<size_t>(writePos)] = x;
            writePos = (writePos + 1) & mask;
        }

        inline double readLinear(double delaySamples) const noexcept
        {
            const double maxD = static_cast<double>(mask - 4);
            const double d = delaySamples < 1.0 ? 1.0 : (delaySamples > maxD ? maxD : delaySamples);
            const int i0 = static_cast<int>(d);
            const double frac = d - static_cast<double>(i0);
            const int p0 = (writePos - i0) & mask;
            const int p1 = (p0 - 1) & mask;
            const double s0 = static_cast<double>(data[static_cast<size_t>(p0)]);
            const double s1 = static_cast<double>(data[static_cast<size_t>(p1)]);
            return s0 + frac * (s1 - s0);
        }

        // 4-point Catmull-Rom cubic fractional-delay interpolation with state ceiling clamp.
        inline double readCubic(double delaySamples) const noexcept
        {
            const double maxD = static_cast<double>(mask - 6);
            const double d = delaySamples < 2.0 ? 2.0 : (delaySamples > maxD ? maxD : delaySamples);
            const int i0 = static_cast<int>(d);
            const double t = d - static_cast<double>(i0);
            const int p0 = (writePos - i0) & mask;
            const int pm1 = (p0 + 1) & mask;
            const int p1  = (p0 - 1) & mask;
            const int p2  = (p0 - 2) & mask;

            const double ym1 = static_cast<double>(data[static_cast<size_t>(pm1)]);
            const double y0  = static_cast<double>(data[static_cast<size_t>(p0)]);
            const double y1  = static_cast<double>(data[static_cast<size_t>(p1)]);
            const double y2  = static_cast<double>(data[static_cast<size_t>(p2)]);

            const double c0 = y0;
            const double c1 = 0.5 * (y1 - ym1);
            const double c2 = ym1 - 2.5 * y0 + 2.0 * y1 - 0.5 * y2;
            const double c3 = 0.5 * (y2 - ym1) + 1.5 * (y0 - y1);
            const double out = ((c3 * t + c2) * t + c1) * t + c0;
            return out < -2.0 ? -2.0 : (out > 2.0 ? 2.0 : out);
        }
    };

    struct DcBlocker
    {
        double x1 = 0.0;
        double y1 = 0.0;
        double r  = 0.997;

        void setSampleRate(double sr) noexcept
        {
            const double fc = 15.0;
            const double w = 6.283185307179586 * fc / (sr > 1.0 ? sr : 44100.0);
            r = 1.0 / (1.0 + w);
            if (r < 0.9) r = 0.9;
            if (r > 0.9999) r = 0.9999;
        }

        void reset() noexcept { x1 = 0.0; y1 = 0.0; }

        inline double process(double x) noexcept
        {
            double y = x - x1 + r * y1;
            if (y < -2.0) y = -2.0;
            else if (y > 2.0) y = 2.0;
            x1 = x;
            y1 = y;
            return y;
        }
    };

    // 3-band strictly attenuating in-loop damping network (120 Hz low, 1 kHz mid, 8 kHz high).
    struct ThreeBandDamper
    {
        double lpLow = 0.0;
        double lpHigh = 0.0;
        double aLow = 0.02;
        double aHigh = 0.5;

        void setSampleRate(double sr) noexcept
        {
            const double safeSr = sr > 1.0 ? sr : 44100.0;
            const double fcLow = juce::jmin(120.0, 0.45 * safeSr);
            const double fcHigh = juce::jmin(8000.0, 0.45 * safeSr);
            aLow  = 1.0 - std::exp(-6.283185307179586 * fcLow / safeSr);
            aHigh = 1.0 - std::exp(-6.283185307179586 * fcHigh / safeSr);
        }

        void reset() noexcept { lpLow = 0.0; lpHigh = 0.0; }

        inline double process(double x, double gLow, double gMid, double gHigh) noexcept
        {
            lpLow += aLow * (x - lpLow);
            if (lpLow < -2.0) lpLow = -2.0;
            else if (lpLow > 2.0) lpLow = 2.0;

            lpHigh += aHigh * (x - lpHigh);
            if (lpHigh < -2.0) lpHigh = -2.0;
            else if (lpHigh > 2.0) lpHigh = 2.0;

            const double lowBand  = lpLow;
            const double midBand  = lpHigh - lpLow;
            const double highBand = x - lpHigh;

            // All gains are in (0, 1], so the weighted sum never boosts.
            double y = gLow * lowBand + gMid * midBand + gHigh * highBand;
            if (y < -2.0) y = -2.0;
            else if (y > 2.0) y = 2.0;
            return y;
        }
    };

    template <typename Sample>
    void processInternal(juce::AudioBuffer<Sample>& buffer) noexcept;

    void resetDspState() noexcept;
    void resetSmoothers() noexcept;

    double sr = 44100.0;
    std::atomic<double> currentSampleRate { 44100.0 };

    // Stage I: Pre-Delay & 24-tap Early Reflections
    std::array<RingBuffer, 2> preDelayLine;
    std::array<RingBuffer, 2> earlyLine;
    std::array<double, 2> earlyLpState { 0.0, 0.0 };

    // Stage II: 4-stage Schroeder All-Pass Diffuser per stereo channel
    std::array<std::array<RingBuffer, kNumDiffusers>, 2> diffuserLines;
    std::array<std::array<int, kNumDiffusers>, 2> diffuserLengths {};

    // Stage II–IV: 16-Channel FDN
    std::array<RingBuffer, kNumFdnLines> fdnLines;
    std::array<DcBlocker, kNumFdnLines> fdnDc;
    std::array<ThreeBandDamper, kNumFdnLines> fdnDamper;
    std::array<double, kNumFdnLines> fdnDelaySmooth {};
    std::array<double, kNumFdnLines> lfoPhase {};
    std::array<double, kNumFdnLines> lfoDriftPhase {};

    // Parameter smoothers (20 ms ramps, double precision)
    juce::SmoothedValue<double> smPreDelaySamples;
    juce::SmoothedValue<double> smEarlyGain;
    juce::SmoothedValue<double> smEdgeCoeff;
    juce::SmoothedValue<double> smWash;
    juce::SmoothedValue<double> smDecaySec;
    juce::SmoothedValue<double> smSize;
    juce::SmoothedValue<double> smDampHigh;
    juce::SmoothedValue<double> smDampMid;
    juce::SmoothedValue<double> smDampLow;
    juce::SmoothedValue<double> smPigment;
    juce::SmoothedValue<double> smModDepth;
    juce::SmoothedValue<double> smModRate;
    juce::SmoothedValue<double> smMix;
    juce::SmoothedValue<double> smCrossFeed;
    juce::SmoothedValue<double> smActive;

    // UI telemetry
    std::array<std::atomic<float>, kScopeSize> tailScope {};
    int scopeWriteIdx = 0;
    int scopeDecimCounter = 0;
    std::atomic<float> outputPeakL { 0.0f };
    std::atomic<float> outputPeakR { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
