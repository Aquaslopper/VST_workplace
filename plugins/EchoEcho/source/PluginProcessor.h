#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "EchoEchoDSP.h"

// "Echo Echo" - faithful VST3 recreation of Reason Studios' The Echo.
// Plain APVTS layout (no parameter groups) + custom BasePluginEditor UI.
class PluginProcessor : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&,  juce::MidiBuffer&) override;
    void processBlock (juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&,  juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                        { return true; }

    const juce::String getName() const override            { return JucePlugin_Name; }
    bool acceptsMidi() const override                      { return JucePlugin_WantsMidiInput; }
    bool producesMidi() const override                     { return JucePlugin_ProducesMidiOutput; }
    bool isMidiEffect() const override                     { return JucePlugin_IsMidiEffect; }
    double getTailLengthSeconds() const override           { return 10.0; }

    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram (int) override                  {}
    const juce::String getProgramName (int) override       { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    // Panel input meter: atomically accumulates the block peak; the editor
    // drains it at its 30 Hz tick and decays the display itself.
    float drainInputPeak() noexcept
    {
        return inputPeakAccum.exchange (0.0f, std::memory_order_relaxed);
    }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    template <typename Sample>
    void processInternal (juce::AudioBuffer<Sample>& buffer, bool hostBypass);

    double currentBpm (double fallback) const noexcept;
    echo_echo::Params readParams (double bpm) const noexcept;

    echo_echo::Engine<float>  engineFloat;
    echo_echo::Engine<double> engineDouble;
    juce::AudioBuffer<float> bypassScratchFloat;
    juce::AudioBuffer<double> bypassScratchDouble;
    std::atomic<bool> stateRestored { false }; // set by setStateInformation, consumed by the audio thread
    juce::SmoothedValue<float> bypassMix { 0.0f }; // 0 = effect, 1 = dry bypass

    std::atomic<float> inputPeakAccum { 0.0f };
    std::atomic<float> cachedBpm { 120.0f };

    // Raw parameter views (created in createParameterLayout, owned by apvts).
    std::atomic<float>* bypassValue   = nullptr;
    std::atomic<float>* modeValue     = nullptr;
    std::atomic<float>* trigValue     = nullptr;
    std::atomic<float>* rollValue     = nullptr;
    std::atomic<float>* timeValue     = nullptr;
    std::atomic<float>* offsetValue   = nullptr;
    std::atomic<float>* keepPitchValue = nullptr;
    std::atomic<float>* syncValue     = nullptr;
    std::atomic<float>* pingPongValue = nullptr;
    std::atomic<float>* panValue      = nullptr;
    std::atomic<float>* feedbackValue = nullptr;
    std::atomic<float>* feedbackOffsetValue = nullptr;
    std::atomic<float>* diffusionValue = nullptr;
    std::atomic<float>* spreadValue   = nullptr;
    std::atomic<float>* diffusionAmountValue = nullptr;
    std::atomic<float>* driveValue    = nullptr;
    std::atomic<float>* driveTypeValue = nullptr;
    std::atomic<float>* filterFreqValue = nullptr;
    std::atomic<float>* filterResoValue = nullptr;
    std::atomic<float>* envValue      = nullptr;
    std::atomic<float>* wobbleValue   = nullptr;
    std::atomic<float>* lfoRateValue  = nullptr;
    std::atomic<float>* lfoAmountValue = nullptr;
    std::atomic<float>* dryWetValue   = nullptr;
    std::atomic<float>* duckingValue  = nullptr;

    juce::RangedAudioParameter* timeParameterForSync = nullptr;
    juce::RangedAudioParameter* offsetParameterForSync = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)
};
