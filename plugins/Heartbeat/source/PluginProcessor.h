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
    const juce::String getName() const override;
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 1.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    struct PulseVoice
    {
        double phaseA = 0.0, phaseB = 0.0;
        double frequencyA = 90.0, frequencyB = 140.0;
        double amplitudeA = 0.0, amplitudeB = 0.0;
        double decay = 0.999;
        double wowPhase = 0.0;
        double pendingAmplitude = 0.0;
        double heldSample = 0.0;
        int pendingSamples = 0;
        int holdSamples = 0;
        int holdCounter = 0;
        int mode = 0;
        bool active = false;
    };

    template <typename Sample> void render(juce::AudioBuffer<Sample>& buffer) noexcept;
    void triggerVoice(PulseVoice& voice, int mode, double strength, double brightness,
                      double bodyHz, double decayMs, double gapMs) noexcept;

    juce::AudioParameterChoice* modeParameter = nullptr;
    juce::AudioParameterFloat* pulseParameter = nullptr;
    juce::AudioParameterFloat* bodyParameter = nullptr;
    juce::AudioParameterFloat* gapParameter = nullptr;
    juce::AudioParameterFloat* decayParameter = nullptr;
    juce::AudioParameterFloat* mixParameter = nullptr;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> pulseSmooth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> bodySmooth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gapSmooth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> decaySmooth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> mixSmooth;

    std::array<PulseVoice, 4> voices {};
    double currentSampleRate = 44100.0;
    double fastEnvelope = 0.0;
    double slowEnvelope = 0.0;
    double detectorLow = 0.0;
    double bodyEnergy = 0.0;
    double airEnergy = 0.0;
    int retriggerWait = 0;
    double fastCoefficient = 0.0;
    double slowCoefficient = 0.0;
    double lowCoefficient = 0.0;
    double featureCoefficient = 0.0;
    uint32_t fpdL = 0x783ad71bu;
    uint32_t fpdR = 0xb67026d3u;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
