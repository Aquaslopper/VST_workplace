#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr double kMaxDelayMs = 2000.0;
    static constexpr double kMaxWarpMs = 25.0;
    static constexpr double kSafetyClamp = 2.0;            // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackClipCeiling = 0.5;    // -6.02 dBFS static ceiling (DSP_RULES.md §2)
    static constexpr double kStateCeiling = 2.0;           // bounded filter states (DSP_RULES.md §4)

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
    juce::AudioParameterFloat* timeParam = nullptr;
    juce::AudioParameterFloat* feedbackParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* lpfParam = nullptr;
    juce::AudioParameterFloat* warpParam = nullptr;
    juce::AudioParameterFloat* rateParam = nullptr;
    juce::AudioParameterFloat* grindParam = nullptr;
    juce::AudioParameterFloat* sliceParam = nullptr;
    juce::AudioParameterFloat* outputParam = nullptr;
    juce::AudioParameterBool* syncParam = nullptr;
    juce::AudioParameterChoice* divisionParam = nullptr;

    // Lock-free display telemetry, written once per block on the audio thread.
    float getDisplayPeak() const noexcept { return displayPeak.load(std::memory_order_relaxed); }
    float getDisplayPulsePhase() const noexcept { return displayPulsePhase.load(std::memory_order_relaxed); }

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

    void resetDspState();
    double coefficientForCutoffHz(double cutoffHz) const noexcept;
    double effectiveTimeMilliseconds() const;

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer);

    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> delayLine;

    juce::SmoothedValue<double> feedbackSmooth;
    juce::SmoothedValue<double> lpfCoeffSmooth;
    juce::SmoothedValue<double> warpMsSmooth;
    juce::SmoothedValue<double> rateSmooth;
    juce::SmoothedValue<double> grindSmooth;
    juce::SmoothedValue<double> sliceSmooth;
    juce::SmoothedValue<double> mixSmooth;
    juce::SmoothedValue<double> outputGainSmooth;

    std::array<double, kMaxChannels> dcPrevX { 0.0, 0.0 };
    std::array<double, kMaxChannels> dcPrevY { 0.0, 0.0 };
    std::array<double, kMaxChannels> lpfState { 0.0, 0.0 };
    std::array<double, kMaxChannels> smoothedDelaySamples { 0.0, 0.0 };

    double currentSampleRate = 44100.0;
    double maxDelaySamples = 0.0;
    double dcAlpha = 0.0;
    double delayGlideAlpha = 0.0;
    double pulsePhase = 0.0;

    std::atomic<float> displayPeak { 0.0f };
    std::atomic<float> displayPulsePhase { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
