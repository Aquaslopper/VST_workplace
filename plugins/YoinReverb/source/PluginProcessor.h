#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <juce_audio_processors/juce_audio_processors.h>

template <typename SampleType>
class YoinEngine;

class PluginProcessor final : public juce::AudioProcessor
{
public:
    // FDN base delay lengths in samples at 44.1 kHz (Size 100 %, January
    // card): all prime and pairwise coprime. Design constants, see DESIGN.md.
    static constexpr std::array<int, 16> kFdnBaseLengths {
        1163, 1249, 1327, 1409, 1511, 1601, 1699, 1801,
        1907, 2017, 2111, 2237, 2357, 2467, 2593, 2707
    };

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

    // Real per-line FDN levels: written by the audio thread once per block
    // (relaxed atomics), read by the editor on the message thread. 0..1-ish.
    float getFdnLineLevel(int line) const noexcept
    {
        if (line < 0 || line >= static_cast<int>(fdnLineLevels.size()))
            return 0.0f;
        return fdnLineLevels[static_cast<size_t>(line)].load(std::memory_order_relaxed);
    }

private:
    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    // Declared before the engines so the engines (which borrow a pointer to
    // this array during processing) are destroyed first.
    std::array<std::atomic<float>, 16> fdnLineLevels {};

    // Cached parameter objects (no APVTS in this repo). Read once per block
    // in processBlock; never looked up by string on the audio thread.
    juce::AudioParameterFloat* predelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* earlySoftParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* dampHighParam = nullptr;
    juce::AudioParameterFloat* dampMidParam = nullptr;
    juce::AudioParameterFloat* dampLowParam = nullptr;
    juce::AudioParameterFloat* harmonicsParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* dryParam = nullptr;
    juce::AudioParameterFloat* wetParam = nullptr;
    juce::AudioParameterChoice* cardAParam = nullptr;
    juce::AudioParameterChoice* cardBParam = nullptr;
    juce::AudioParameterFloat* cardMorphParam = nullptr;

    std::unique_ptr<YoinEngine<float>> engineFloat;
    std::unique_ptr<YoinEngine<double>> engineDouble;
    bool enginesPrepared = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
