#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kNumFdnLines = 16;
    static constexpr int kNumEarlyTaps = 24;
    static constexpr int kNumDiffuserStages = 4;
    static constexpr int kNumCards = 12;

    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    bool supportsDoublePrecisionProcessing() const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Parameter pointers (owned by AudioProcessor parameter tree; read-only access for custom editor)
    juce::AudioParameterFloat* getPreDelayParam() const noexcept   { return preDelayParam; }
    juce::AudioParameterFloat* getEarlyLevelParam() const noexcept { return earlyLevelParam; }
    juce::AudioParameterFloat* getEarlyEdgeParam() const noexcept  { return earlyEdgeParam; }
    juce::AudioParameterFloat* getWashParam() const noexcept       { return washParam; }
    juce::AudioParameterFloat* getDecayParam() const noexcept      { return decayParam; }
    juce::AudioParameterFloat* getSizeParam() const noexcept       { return sizeParam; }
    juce::AudioParameterFloat* getDampHighParam() const noexcept   { return dampHighParam; }
    juce::AudioParameterFloat* getDampMidParam() const noexcept    { return dampMidParam; }
    juce::AudioParameterFloat* getDampLowParam() const noexcept    { return dampLowParam; }
    juce::AudioParameterFloat* getHarmonicsParam() const noexcept  { return harmonicsParam; }
    juce::AudioParameterFloat* getModDepthParam() const noexcept   { return modDepthParam; }
    juce::AudioParameterFloat* getModRateParam() const noexcept    { return modRateParam; }
    juce::AudioParameterFloat* getDryParam() const noexcept        { return dryParam; }
    juce::AudioParameterFloat* getWetParam() const noexcept        { return wetParam; }
    juce::AudioParameterChoice* getCardAParam() const noexcept     { return cardAParam; }
    juce::AudioParameterChoice* getCardBParam() const noexcept     { return cardBParam; }
    juce::AudioParameterFloat* getCardMorphParam() const noexcept  { return cardMorphParam; }

    struct CardTopologySnapshot
    {
        std::array<double, kNumFdnLines> lineRatios {};
        double delayScale = 1.0;
        double matrixMix = 0.0;
        double washMult = 1.0;
        double erScale = 1.0;
        double dampHighOffset = 0.0;
        double dampLowOffset = 0.0;
        double modDepthMult = 1.0;
    };

    float getFdnChannelEnergy(int channel) const noexcept
    {
        if (channel < 0 || channel >= kNumFdnLines)
            return 0.0f;
        return fdnEnergy[static_cast<size_t>(channel)].load(std::memory_order_relaxed);
    }

    CardTopologySnapshot getCardTopologySnapshot() const noexcept;
    static int getFdnScatterPair(int channel) noexcept;
    static const juce::String& getCardDisplayName(int index);
    static const juce::String& getCardDescription(int index);

