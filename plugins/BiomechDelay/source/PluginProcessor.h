#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

class BiomechDelayAudioProcessor : public juce::AudioProcessor
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr double kMaxDelayMs = 2000.0;
    static constexpr double kSafetyClamp = 2.0;        // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackCeiling = 0.45;   // ~ -7 dBFS static soft-clip ceiling (DSP_RULES.md §2)

    BiomechDelayAudioProcessor();
    ~BiomechDelayAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock (juce::AudioBuffer<double>&, juce::MidiBuffer&) override;

    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "BiomechDelay"; }

    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioParameterFloat* timeParam = nullptr;
    juce::AudioParameterFloat* feedbackParam = nullptr;
    juce::AudioParameterFloat* spreadParam = nullptr;
    juce::AudioParameterFloat* lpfParam = nullptr;
    juce::AudioParameterFloat* mutateParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* driveParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* outputParam = nullptr;

    // Lock-free telemetry for the Giger editor visualizer
    std::atomic<float> uiMeterLevel { 0.0f };
    std::atomic<float> uiLfoPhase { 0.0f };

private:
    static inline double sanitize (double v) noexcept
    {
        return (v >= -100.0 && v <= 100.0) ? v : 0.0;
    }

    template <typename SampleType>
    void processInternal (juce::AudioBuffer<SampleType>& buffer);

    void resetDspState();

    double currentSampleRate = 44100.0;
    int delayBufferLength = 0;
    int writePos = 0;
    std::vector<float> delayBuffer[kMaxChannels];

    // Per-channel double-precision recursive states (docs/realtime-safety-rules.md)
    std::array<double, kMaxChannels> dcPrevX { 0.0, 0.0 };
    std::array<double, kMaxChannels> dcPrevY { 0.0, 0.0 };
    std::array<double, kMaxChannels> lpfState { 0.0, 0.0 };
    std::array<double, kMaxChannels> apStateX { 0.0, 0.0 };
    std::array<double, kMaxChannels> apStateY { 0.0, 0.0 };
    std::array<double, kMaxChannels> smoothedDelaySamples { 0.0, 0.0 };

    double lfoPhase = 0.0;
    double ringModPhase = 0.0;

    juce::SmoothedValue<double> feedbackSmooth;
    juce::SmoothedValue<double> mutateSmooth;
    juce::SmoothedValue<double> driveGainSmooth;
    juce::SmoothedValue<double> mixSmooth;
    juce::SmoothedValue<double> outputGainSmooth;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BiomechDelayAudioProcessor)
};
