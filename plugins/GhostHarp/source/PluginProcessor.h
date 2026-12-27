#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }

    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    static constexpr size_t numStrings = 8;
    static constexpr size_t maxChannels = 2;
    using StringDelay = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>;

    juce::AudioParameterChoice* root = nullptr;
    juce::AudioParameterChoice* scale = nullptr;
    juce::AudioParameterChoice* registerChoice = nullptr;
    juce::AudioParameterFloat* decay = nullptr;
    juce::AudioParameterFloat* bright = nullptr;
    juce::AudioParameterFloat* spread = nullptr;
    juce::AudioParameterFloat* mix = nullptr;
    juce::AudioParameterFloat* level = nullptr;

    StringDelay strings;
    double currentSampleRate = 44100.0;
    double delayGlideCoef = 0.0;
    double dcCoef = 0.0;
    double maxDelaySamples = 0.0;

    std::array<double, numStrings> targetFreqs {};
    std::array<double, numStrings> targetDelays {};
    std::array<double, numStrings> currentDelays {};
    std::array<std::array<double, numStrings>, maxChannels> dcState {};
    std::array<std::array<double, numStrings>, maxChannels> dampState {};

    double smoothedDecaySec = 2.0;
    double smoothedBrightPct = 70.0;
    double smoothedSpread = 1.0;
    double smoothedMix = 0.5;
    double smoothedLevelGain = 1.0;

    void updateTargets() noexcept;
    void snapSmoothedToParameters() noexcept;
    template <typename T> void render(juce::AudioBuffer<T>& buffer);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
