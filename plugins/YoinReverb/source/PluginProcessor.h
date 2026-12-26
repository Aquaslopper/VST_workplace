#pragma once

#include "YoinReverbDSP.h"

#include <juce_audio_processors/juce_audio_processors.h>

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
    template <typename Sample>
    void processAudio(juce::AudioBuffer<Sample>& buffer);

    void snapSmoothersToParameters() noexcept;
    void retargetSmoothers() noexcept;

    juce::AudioParameterFloat* predelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* edgeSoftParam = nullptr;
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
    juce::AudioParameterFloat* cardParam = nullptr;

    juce::SmoothedValue<double> predelaySmooth;
    juce::SmoothedValue<double> earlySmooth;
    juce::SmoothedValue<double> edgeSmooth;
    juce::SmoothedValue<double> washSmooth;
    juce::SmoothedValue<double> decaySmooth;
    juce::SmoothedValue<double> sizeSmooth;
    juce::SmoothedValue<double> dampHighSmooth;
    juce::SmoothedValue<double> dampMidSmooth;
    juce::SmoothedValue<double> dampLowSmooth;
    juce::SmoothedValue<double> harmonicsSmooth;
    juce::SmoothedValue<double> modDepthSmooth;
    juce::SmoothedValue<double> modRateSmooth;
    juce::SmoothedValue<double> drySmooth;
    juce::SmoothedValue<double> wetSmooth;
    juce::SmoothedValue<double> cardSmooth;

    yoin::YoinEngine<float> floatEngine;
    yoin::YoinEngine<double> doubleEngine;
    double currentSampleRate = 44100.0;
    bool prepared = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
