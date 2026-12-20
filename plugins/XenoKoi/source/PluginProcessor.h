#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;
    void prepareToPlay(double, int) override;
    void releaseResources() override { reset(); }
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 30.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

private:
    enum Param { boost, bassFreq, shelfGain, bassThreshold, ratio, bassAttack, bassRelease,
                 space, sizeTrim, decay, damping, predelay, diffusionTrim, early, roomHP, roomLP, lowReturn, stereoOffset,
                 chorusAmount, chorusRate, chorusDepth, delayA, delayB, phaseA, phaseB, chorusHP, chorusReturn,
                 threshold, duck, attack, release, external, scDetector, input, synergy, output, active, dysergie, decoupled, monoBass, limiter, count };
    using Values = std::array<float, count>;
    std::array<juce::AudioProcessorParameterWithID*, count> params {};
    Values settings() const noexcept;
    class Editor;
    struct Engine;
    std::unique_ptr<Engine> engine;
    std::atomic<float> vu { 0 }, detector { 0 }, peak { 0 };
    template <typename T> void render(juce::AudioBuffer<T>&);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
