#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <cstdint>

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
    void processBlockImpl(juce::AudioBuffer<SampleType>& buffer);
    void updateSmoothedTargets();

    juce::AudioParameterFloat* rateParameter = nullptr;
    juce::AudioParameterFloat* depthParameter = nullptr;
    juce::AudioParameterFloat* spinParameter = nullptr;
    juce::AudioParameterFloat* toneParameter = nullptr;
    juce::AudioParameterFloat* mixParameter = nullptr;
    juce::AudioParameterFloat* gainParameter = nullptr;

    juce::SmoothedValue<double> rateSmoothed;
    juce::SmoothedValue<double> depthSmoothed;
    juce::SmoothedValue<double> spinSmoothed;
    juce::SmoothedValue<double> toneSmoothed;
    juce::SmoothedValue<double> mixSmoothed;
    juce::SmoothedValue<double> gainSmoothed;

    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> delayLine;
    juce::dsp::StateVariableTPTFilter<double> toneFilter;

    double sampleRate = 44100.0;
    double lfoPhase = 0.0;
    std::uint64_t sampleCounter = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
