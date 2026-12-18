#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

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
    void addParameters();

    template <typename Sample>
    void process(juce::AudioBuffer<Sample>& buffer);

    juce::AudioParameterFloat* decayParameter = nullptr;
    juce::AudioParameterFloat* mixParameter = nullptr;
    juce::AudioParameterFloat* orbitParameter = nullptr;
    juce::AudioParameterFloat* widthParameter = nullptr;
    std::array<std::vector<double>, 4> delayLines;
    std::array<double, 4> lfoPhases { 0.0, 0.25, 0.5, 0.75 };
    int writePosition = 0;
    double currentDecay = 3.0;
    double currentOrbit = 0.35;
    double currentWidth = 1.0;
    double currentMix = 1.0;
    double sampleRate = 44100.0;
    uint32_t fpdL = 0xA341316Cu;
    uint32_t fpdR = 0xC8013EA4u;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
