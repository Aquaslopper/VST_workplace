#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstddef>
#include <memory>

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
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    enum Param : std::size_t
    {
        oscAWave,
        oscAOctave,
        oscATune,
        oscBWave,
        oscBOctave,
        oscBTune,
        oscMix,
        detune,
        drive,
        width,
        filterCutoff,
        filterResonance,
        filterEnv,
        attack,
        decay,
        sustain,
        release,
        lfoRate,
        lfoWave,
        lfoPitch,
        lfoCutoff,
        glide,
        volume,
        paramCount
    };

    std::array<juce::AudioParameterFloat*, paramCount> floatParams {};
    std::array<juce::AudioParameterChoice*, paramCount> choiceParams {};

    double readFloat(Param param) const noexcept;
    int readChoice(Param param) const noexcept;

    template <typename SampleType>
    void render(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
