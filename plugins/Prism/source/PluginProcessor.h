#pragma once

#include "PrismDSP.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>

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
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

private:
    struct RawParameters
    {
        std::atomic<float>* waveA = nullptr;
        std::atomic<float>* tuneA = nullptr;
        std::atomic<float>* levelA = nullptr;
        std::atomic<float>* waveB = nullptr;
        std::atomic<float>* tuneB = nullptr;
        std::atomic<float>* fineB = nullptr;
        std::atomic<float>* levelB = nullptr;
        std::atomic<float>* subLevel = nullptr;
        std::atomic<float>* subOctaves = nullptr;
        std::atomic<float>* pulseWidth = nullptr;
        std::atomic<float>* ring = nullptr;
        std::atomic<float>* cutoff = nullptr;
        std::atomic<float>* resonance = nullptr;
        std::atomic<float>* filterType = nullptr;
        std::atomic<float>* filterEnvAmount = nullptr;
        std::atomic<float>* keyTrack = nullptr;
        std::atomic<float>* ampAttack = nullptr;
        std::atomic<float>* ampDecay = nullptr;
        std::atomic<float>* ampSustain = nullptr;
        std::atomic<float>* ampRelease = nullptr;
        std::atomic<float>* filterAttack = nullptr;
        std::atomic<float>* filterDecay = nullptr;
        std::atomic<float>* filterSustain = nullptr;
        std::atomic<float>* filterRelease = nullptr;
        std::atomic<float>* velocity = nullptr;
        std::atomic<float>* lfoRate = nullptr;
        std::atomic<float>* lfoAmount = nullptr;
        std::atomic<float>* lfoTarget = nullptr;
        std::atomic<float>* lfoWave = nullptr;
        std::atomic<float>* portamento = nullptr;
        std::atomic<float>* voiceMode = nullptr;
        std::atomic<float>* width = nullptr;
        std::atomic<float>* master = nullptr;
        std::atomic<float>* chorus = nullptr;
        std::atomic<float>* delayMix = nullptr;
        std::atomic<float>* delayTime = nullptr;
        std::atomic<float>* delayFeedback = nullptr;
        std::atomic<float>* bendRange = nullptr;
    } raw;

    struct VoiceFilters
    {
        Prism::Voice oscillator;
        juce::dsp::StateVariableTPTFilter<double> first;
        juce::dsp::StateVariableTPTFilter<double> second;
    };

    struct BlockParameters
    {
        Prism::OscillatorParams oscillator;
        int filterType = 0;
        double cutoff = 1800.0;
        double resonance = 0.1;
        double filterEnvAmount = 0.0;
        double keyTrack = 0.5;
        double velocitySensitivity = 0.5;
        double lfoRate = 0.5;
        double lfoAmount = 0.0;
        int lfoTarget = 0;
        int lfoWave = 0;
        double portamento = 0.0;
        bool unison = false;
        double width = 0.7;
        double master = 0.25;
        double chorus = 0.0;
        double delayMix = 0.0;
        double delayTime = 0.35;
        double delayFeedback = 0.2;
        double bendRange = 2.0;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void cacheParameters() noexcept;
    BlockParameters readParameters() const noexcept;
    void handleMidi(const uint8_t* bytes, int numBytes, const BlockParameters& p) noexcept;
    void noteOn(int note, float velocity, const BlockParameters& p) noexcept;
    void noteOff(int note) noexcept;
    void releaseSustained() noexcept;
    void setFilterTypes(int type) noexcept;
    double nextLfoValue(int wave) noexcept;
    template <typename Sample> void render(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi);

    static constexpr int numVoices = Prism::voiceCount;
    std::array<VoiceFilters, numVoices> voices {};
    double sampleRate = 44100.0;
    double lfoPhase = 0.0;
    double pitchBendSemitones = 0.0;
    uint64_t noteAge = 0;
    bool sustainPedal = false;
    int currentFilterType = -1;

    juce::dsp::Chorus<float> chorusFloat;
    juce::dsp::Chorus<double> chorusDouble;
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> delayLine { 384004 };
    int delayMaximumSamples = 384000;
    int preparedBlockSize = 512;

    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smCutoff { 1800.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smResonance { 0.1 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smMaster { 0.25 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smWidth { 0.7 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smLevelA { 0.72 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smLevelB { 0.45 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smSubLevel { 0.12 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smDelayMix { 0.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
