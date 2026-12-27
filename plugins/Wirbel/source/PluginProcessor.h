#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>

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
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.01; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    enum Param
    {
        hornFast = 0, drumFast, brake,
        balance, depth, width, drive,
        mix, level,
        numParams
    };

    // One spinning rotor: an absolute phase clock plus a rate that coasts
    // toward its target instead of jumping (the inertia is the effect).
    struct Rotor
    {
        double phase = 0.0;
        double rate = 0.0;
        std::array<juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear>, 2> line;

        void prepare(double sampleRate, int maxBlockSize, double maxDelayMs);
        void reset(double startRate) noexcept;
    };

    void processRange(const float* const* input, float* const* output, int numChannels, int numSamples);
    void snapSmoothersToParameters() noexcept;

    juce::AudioParameterBool* hornFastP = nullptr;
    juce::AudioParameterBool* drumFastP = nullptr;
    juce::AudioParameterBool* brakeP = nullptr;
    juce::AudioParameterFloat* balanceP = nullptr;
    juce::AudioParameterFloat* depthP = nullptr;
    juce::AudioParameterFloat* widthP = nullptr;
    juce::AudioParameterFloat* driveP = nullptr;
    juce::AudioParameterFloat* mixP = nullptr;
    juce::AudioParameterFloat* levelP = nullptr;

    juce::SmoothedValue<double> balanceSm, depthSm, widthSm, driveSm, mixSm, levelSm;

    Rotor horn, drum;

    std::array<juce::dsp::StateVariableTPTFilter<float>, 2> lowSectionA, lowSectionB;
    std::array<juce::dsp::StateVariableTPTFilter<float>, 2> highSectionA, highSectionB;

    juce::AudioBuffer<float> dryBuffer, lowBuffer, highBuffer, convertedIn, convertedOut;

    double currentSampleRate = 0.0;
    int maxBlockSize = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
