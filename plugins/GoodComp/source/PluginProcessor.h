#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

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

private:
    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    static float parameter(const juce::AudioParameterFloat* value) noexcept;
    static float xorshiftNoise(std::uint32_t& state) noexcept;

    juce::AudioParameterFloat* thresholdParam = nullptr;
    juce::AudioParameterFloat* ratioParam = nullptr;
    juce::AudioParameterFloat* attackParam = nullptr;
    juce::AudioParameterFloat* releaseParam = nullptr;
    juce::AudioParameterFloat* makeupParam = nullptr;
    juce::AudioParameterChoice* hpfParam = nullptr;
    juce::AudioParameterFloat* blendParam = nullptr;
    std::array<double, 2> internalState1 {};
    std::array<double, 2> internalState2 {};
    std::array<double, 2> externalState1 {};
    std::array<double, 2> externalState2 {};
    double gainReductionDb = 0.0;
    double sampleRate = 44100.0;
    std::array<std::uint32_t, 2> fpd { 0xA341316Cu, 0xC8013EA4u };

    float smoothThreshold = -18.0f;
    float smoothRatio = 4.0f;
    float smoothAttackMs = 10.0f;
    float smoothReleaseMs = 120.0f;
    float smoothMakeupDb = 0.0f;
    float smoothSidechainBlend = 0.0f;
    int previousHpfChoice = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
