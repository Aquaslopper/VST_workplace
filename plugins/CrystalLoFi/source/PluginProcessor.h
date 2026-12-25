#pragma once

#include "LofiEngine.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <atomic>
#include <memory>

class CrystalLoFiProcessor final : public juce::AudioProcessor
{
public:
    CrystalLoFiProcessor();
    ~CrystalLoFiProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages) override;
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

    // On-screen keyboard (message thread) -> audio thread. Single producer
    // (the editor), single consumer (processBlock); fixed-size ring, drops
    // events when full rather than allocating or blocking.
    void pushUiNote(int noteNumber, bool noteOn, float velocity) noexcept;

    void takePeaks(float& leftPeak, float& rightPeak) noexcept
    {
        leftPeak = peakLeft.exchange(0.0f, std::memory_order_relaxed);
        rightPeak = peakRight.exchange(0.0f, std::memory_order_relaxed);
    }

    int getLastNote() const noexcept { return lastNote.load(std::memory_order_relaxed); }
    int getActiveVoices() const noexcept { return activeVoices.load(std::memory_order_relaxed); }

    juce::AudioProcessorValueTreeState parameters;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    crystal_lofi::Settings snapshotSettings() const noexcept;

    template <typename Sample>
    void processAudio(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midiMessages,
                      crystal_lofi::Engine<Sample>& engine);

    template <typename Sample>
    void handleMidiMessage(const unsigned char* data, int numBytes,
                           crystal_lofi::Engine<Sample>& engine) noexcept;

    std::atomic<float>* waveParameter = nullptr;
    std::atomic<float>* cutoffParameter = nullptr;
    std::atomic<float>* resoParameter = nullptr;
    std::atomic<float>* attackParameter = nullptr;
    std::atomic<float>* decayParameter = nullptr;
    std::atomic<float>* sustainParameter = nullptr;
    std::atomic<float>* releaseParameter = nullptr;
    std::atomic<float>* wowParameter = nullptr;
    std::atomic<float>* crushParameter = nullptr;
    std::atomic<float>* noiseParameter = nullptr;
    std::atomic<float>* volumeParameter = nullptr;

    std::unique_ptr<crystal_lofi::Engine<float>> floatEngine;
    std::unique_ptr<crystal_lofi::Engine<double>> doubleEngine;
    bool prepared = false;

    std::atomic<float> peakLeft { 0.0f };
    std::atomic<float> peakRight { 0.0f };
    std::atomic<int> lastNote { -1 };
    std::atomic<int> activeVoices { 0 };

    static constexpr int uiQueueSize = 64;
    std::array<int, uiQueueSize> uiQueueNotes {};
    std::array<float, uiQueueSize> uiQueueVelocities {};
    std::array<int, uiQueueSize> uiQueueKinds {}; // 1 = note on, 2 = note off
    std::atomic<int> uiQueueHead { 0 };            // written by the message thread
    std::atomic<int> uiQueueTail { 0 };            // written by the audio thread

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CrystalLoFiProcessor)
};
