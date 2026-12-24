#pragma once
#include "R6SynthEngine.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>

class R6SynthProcessor final : public juce::AudioProcessor
{
public:
    R6SynthProcessor();
    void prepareToPlay(double, int) override;
    void releaseResources() override {}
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
    double getTailLengthSeconds() const override { return 10.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    juce::UndoManager undoManager;
    juce::AudioProcessorValueTreeState parameters;
    bool restoreState(const void*, int);
    int getComparisonSlot() const noexcept { return activeComparisonSlot; }
    void initialiseComparison();
    bool switchComparison(int);
    void takePeaks(float& leftPeak, float& rightPeak) noexcept
    {
        leftPeak = peakLeft.exchange(0.0f, std::memory_order_relaxed);
        rightPeak = peakRight.exchange(0.0f, std::memory_order_relaxed);
    }
private:
    struct OscParams { std::atomic<float>* level; std::atomic<float>* pan; std::atomic<float>* cutoff;
                       std::atomic<float>* resonance; std::atomic<float>* octave;
                       std::atomic<float>* semitone; std::atomic<float>* fine; std::atomic<float>* waveform;
                       std::atomic<float>* drive; std::atomic<float>* keyTrack; std::atomic<float>* filterMode;
                       std::atomic<float>* filterBypass; std::atomic<float>* mixer; std::atomic<float>* mute; std::atomic<float>* solo; };
    std::array<OscParams, r6::oscillatorCount> oscParams {};
    struct EnvelopeParams { std::atomic<float>* attack; std::atomic<float>* decay; std::atomic<float>* sustain; std::atomic<float>* release; std::atomic<float>* hold; std::atomic<float>* mode; };
    struct LfoParams { std::atomic<float>* rate; std::atomic<float>* delay; std::atomic<float>* shape; std::atomic<float>* sync; };
    struct RouteParams { std::atomic<float>* source; std::atomic<float>* destination; std::atomic<float>* amount; };
    std::array<EnvelopeParams, 3> auxiliaryParams {};
    std::array<LfoParams, r6::lfoCount> lfoParams {};
    std::array<RouteParams, r6::routeCount> routeParams {};
    std::array<std::atomic<float>*, r6::macroCount> macroParams {};
    std::atomic<float> peakLeft { 0.0f }, peakRight { 0.0f };
    std::array<juce::MemoryBlock, 2> comparisonSlots;
    int activeComparisonSlot = 0;
    std::atomic<float> *master = nullptr, *attack = nullptr, *decay = nullptr,
                       *sustain = nullptr, *release = nullptr, *polyphony = nullptr, *activeRoutes = nullptr,
                       *transpose = nullptr, *bendRange = nullptr, *voiceMode = nullptr, *glide = nullptr, *envelopeHold = nullptr, *envelopeMode = nullptr,
                       *glideMode = nullptr, *unison = nullptr, *detune = nullptr, *spread = nullptr;
    std::unique_ptr<r6::Engine<float>> floatEngine;
    std::unique_ptr<r6::Engine<double>> doubleEngine;
    static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout();
    r6::Settings snapshot() const noexcept;
    template <typename Sample> void process(juce::AudioBuffer<Sample>&, juce::MidiBuffer&, r6::Engine<Sample>&);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(R6SynthProcessor)
};
