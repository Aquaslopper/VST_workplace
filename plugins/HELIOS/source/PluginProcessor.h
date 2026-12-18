#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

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
    double getTailLengthSeconds() const override { return 10.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    static constexpr int voiceCount = 6;
    static constexpr int heldCapacity = 256;

    enum class EnvStage : uint8_t { idle, attack, decay, sustain, release };
    struct Envelope
    {
        EnvStage stage = EnvStage::idle;
        double level = 0.0;
        double releaseStart = 0.0;
        void reset() noexcept;
        void noteOn() noexcept;
        void noteOff() noexcept;
        double process(double dt, double attack, double decay, double sustain, double release) noexcept;
    };

    struct Voice
    {
        bool active = false;
        bool hasPlayed = false;
        int note = -1;
        uint64_t age = 0;
        uint64_t noteToken = 0;
        double frequency = 440.0;
        double targetFrequency = 440.0;
        double phase1 = 0.0;
        double phase2 = 0.0;
        double lfoPhase = 0.0;
        double driftPhase = 0.0;
        double driftCents = 0.0;
        double lfoValue = 0.0;
        double lfoDelay = 0.0;
        double lastSample = 0.0;
        double filter1 = 0.0, filter2 = 0.0, filter3 = 0.0, filter4 = 0.0;
        uint32_t randomState = 0x9e3779b9u;
        Envelope filterEnv;
        Envelope ampEnv;
        void reset() noexcept;
    };

    struct HeldNote
    {
        int note = -1;
        bool down = false;
        bool sustained = false;
        uint64_t token = 0;
    };

    enum Param
    {
        osc1Wave, osc1Octave, osc1Coarse, osc1Fine, osc1Level,
        osc2Wave, osc2Octave, osc2Coarse, osc2Fine, osc2Level, osc2Sync,
        pulseWidth,
        filterCutoff, filterResonance, filterEnvAmount, filterKeyTrack,
        ampAttack, ampDecay, ampSustain, ampRelease,
        filterAttack, filterDecay, filterSustain, filterRelease,
        lfoWave, lfoRate, lfoDelay, lfoVco1, lfoVco2, lfoFilter, lfoPulse,
        polyVco1, polyVco2, polyPulse,
        vco2FmSource, vco2FmAmount,
        voiceMode, glideTime, unisonDetune, masterVolume,
        paramCount
    };

    std::array<juce::AudioParameterFloat*, paramCount> floatParams {};
    std::array<juce::AudioParameterChoice*, paramCount> choiceParams {};
    std::array<juce::AudioParameterBool*, paramCount> boolParams {};
    std::array<Voice, voiceCount> voices {};
    std::array<HeldNote, heldCapacity> heldNotes {};

    double sampleRate = 44100.0;
    double sampleTime = 1.0 / 44100.0;
    std::array<double, paramCount> smoothedParams {};
    uint64_t ageCounter = 0;
    bool sustainDown = false;
    uint32_t lfoRandomState = 0x6d2b79f5u;
    uint32_t ditherLeft = 0x783ad71bu;
    uint32_t ditherRight = 0xb67026d3u;

    double getFloat(Param p) const noexcept;
    int getChoice(Param p) const noexcept;
    bool getBool(Param p) const noexcept;
    void handleMidi(const juce::MidiMessage&) noexcept;
    void noteOn(int note) noexcept;
    void noteOff(int note) noexcept;
    void pedalUp() noexcept;
    void allNotesOff() noexcept;
    void retargetMono(bool retrigger) noexcept;
    uint64_t addHeldNote(int note) noexcept;
    HeldNote* findHeldToken(uint64_t token) noexcept;
    uint64_t newestHeldToken() const noexcept;
    void releaseToken(uint64_t token) noexcept;
    int allocateVoice() noexcept;
    void triggerVoice(Voice&, int note, uint64_t token, bool retrigger) noexcept;
    template <typename Sample> void render(juce::AudioBuffer<Sample>&, juce::MidiBuffer&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
