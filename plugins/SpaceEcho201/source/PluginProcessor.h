#pragma once

#include "SpaceEchoDSP.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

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

    juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    float getVuLevel() const noexcept { return vuLevelAtomic.load(std::memory_order_relaxed); }
    bool isPeakLit() const noexcept { return peakAtomic.load(std::memory_order_relaxed); }
    int getCurrentModeIndex() const noexcept { return modeAtomic.load(std::memory_order_relaxed); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer, space_echo::SpaceEchoDSP<SampleType>& engine);

    juce::AudioProcessorValueTreeState apvts;

    std::atomic<float>* modeParam = nullptr;
    std::atomic<float>* repeatRateParam = nullptr;
    std::atomic<float>* intensityParam = nullptr;
    std::atomic<float>* echoVolParam = nullptr;
    std::atomic<float>* reverbVolParam = nullptr;
    std::atomic<float>* bassParam = nullptr;
    std::atomic<float>* trebleParam = nullptr;
    std::atomic<float>* driveParam = nullptr;
    std::atomic<float>* ageParam = nullptr;
    std::atomic<float>* directDryParam = nullptr;

    space_echo::SpaceEchoDSP<float> dspFloat;
    space_echo::SpaceEchoDSP<double> dspDouble;

    std::atomic<float> vuLevelAtomic { 0.0f };
    std::atomic<bool> peakAtomic { false };
    std::atomic<int> modeAtomic { 7 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
