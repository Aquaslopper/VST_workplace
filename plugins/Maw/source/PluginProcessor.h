#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;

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
    enum Param { vowel, size, resonance, drive, rate, depth, mix, level, count };
    using Values = std::array<float, count>;

    Values loadRawValues() const noexcept;
    void snapSmoothersToParameters() noexcept;
    template<typename T> void render(juce::AudioBuffer<T>& buffer);

    std::array<juce::AudioParameterFloat*, count> params {};
    std::array<juce::dsp::StateVariableTPTFilter<double>, 2> formant1 {};
    std::array<juce::dsp::StateVariableTPTFilter<double>, 2> formant2 {};
    juce::SmoothedValue<double> vowelSmoother;
    juce::SmoothedValue<double> sizeSmoother;
    juce::SmoothedValue<double> resonanceSmoother;
    juce::SmoothedValue<double> driveSmoother;
    juce::SmoothedValue<double> rateSmoother;
    juce::SmoothedValue<double> depthSmoother;
    juce::SmoothedValue<double> mixSmoother;
    juce::SmoothedValue<double> levelSmoother;
    double sampleRateHz = 44100.0;
    double lfoPhase = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
