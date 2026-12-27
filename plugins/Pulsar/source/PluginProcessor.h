#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <cstdint>

// Pulsar — a 16-step rhythm sequencer for amplitude and stereo position.
//
// Each of the 16 steps carries an on/off gate and a level (0-100 %). The engine
// walks the steps at a host/tempo-locked rate and turns the pattern into a gain
// envelope per channel. A single step gates the signal; the level sets how far
// it ducks. "Pan" mode turns the same envelope into an auto-pan position.
//
// The DSP is a pure multiplicative gain modulator: every per-channel gain is
// derived to stay inside [0, 1], so the output can only ever attenuate the
// input. There is no feedback, resonance, saturation, or makeup gain, which
// makes the hearing/equipment safety case trivial (see docs/Pulsar-DESIGN.md).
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
    static constexpr int kSteps = 16;

    // Parameter handles (owned by the processor via addParameterGroup).
    std::array<juce::AudioParameterBool*, kSteps> stepOn {};
    std::array<juce::AudioParameterFloat*, kSteps> stepLevel {};
    juce::AudioParameterChoice* rate = nullptr;
    juce::AudioParameterFloat* bpm = nullptr;
    juce::AudioParameterFloat* swing = nullptr;
    juce::AudioParameterChoice* shape = nullptr;
    juce::AudioParameterFloat* smooth = nullptr;
    juce::AudioParameterChoice* stereo = nullptr;
    juce::AudioParameterFloat* depth = nullptr;
    juce::AudioParameterBool* bipolar = nullptr;

    // Drives the row of step lamps in the editor (-1 = stopped).
    std::atomic<int> runningStep { -1 };

    // Continuous DSP state (double so the per-sample phase/gain never lose
    // resolution when the host runs at 192 kHz, per realtime-safety rules).
    double sampleRate = 44100.0;
    double dt = 1.0 / 44100.0;
    double phase = 0.0;
    std::array<double, 2> gain {};

    // Per-block snapshot of the parameter set (read once per block).
    double rateBeats = 2.0;
    double effBpm = 120.0;
    double swingAmt = 0.0;
    int shapeIdx = 2;
    double smoothCoef = 0.0;
    int stereoMode = 0;
    double depthVal = 0.0;
    bool bipolarOn = false;
    std::array<double, kSteps> stepGain {};

    void snapshot();
    static double swingWarp(double position, double amount) noexcept;
    double envAt(double position, int shape) const noexcept;

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer, juce::MidiBuffer& midiMessages);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
