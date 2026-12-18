#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

class PluginProcessor final : public juce::AudioProcessor
{
public:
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

private:
    static constexpr int numTaps = 4;
    static constexpr int maxChannels = 2;
    static constexpr double maxDelaySeconds = 10.0;

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    void resetDelayState();

    std::array<juce::AudioParameterFloat*, numTaps> volParams {};
    std::array<juce::AudioParameterChoice*, numTaps> tactParams {};
    std::array<juce::AudioParameterFloat*, numTaps> lpParams {};
    std::array<juce::AudioParameterFloat*, numTaps> hpParams {};
    std::array<juce::AudioParameterFloat*, numTaps> fbParams {};

    std::array<juce::AudioBuffer<double>, numTaps> delayBuffers;
    std::array<std::array<double, maxChannels>, numTaps> lpState {};
    std::array<std::array<double, maxChannels>, numTaps> hpState {};

    std::array<double, numTaps> currentDelaySamples {};
    std::array<double, numTaps> volA {};
    std::array<double, numTaps> fbA {};

    double currentSampleRate = 44100.0;
    double delaySmoothCoef = 0.001;
    int bufferSize = 0;
    int writePos = 0;
    bool delayInitialized = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
