#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>

// Templated float/double DSP engine, defined in PluginProcessor.cpp so the
// headless harness (non-APVTS branch) compiles the processor exactly as shipped.
template <typename SampleType>
class YoinEngine;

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
    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    // Cached parameter objects (non-APVTS pattern, cf. archive/DeepVerb):
    // get()/getIndex() load the parameter's atomic value; read once per
    // block in processBlock, never looked up by string on the audio thread.
    juce::AudioParameterFloat* predelayParam = nullptr;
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

    std::unique_ptr<YoinEngine<float>> engineFloat;
    std::unique_ptr<YoinEngine<double>> engineDouble;
    bool enginesPrepared = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
