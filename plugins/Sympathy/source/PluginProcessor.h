#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <vector>

// SYMPATHY: a bank of four tuned, damped feedback resonators (sympathetic
// strings). Whatever you play through it rings out at the chord you picked,
// tuned to the root. Each resonator is a short delay line closed in a loop
// with a TPT damping filter, a DC blocker and a static soft clip, so the
// loop is always bounded.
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

    static constexpr int numVoices = 4;
    static constexpr int numChords = 5;

    // Parameter ids (used by state save/load and the test harness).
    // Normalised values are stored by the host; natural units are derived here.
    std::vector<juce::AudioProcessorParameter*> params;

private:
    struct Voice
    {
        std::vector<double> ring;   // delay line, per channel
        int write = 0;
        double delaySmooth = 0.0;   // smoothed delay length in samples
        double lpState = 0.0;       // TPT damping filter state
        double dcX = 0.0, dcY = 0.0;
    };

    struct Channel
    {
        std::array<Voice, numVoices> voices;
    };

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer);

    double sr = 44100.0;
    static constexpr int ringSize = 16384;
    std::array<Channel, 2> channels;

    // Per-sample smoothed controls.
    double mixSmooth = 0.6, outSmooth = 1.0, inSmooth = 1.0;
    bool snapped = false;   // first block after prepare snaps smoothers to targets

    juce::AudioParameterFloat* rootP = nullptr;
    juce::AudioParameterChoice* chordP = nullptr;
    juce::AudioParameterFloat* decayP = nullptr;
    juce::AudioParameterFloat* dampP = nullptr;
    juce::AudioParameterFloat* spreadP = nullptr;
    juce::AudioParameterFloat* driveP = nullptr;
    juce::AudioParameterFloat* mixP = nullptr;
    juce::AudioParameterFloat* outputP = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
