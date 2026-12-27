#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    bool supportsDoublePrecisionProcessing() const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;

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

    // The one vowel definition (DESIGN.md §2): bilinear interpolation in
    // log2(frequency) over the Peterson & Barney corner vowels.
    // front01: 1 = fully front, 0 = fully back. open01: 1 = fully open.
    static std::array<double, 3> formantFrequencies(double front01, double open01) noexcept;

    // Block peaks for the editor meters; written on the audio thread
    // (relaxed), read on the message thread.
    std::atomic<float> inputPeak { 0.0f };
    std::atomic<float> outputPeak { 0.0f };

private:
    static constexpr int maxChannels = 2;
    static constexpr int numFormants = 3;

    using Smoothed = juce::SmoothedValue<double>;
    using Bank = std::array<std::array<juce::dsp::StateVariableTPTFilter<float>, numFormants>, maxChannels>;
    using BankDouble = std::array<std::array<juce::dsp::StateVariableTPTFilter<double>, numFormants>, maxChannels>;

    // log2 of the corner formant table, built once in the constructor so
    // the audio thread never evaluates log2 per sample.
    std::array<std::array<double, numFormants>, 4> logCornerFormants {};

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    template <typename SampleType, typename BankType>
    void processWithBank(juce::AudioBuffer<SampleType>& buffer, BankType& banks);

    void resetState();
    void updateParameterTargets();

    juce::AudioParameterFloat* frontParam = nullptr;
    juce::AudioParameterFloat* openParam = nullptr;
    juce::AudioParameterFloat* shiftParam = nullptr;
    juce::AudioParameterFloat* resonanceParam = nullptr;
    juce::AudioParameterFloat* envParam = nullptr;
    juce::AudioParameterFloat* spreadParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* levelParam = nullptr;

    Smoothed frontSmoothed, openSmoothed, shiftSmoothed, resonanceSmoothed,
             envSmoothed, spreadSmoothed, mixSmoothed, levelSmoothed;

    Bank banksFloat;
    BankDouble banksDouble;

    double sampleRate = 44100.0;
    double envAttackCoef = 0.0;
    double envReleaseCoef = 0.0;
    double envLevel = 0.0;
    bool prepared = false;
    bool snapToTargets = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
