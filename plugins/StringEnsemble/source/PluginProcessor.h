#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    bool supportsDoublePrecisionProcessing() const override { return true; }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 10.1; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

private:
    static constexpr int maxVoices = 32;
    enum Param { str16, str8, str4, attack, release, tone, org16, org8, org4, org2,
                 br16, br8, br4, brAttack, brDecay, brSustain, brRelease, cutoff, resonance, envAmount,
                 speed, depth, delayTime, rate, amount, mix, width, tune, drift, volume, voiceLimit, count };
    std::array<juce::AudioParameterFloat*, count> params {};
    using Values = std::array<double, count>;
    Values current {};
    Values targets() const noexcept;

    struct Voice
    {
        int key = 0, channel = 0;
        uint64_t order = 0;
        bool held = true, releasing = false, attacking = true;
        double velocity = 0, phase = 0, increment = 0, age = 0, detune = 0;
        double strings = 0, brass = 0, decayPhase = 0, strTail = 0, brTail = 0;
        double band = 0, low = 0, last = 0;
        void releaseKey() noexcept;
    };
    std::array<Voice, maxVoices> voices {};
    std::array<bool, 16> pedal {};
    int active = 0, limit = 8;
    uint64_t serial = 0;
    double dt = 1.0 / 44100.0, clockSeconds = 0, stealTail = 0, fade = 0;
    double vibrato = 0, slow = 0, fast = 0, colour = 0, wetLow = 0, wetCoeff = 0;
    std::vector<double> line;
    int writeIndex = 0, filled = 0;
    uint32_t fpdL = 0x783ad71bu, fpdR = 0xb67026d3u;
    void steal() noexcept;
    void midi(const juce::MidiMessageMetadata&) noexcept;
    double renderVoice(Voice&, double pitch) noexcept;
    double tap(double seconds) const noexcept;
    template <typename T> void render(juce::AudioBuffer<T>&, juce::MidiBuffer&);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