private:
    struct CardProfile
    {
        double erScale;
        double erEdgeOffset;
        double delayScale;
        double washMult;
        double dampHighOffset;
        double dampLowOffset;
        double modDepthMult;
        double matrixMix;
        std::array<double, kNumFdnLines> lineRatios;
    };

    // Power-of-2 ring buffer with overshoot-clamped double Lagrange-3rd interpolation (DSP_RULES.md §5)
    struct CubicDelayLine
    {
        std::vector<double> buffer;
        int mask = 0;
        int writePos = 0;

        void prepare(int maxSamples)
        {
            int cap = 16;
            const int needed = (maxSamples < 8) ? 8 : (maxSamples + 8);
            while (cap < needed)
                cap <<= 1;
            buffer.assign(static_cast<size_t>(cap), 0.0);
            mask = cap - 1;
            writePos = 0;
        }

        void reset() noexcept
        {
            std::fill(buffer.begin(), buffer.end(), 0.0);
            writePos = 0;
        }

        double readCubicClamped(double delaySamples) const noexcept;

        void push(double sample) noexcept
        {
            if (mask <= 0)
                return;
            buffer[static_cast<size_t>(writePos)] = sample;
            writePos = (writePos + 1) & mask;
        }
    };

    // Normalized 1st-order HPF DC blocker: H(1)=0, |H(w)| <= 1.0 strictly for all w
    struct DcBlocker
    {
        double xPrev = 0.0;
        double yPrev = 0.0;

        void reset() noexcept { xPrev = 0.0; yPrev = 0.0; }
        double process(double x, double poleR, double normGain) noexcept;
    };

    // 1st-order TPT low-pass (passive, |H(w)| <= 1.0)
    struct OnePoleTpt
    {
        double state = 0.0;

        void reset() noexcept { state = 0.0; }
        double processLowpass(double x, double gNorm) noexcept;
        double processLowShelfCut(double x, double gNorm, double lowGain) noexcept;
    };

    // 2nd-order TPT SVF mid-band attenuation dip (passive, |H(w)| <= 1.0)
    struct MidDipTpt
    {
        double ic1 = 0.0;
        double ic2 = 0.0;

        void reset() noexcept { ic1 = 0.0; ic2 = 0.0; }
        double process(double x, double a1, double a2, double a3, double kDamp, double depth) noexcept;
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    void resetAllState() noexcept;
    void updateTargetsFromParams(bool snap) noexcept;
    void updateFilterCoefficients() noexcept;
    static void fwht16(std::array<double, kNumFdnLines>& v) noexcept;
    static double sanitizeFinite(double v, double limit) noexcept;
    static double clampState(double v) noexcept;
    static double mineralPigmentClip(double x, double ceiling, double harmonicsAmt) noexcept;
    static const CardProfile& getCardProfile(int index) noexcept;

    // Parameters (no APVTS per AGENTS.md)
    juce::AudioParameterFloat*  preDelayParam   = nullptr;
    juce::AudioParameterFloat*  earlyLevelParam = nullptr;
    juce::AudioParameterFloat*  earlyEdgeParam  = nullptr;
    juce::AudioParameterFloat*  washParam       = nullptr;
    juce::AudioParameterFloat*  decayParam      = nullptr;
    juce::AudioParameterFloat*  sizeParam       = nullptr;
    juce::AudioParameterFloat*  dampHighParam   = nullptr;
    juce::AudioParameterFloat*  dampMidParam    = nullptr;
    juce::AudioParameterFloat*  dampLowParam    = nullptr;
    juce::AudioParameterFloat*  harmonicsParam  = nullptr;
    juce::AudioParameterFloat*  modDepthParam   = nullptr;
    juce::AudioParameterFloat*  modRateParam    = nullptr;
    juce::AudioParameterFloat*  dryParam        = nullptr;
    juce::AudioParameterFloat*  wetParam        = nullptr;
    juce::AudioParameterChoice* cardAParam      = nullptr;
    juce::AudioParameterChoice* cardBParam      = nullptr;
    juce::AudioParameterFloat*  cardMorphParam  = nullptr;

    // Stage I: Pre-delay and 24-tap early reflections (native JUCE DelayLine)
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> preDelayLine;
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> earlyBuffer;
    std::array<OnePoleTpt, kNumEarlyTaps> earlyShadowFiltersL {};
    std::array<OnePoleTpt, kNumEarlyTaps> earlyShadowFiltersR {};

    // Stage II: Stereo nested Schroeder all-pass input diffusers (4 stages x 2 channels)
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> diffuserLines;
    std::array<double, kNumDiffuserStages * 2> diffuserDelaysSamples {};

    // Stage II: 16-channel FDN
    std::array<CubicDelayLine, kNumFdnLines> fdnLines {};
    std::array<DcBlocker, kNumFdnLines> dcBlockers {};
    std::array<OnePoleTpt, kNumFdnLines> lowDampFilters {};
    std::array<MidDipTpt, kNumFdnLines> midDampFilters {};
    std::array<OnePoleTpt, kNumFdnLines> highDampFilters {};
    std::array<double, kNumFdnLines> lfoPhaseA {};
    std::array<double, kNumFdnLines> lfoPhaseB {};

    // Precomputed per-block/smoothed values
    using Smoothed = juce::SmoothedValue<double>;
    Smoothed preDelayMsSmooth;
    Smoothed earlyLevelSmooth;
    Smoothed earlyEdgeSmooth;
    Smoothed washSmooth;
    Smoothed decaySecondsSmooth;
    Smoothed sizeScaleSmooth;
    Smoothed dampHighSmooth;
    Smoothed dampMidSmooth;
    Smoothed dampLowSmooth;
    Smoothed harmonicsSmooth;
    Smoothed modDepthSmooth;
    Smoothed modRateSmooth;
    Smoothed drySmooth;
    Smoothed wetSmooth;

    // Smoothed Hanafuda card macro-topology parameters
    Smoothed cardErScaleSmooth;
    Smoothed cardErEdgeSmooth;
    Smoothed cardDelayScaleSmooth;
    Smoothed cardWashMultSmooth;
    Smoothed cardDampHighSmooth;
    Smoothed cardDampLowSmooth;
    Smoothed cardModMultSmooth;
    Smoothed cardMatrixMixSmooth;
    std::array<Smoothed, kNumFdnLines> cardLineRatioSmooth;

    // Delay glides (1st-order exponential LPF ~25 ms so room/predelay sweep cleanly)
    double currentPreDelaySamples = 0.0;
    double currentSizeScale = 1.0;
    double delayGlideCoef = 0.001;

    // Cached filter coefficients (recomputed when smoothed params update)
    double dcPoleR = 0.9978;
    double dcNormGain = 0.9989;
    double lowShelfG = 0.015;
    double lowShelfGain = 1.0;
    double midA1 = 0.0;
    double midA2 = 0.0;
    double midA3 = 0.0;
    double midK = 1.4142135623730951;
    double midDepth = 0.0;
    double highDampG = 0.4;
    double erShadowG = 0.35;
    double erBrightG = 0.7;

    int maxPreDelaySamples = 0;
    int maxEarlySamples = 0;
    int maxDiffuserSamples = 0;
    int coefCountdown = 0;
    int meterCountdown = 0;
    std::array<double, kNumFdnLines> fdnEnergyAccum {};
    std::array<std::atomic<float>, kNumFdnLines> fdnEnergy {};

    double currentSampleRate = 44100.0;
    bool prepared = false;
    std::atomic<bool> snapNextBlock { true };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
