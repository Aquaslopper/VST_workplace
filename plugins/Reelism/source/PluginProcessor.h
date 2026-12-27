#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

struct ReelismEngine;

// Reelism: a tape / lo-fi character plugin. The "transport" is a modulated
// delay line (wow + flutter pitch wobble); character is a symmetric tape
// saturator, a tone (HF rolloff) filter and a touch of tape hiss. Feedforward
// topology (no feedback loop), so no in-loop DC blocker / soft-clip is needed;
// the mandatory [-2, 2] output guard still lives in render().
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
    template <typename T>
    void render(juce::AudioBuffer<T>& audio);

    std::unique_ptr<ReelismEngine> engine;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
