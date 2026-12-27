#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>

// Materia Chain: four equippable materia-orb FX slots in two
// Support-linked pairs, plus a Limit gauge / Limit Break.
// Design, safety case and parameter record: plugins/Materia/DESIGN.md.
class PluginProcessor final : public juce::AudioProcessor
{
public:
    enum class Orb { Empty = 0, Fire, Bolt, Water, Wind, Ice, Earth, Holy, Count };
    static constexpr int kNumSlots = 4;
    static constexpr int kChannels = 2;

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
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Editor-facing helpers (message thread only).
    juce::AudioProcessorParameter* findParam(const juce::String& id) const noexcept;
    int getOrb(int slot) const noexcept;
    float getLimitMeter() const noexcept { return limitMeter.load(std::memory_order_relaxed); }
    bool isLimitActive() const noexcept { return limitActive.load(std::memory_order_relaxed) > 0.5f; }
    void setBoolParam(const juce::String& id, bool on);

    // The one shared Time(knob, ms) -> rate(Hz) mapping, used by the DSP
    // and by the editor's per-orb hint text alike. Log-domain map over
    // the knob's 1..1000 ms range onto [minHz, maxHz].
    static double timeMsToHz(double timeMs, double minHz, double maxHz) noexcept;

    // Orb choice list, in frozen saved-state order.
    static const juce::StringArray& orbChoiceNames() noexcept;

private:
    struct SlotState
    {
        std::vector<double> ring[kChannels]; // 1 s max, per channel
        int writeIdx = 0;

        double dcPrevIn[kChannels] {};
        double dcPrevOut[kChannels] {};
        double loopLp[kChannels] {};
        double toneState[kChannels] {};
        double tiltLp[kChannels] {};
        double allpassState[kChannels][4] {};
        double held[kChannels] {};
        int holdCount[kChannels] {};

        double delaySmoothedSamples = 1.0;
        double lfoPhase = 0.0;
        double fade = 1.0; // 0..1 dry->effect crossfade after an orb switch
    };

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer);
    void resetSlot(int slot) noexcept;
    void snapSmoothersToParams() noexcept;

    // Parameters (cached pointers; raw values read once per block).
    std::array<juce::AudioParameterChoice*, kNumSlots> orb {};
    std::array<juce::AudioParameterFloat*, kNumSlots> amt {};
    std::array<juce::AudioParameterFloat*, kNumSlots> tim {};
    std::array<juce::AudioParameterFloat*, kNumSlots> tone {};
    std::array<juce::AudioParameterFloat*, kNumSlots> lvl {};
    std::array<juce::AudioParameterBool*, 2> link {};
    juce::AudioParameterFloat* hpfParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* outputParam = nullptr;
    juce::AudioParameterBool* limitBreakParam = nullptr;

    // Per-sample smoothed values (double: recursive-state precision rule).
    std::array<juce::SmoothedValue<double>, kNumSlots> amtSm {};
    std::array<juce::SmoothedValue<double>, kNumSlots> timeSm {};
    std::array<juce::SmoothedValue<double>, kNumSlots> toneSm {};
    std::array<juce::SmoothedValue<double>, kNumSlots> lvlSm {};
    juce::SmoothedValue<double> hpfSm {};
    juce::SmoothedValue<double> mixSm {};
    juce::SmoothedValue<double> outDbSm {};
    juce::SmoothedValue<double> limitBoostSm {};

    std::array<SlotState, kNumSlots> slots {};
    std::array<int, kNumSlots> currentOrb { -1, -1, -1, -1 };

    double masterHpfState[kChannels] {};
    double masterHpfPrev[kChannels] {};

    double sampleRate = 44100.0;
    int ringCapacity = 0; // samples per channel ring (0 = not prepared)
    double dcBlockCoef = 0.0;    // 15 Hz, inside the Bolt loop
    double loopLpCoef = 0.0;     // 4.5 kHz, inside the Bolt loop
    double delaySmoothCoef = 0.0; // 25 Hz delay-time glide
    double envCoef = 0.0;        // ~92 ms Limit-gauge envelope
    double tiltLpCoef = 0.0;     // 200 Hz Holy tilt reference

    double limitGauge = 0.0; // 0..1, audio-thread only
    double limitEnv = 0.0;
    bool limitActiveState = false;

    std::atomic<float> limitMeter { 0.0f };
    std::atomic<float> limitActive { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
