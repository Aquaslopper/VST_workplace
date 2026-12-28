#pragma once

#include "SunsetEngine.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <memory>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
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
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    // UI transport: instrument "on air" while any voice sounds (incl. tails).
    std::atomic<int> activeVoices { 0 };

    // Message-thread producer -> audio-thread consumer (UI keyboard).
    void pushUiNote(int note, bool isOn, int velocity);

    // Audio-thread producer -> message-thread consumer (host notes light keys).
    bool popHostNote(int& note, bool& isOn);


    // Message-thread consumer: latest oscilloscope pairs (SPSC).
    bool popScopeSample(float& left, float& right);

    static constexpr int stationCount = sunset::stationCount;
    static constexpr float stationNormalizedStep = 1.0f / float(stationCount - 1);
    static constexpr const char* stationNames[stationCount] { "FM Keys", "FM Bass", "Brass Saw", "Chip Square", "Glass Tri", "Sine Lead" };

private:
    enum Param
    {
        channel, fmRatio, fmAmount, fmDecay, cutoff, resonance, envAmount, detune,
        attack, decay, sustain, release, chorusRate, chorusDepth, chorusMix,
        reverbMix, master, count
    };

    sunset::Snapshot snapshot() const noexcept;
    void renderScope(const juce::AudioBuffer<float>& buffer);
    void pushHostNote(int note, bool isOn);
    void applyMasterChain(juce::AudioBuffer<float>& buffer, int numSamples);
    float masterValue() const;
    float reverbMixValue() const;

    std::array<juce::AudioProcessorParameterWithID*, count> params {};
    sunset::VoiceTables tables;
    juce::Synthesiser synth;
    sunset::Snapshot currentSnapshot; // audio thread only
    juce::dsp::ProcessorChain<sunset::SoftClipChorus<float>, juce::dsp::Reverb, juce::dsp::Gain<float>> masterChain;
    juce::SmoothedValue<double> reverbWet;
    juce::SmoothedValue<float> chorusRateSmooth;
    juce::SmoothedValue<float> chorusDepthSmooth;
    juce::SmoothedValue<float> chorusMixSmooth;

    // Oscilloscope SPSC: audio thread writes, editor timer drains.
    static constexpr int scopeCapacity = 1024;
    std::array<float, scopeCapacity> scopeLeft {};
    std::array<float, scopeCapacity> scopeRight {};
    std::atomic<int> scopeWrite { 0 };
    int scopeRead = 0;

    // UI keyboard ring: editor (message thread) -> audio thread.
    static constexpr int noteRingCapacity = 64; // power of two

    struct NoteEvent { std::int8_t note, velocity, isOn; };
    std::array<NoteEvent, noteRingCapacity> uiNoteRing {};
    std::atomic<int> uiNoteWrite { 0 };
    int uiNoteRead = 0;

    // Host note ring: audio thread -> editor (message thread), visual only.
    static constexpr int hostRingCapacity = 32; // power of two

    std::array<NoteEvent, hostRingCapacity> hostNoteRing {};
    std::atomic<int> hostNoteWrite { 0 };
    int hostNoteRead = 0;

    // Bridge buffer so double-precision hosts reuse the float master chain.
    juce::AudioBuffer<float> doubleBridge;
    int preparedMaxBlock = 512;
    juce::MidiBuffer scratchMidi;

    template <typename Sample>
    void render(juce::AudioBuffer<Sample>&, juce::MidiBuffer&);

    class Editor;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
