#pragma once

#include "XenomorphDelayDSP.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

class XenomorphDelayProcessor final : public juce::AudioProcessor
{
public:
    XenomorphDelayProcessor();
    ~XenomorphDelayProcessor() override;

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

    float getOutputPeakLevel() const noexcept { return outputPeakLevel.load(std::memory_order_relaxed); }

    juce::AudioProcessorValueTreeState parameters;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    template <typename Sample>
    void processAudio(juce::AudioBuffer<Sample>& buffer, XenomorphDelayDSP<Sample>& dsp);

    XenomorphDelayDSP<float> dspFloat;
    XenomorphDelayDSP<double> dspDouble;

    std::atomic<float>* timeParam = nullptr;
    std::atomic<float>* feedbackParam = nullptr;
    std::atomic<float>* mixParam = nullptr;
    std::atomic<float>* bioWarpParam = nullptr;
    std::atomic<float>* exoParam = nullptr;
    std::atomic<float>* acidParam = nullptr;
    std::atomic<float>* dampingParam = nullptr;
    std::atomic<float>* spreadParam = nullptr;

    std::atomic<float> outputPeakLevel { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(XenomorphDelayProcessor)
};
