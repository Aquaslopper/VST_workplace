#pragma once

#include "YoinReverbDSP.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

// Plain-parameter processor (no APVTS, per AGENTS.md caution for new
// code). Parameter ranges/defaults/skews are defined once here in
// PluginProcessor.cpp and recorded in ../DESIGN.md §7.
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
    void process(juce::AudioBuffer<Sample>& buffer);

    yoin::Params loadParams() const noexcept;

    yoin::Engine<float> floatEngine;
    yoin::Engine<double> doubleEngine;

    // Cached typed parameter pointers, read once per block via
    // AudioParameterFloat::get() (an atomic load in pinned JUCE; the
    // non-APVTS pattern used by archive/DeepVerb). APVTS's
    // getRawParameterValue does not exist without APVTS in 8.0.18.
    juce::AudioParameterFloat* preDelayParam = nullptr;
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
    std::array<juce::AudioParameterBool*, 12> cardParams {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
