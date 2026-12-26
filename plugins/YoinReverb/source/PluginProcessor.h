#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr int kNumFdnLines = 16;
    static constexpr int kNumErTaps = 24;
    static constexpr int kNumAllpassStages = 4;
    static constexpr double kSafetyClamp = 2.0;            // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackClipCeiling = 0.5;    // -6.02 dBFS static ceiling (DSP_RULES.md §2)
    static constexpr double kStateCeiling = 2.0;           // bounded filter states (DSP_RULES.md §4)
    static constexpr double kMaxPreDelayMs = 100.0;
    static constexpr double kMaxDecaySeconds = 8.0;

    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override;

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

    // Non-owning pointers to the parameters owned by this processor (via the groups).
    juce::AudioParameterFloat* preDelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* edgeParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* dampHighParam = nullptr;
    juce::AudioParameterFloat* dampMidParam = nullptr;
    juce::AudioParameterFloat* dampLowParam = nullptr;
    juce::AudioParameterFloat* harmonicsParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* dryParam = nullptr;
    juce::AudioParameterFloat* wetParam = nullptr;
    juce::AudioParameterChoice* cardParam = nullptr;

    // Lock-free display telemetry, written once per block on the audio thread.
    float getDisplayPeak() const noexcept { return displayPeak.load(std::memory_order_relaxed); }

private:
    struct CardMorph
    {
        double sizeScale;
        double decayScale;
        double washAdd;
        double highDampAdd;
        double modScale;
        double earlyScale;
    };

    static double sanitize(double value) noexcept
    {
        // Range check, not std::isnan: Release builds use /fp:fast (AGENTS.md §7).
        return (value >= -100.0 && value <= 100.0) ? value : 0.0;
    }

    static double clampState(double value) noexcept
    {
        const double sanitised = sanitize(value);
        return sanitised > kStateCeiling ? kStateCeiling
               : sanitised < -kStateCeiling ? -kStateCeiling
                                            : sanitised;
    }

    // Hostile-host guard for parameter reads: std::clamp passes NaN through
    // (both comparisons are false), which would poison a smoother and then
    // the fractional-read index. Range-check instead, falling back to the
    // range minimum (never std::isnan under /fp:fast).
    static double sanitizeParam(double value, double lo, double hi) noexcept
    {
        return (value >= lo && value <= hi) ? value : lo;
    }

    static bool isPrime(int value) noexcept
    {
        if (value < 2)
            return false;
        for (int d = 2; d * d <= value; ++d)
            if (value % d == 0)
                return false;
        return true;
    }

    void resetDspState();
    void updateSmootherTargets();
    double coefficientForCutoffHz(double cutoffHz) const noexcept;
    double highPassCoefficientForCutoffHz(double cutoffHz) const noexcept;
    double dampHighCoefficientForAmount(double amount) const noexcept;
    double dampLowAlphaForAmount(double amount) const noexcept;

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer);

    // Ring buffers, allocated in prepareToPlay (float: delay lines stay float).
    std::array<std::vector<float>, kMaxChannels> preDelayBuffer;
    std::array<std::vector<float>, kMaxChannels> earlyBuffer;
    std::array<std::array<std::vector<float>, kNumAllpassStages>, kMaxChannels> allpassBuffer;
    std::array<std::vector<float>, kNumFdnLines> fdnBuffer;

    std::array<int, kMaxChannels> preDelayPos { 0, 0 };
    std::array<int, kMaxChannels> earlyPos { 0, 0 };
    std::array<std::array<int, kNumAllpassStages>, kMaxChannels> allpassPos {};
    std::array<int, kNumFdnLines> fdnPos {};

    std::array<double, kNumFdnLines> fdnNominalSamples {};
    std::array<int, kNumAllpassStages> allpassDelaySamples {};
    std::array<double, kNumErTaps> erTapSamples {};
    std::array<double, kNumErTaps> erTapWeight {};
    double erWeightInvSum = 1.0;

    // Recursive state (double, clamped to ±2.0 on every write).
    std::array<double, kNumFdnLines> dcPrevX {};
    std::array<double, kNumFdnLines> dcPrevY {};
    std::array<double, kNumFdnLines> dampHpPrevX {};
    std::array<double, kNumFdnLines> dampHpPrevY {};
    std::array<double, kNumFdnLines> dampLpState {};
    std::array<double, kNumFdnLines> dampMidState {};
    std::array<std::array<double, kNumErTaps>, kMaxChannels> erTapState {};

    juce::SmoothedValue<double> preDelaySmooth;
    juce::SmoothedValue<double> earlyLevelSmooth;
    juce::SmoothedValue<double> edgeCoeffSmooth;
    juce::SmoothedValue<double> washCoeffSmooth;
    juce::SmoothedValue<double> sizeScaleSmooth;
    juce::SmoothedValue<double> dampHighCoeffSmooth;
    juce::SmoothedValue<double> dampMidBlendSmooth;
    juce::SmoothedValue<double> dampLowCoeffSmooth;
    juce::SmoothedValue<double> harmonicsSmooth;
    juce::SmoothedValue<double> modDepthSmooth;
    juce::SmoothedValue<double> modRateSmooth;
    juce::SmoothedValue<double> drySmooth;
    juce::SmoothedValue<double> wetSmooth;
    std::array<juce::SmoothedValue<double>, kNumFdnLines> decayGainSmooth;

    double currentSampleRate = 44100.0;
    int preDelayCapacity = 0;
    int earlyCapacity = 0;
    int fdnCapacity = 0;
    double dcAlpha = 0.0;
    double midLpCoeff = 0.0;
    double modPhase = 0.0;

    std::atomic<float> displayPeak { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
