#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override { reset(); }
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
    double getTailLengthSeconds() const override { return 14.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    static constexpr int numStrings = 8;
    static constexpr int maxChannels = 2;

    template <typename SampleType>
    void render(juce::AudioBuffer<SampleType>& buffer);

    juce::AudioParameterFloat* pitchParam = nullptr;
    juce::AudioParameterFloat* tuneParam = nullptr;
    juce::AudioParameterChoice* chordParam = nullptr;
    juce::AudioParameterFloat* ringParam = nullptr;
    juce::AudioParameterFloat* dampParam = nullptr;
    juce::AudioParameterFloat* inputParam = nullptr;
    juce::AudioParameterFloat* hpParam = nullptr;
    juce::AudioParameterBool* holdParam = nullptr;
    juce::AudioParameterFloat* widthParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* levelParam = nullptr;

    // One ring buffer per comb: [channel][string].
    std::array<std::array<juce::AudioBuffer<double>, numStrings>, maxChannels> ringBuffers;
    std::array<std::array<double, numStrings>, maxChannels> dcPrev {};
    std::array<std::array<double, numStrings>, maxChannels> dcState {};
    std::array<std::array<double, numStrings>, maxChannels> dampState {};
    std::array<double, maxChannels> exciterPrevX {};
    std::array<double, maxChannels> exciterPrevOut {};
    std::array<double, numStrings> logRatioCurrent {};
    std::array<double, numStrings> detuneFactors {};

    juce::SmoothedValue<double> pitchSm;
    juce::SmoothedValue<double> tuneSm;
    juce::SmoothedValue<double> ringSm;
    juce::SmoothedValue<double> dampSm;
    juce::SmoothedValue<double> hpSm;
    juce::SmoothedValue<double> inputSm;
    juce::SmoothedValue<double> widthSm;
    juce::SmoothedValue<double> mixSm;
    juce::SmoothedValue<double> levelSm;
    juce::SmoothedValue<double> holdSm;

    double currentSampleRate = 44100.0;
    double dcBlockCoeff = 0.997865; // exp(-2*pi*15/44100), recomputed in reset()
    double chordRatioStep = 0.001;
    int ringCapacity = 0;
    int writePos = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
