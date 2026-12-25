#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <vector>
#include "BiomechDelayDSP.h"

class BiomechDelayProcessor final : public juce::AudioProcessor
{
public:
    BiomechDelayProcessor();
    ~BiomechDelayProcessor() override;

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

    juce::AudioProcessorValueTreeState parameters;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    biomech::Params readParams() const noexcept;

    template <typename Sample>
    void processAudio(juce::AudioBuffer<Sample>& buffer);

    biomech::BiomechDelayDSP dsp_;

    std::vector<double> scratchInL_;
    std::vector<double> scratchInR_;
    std::vector<double> scratchOutL_;
    std::vector<double> scratchOutR_;

    std::atomic<float>* timeParam_ = nullptr;
    std::atomic<float>* feedbackParam_ = nullptr;
    std::atomic<float>* dampingParam_ = nullptr;
    std::atomic<float>* warpRateParam_ = nullptr;
    std::atomic<float>* warpDepthParam_ = nullptr;
    std::atomic<float>* ghostMixParam_ = nullptr;
    std::atomic<float>* ghostFreqParam_ = nullptr;
    std::atomic<float>* gritParam_ = nullptr;
    std::atomic<float>* spreadParam_ = nullptr;
    std::atomic<float>* mixParam_ = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BiomechDelayProcessor)
};
