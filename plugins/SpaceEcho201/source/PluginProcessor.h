#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override;
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 12.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    template <typename Sample>
    void process(juce::AudioBuffer<Sample>& buffer) noexcept;

    struct ChannelState
    {
        std::vector<double> tape;
        std::array<std::vector<double>, 3> spring;
        std::array<int, 3> springWrite{};
        std::array<double, 3> springDamp{};
        std::array<double, 3> springLow{};
        std::array<double, 3> springHigh{};
        int tapeWrite = 0;
        double tapeLoss = 0.0;
        double inputLow = 0.0;
        double inputHigh = 0.0;
        double bassLow = 0.0;
        double trebleLow = 0.0;
        double wowPhase = 0.0;
        uint32_t dither = 0x1234567u;
    };

    juce::AudioParameterChoice* modeParam = nullptr;
    juce::AudioParameterFloat* rateParam = nullptr;
    juce::AudioParameterFloat* intensityParam = nullptr;
    juce::AudioParameterFloat* echoParam = nullptr;
    juce::AudioParameterFloat* reverbParam = nullptr;
    juce::AudioParameterFloat* bassParam = nullptr;
    juce::AudioParameterFloat* trebleParam = nullptr;

    std::array<ChannelState, 2> state;
    double sampleRateHz = 44100.0;
    double overallscale = 1.0;
    double motorDelaySamples = 13230.0;
    double previousRate = 300.0;
    double previousIntensity = 0.4;
    double previousEcho = 0.5;
    double previousReverb = 0.3;
    double previousBass = 0.0;
    double previousTreble = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
