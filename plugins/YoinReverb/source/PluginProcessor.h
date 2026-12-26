#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr int kFdnLines = 16;
    static constexpr int kEarlyTapsPerChannel = 12;
    static constexpr int kAllpassStages = 4;
    static constexpr int kCardCount = 12;
    static constexpr double kSafetyClamp = 2.0;            // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackClipCeiling = 0.5;    // -6.02 dBFS static ceiling (DSP_RULES.md §2)
    static constexpr double kStateCeiling = 2.0;           // bounded filter/tap states (DSP_RULES.md §4)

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

    static juce::StringArray cardNames();

    // Non-owning pointers to the parameters owned by this processor (via the groups).
    juce::AudioParameterFloat* predelayParam = nullptr;
    juce::AudioParameterFloat* earlyParam = nullptr;
    juce::AudioParameterFloat* edgeParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* dampHighParam = nullptr;
    juce::AudioParameterFloat* dampMidParam = nullptr;
    juce::AudioParameterFloat* dampLowParam = nullptr;
    juce::AudioParameterFloat* mineralParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterChoice* cardAParam = nullptr;
    juce::AudioParameterChoice* cardBParam = nullptr;
    juce::AudioParameterFloat* morphParam = nullptr;
    juce::AudioParameterBool* powerParam = nullptr;

    // Lock-free display telemetry, written once per block on the audio thread.
    float getDisplayPeakL() const noexcept { return displayPeakL.load(std::memory_order_relaxed); }
    float getDisplayPeakR() const noexcept { return displayPeakR.load(std::memory_order_relaxed); }

private:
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

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;
    };

    void resetDspState();

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer);

    using Linear = juce::dsp::DelayLineInterpolationTypes::Linear;
    using Cubic = juce::dsp::DelayLineInterpolationTypes::Lagrange3rd;

    juce::dsp::DelayLine<float, Linear> preDelayLine;
    std::array<juce::dsp::DelayLine<float, Linear>, kMaxChannels * kAllpassStages> allpassLines;
    std::array<juce::dsp::DelayLine<float, Cubic>, kFdnLines> fdnLines;

    std::array<std::array<int, kAllpassStages>, kMaxChannels> allpassDelaySamples {};
    std::array<std::array<double, kEarlyTapsPerChannel>, kMaxChannels> earlyTapDelaySamples {};
    std::array<std::array<double, kEarlyTapsPerChannel>, kMaxChannels> earlyTapGainBase {};
    std::array<std::array<double, kEarlyTapsPerChannel>, kMaxChannels> earlyTapLp {};

    std::array<double, kFdnLines> lineTargetSamples {};
    std::array<double, kFdnLines> lineSmoothedSamples {};
    std::array<double, kFdnLines> lineGain {};
    std::array<double, kFdnLines> lineThetaPhase {};
    std::array<double, kFdnLines> lineSubPhase {};
    std::array<double, kFdnLines> lineDcPrevX {};
    std::array<double, kFdnLines> lineDcPrevY {};
    std::array<std::array<Biquad, 3>, kFdnLines> lineDamping {};

    juce::SmoothedValue<double> predelaySmooth, earlySmooth, edgeSmooth, washSmooth, decaySmooth,
                                sizeSmooth, dampHighSmooth, dampMidSmooth, dampLowSmooth,
                                mineralSmooth, modDepthSmooth, modRateSmooth, mixSmooth,
                                morphSmooth, powerSmooth;

    double currentSampleRate = 44100.0;
    double dcPole = 0.0;
    double delayGlideAlpha = 0.0;
    double lineMaxSamples = 0.0;   // longest FDN read distance, set in prepareToPlay
    // Control-grid values: refreshed on absolute multiples of kControlInterval, so they must persist
    // across blocks (a block need not start on a grid point).
    double allpassGain = 0.0;
    double edgeCoeff = 0.0;
    double sizeScale = 1.0;
    std::uint64_t sampleCounter = 0;

    std::atomic<float> displayPeakL { 0.0f };
    std::atomic<float> displayPeakR { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
