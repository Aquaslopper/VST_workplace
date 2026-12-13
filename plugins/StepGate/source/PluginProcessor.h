#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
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
    double getTailLengthSeconds() const override { return 0.1; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

private:
    static constexpr size_t steps = 16;
    std::array<juce::AudioParameterBool*, steps> enabled {};
    std::array<juce::AudioParameterFloat*, steps> cutoff {};
    juce::AudioParameterChoice* rate = nullptr;
    juce::AudioParameterFloat *attack = nullptr, *release = nullptr, *intensity = nullptr;
    juce::AudioParameterBool* invert = nullptr;
    std::atomic<int> runningStep { -1 };
    double dt = 1.0 / 44100.0, gate = 0.0, pole = 0.0;
    double attackSpeed = 0, releaseSpeed = 0, depth = 0;
    std::array<double, 2> low {};
    uint32_t fpdL = 0x783ad71bu, fpdR = 0xb67026d3u;
    template <typename T> void render(juce::AudioBuffer<T>&);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
