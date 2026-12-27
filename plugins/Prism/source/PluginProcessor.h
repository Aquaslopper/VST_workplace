#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cstddef>

class PluginProcessor final : public juce::AudioProcessor
{
public:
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
    double getTailLengthSeconds() const override { return 1.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int index) override { juce::ignoreUnused(index); }
    const juce::String getProgramName(int index) override
    {
        juce::ignoreUnused(index);
        return "Default";
    }
    void changeProgramName(int index, const juce::String& newName) override
    {
        juce::ignoreUnused(index, newName);
    }

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    enum Param : size_t
    {
        crossoverParam,
        rateParam,
        rotationParam,
        driveParam,
        mixParam,
        outputParam,
        paramCount
    };

    struct Targets
    {
        double crossover = 1000.0;
        double rate = 0.35;
        double rotation = 0.65;
        double drive = 0.0;
        double mix = 0.35;
        double outputGain = 1.0;
    };

    static constexpr int maxChannels = 2;
    static constexpr int controlInterval = 32;
    static constexpr int maxPreparedBlockSize = 8192;

    std::array<juce::AudioParameterFloat*, paramCount> parameters {};
    Targets readTargets() const noexcept;
    Targets updateTargets();

    static double softClip(double x) noexcept;
    static double sanitiseInput(double x) noexcept;
    static double safetyGuard(double x) noexcept;
    static bool isSane(double x) noexcept;
    static double readParameter(const juce::AudioParameterFloat* parameter) noexcept;
    static double nextSmooth(juce::SmoothedValue<double>& smoother, double target,
                             double minimum, double maximum) noexcept;
    static void balancedPan(double pan, double& left, double& right) noexcept;
    double shapeBand(double x, double amount) noexcept;

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer);

    double currentSampleRate = 44100.0;
    bool prepared = false;
    bool snapToTargets = true;
    int controlCountdown = 0;

    std::array<juce::dsp::LinkwitzRileyFilter<double>, maxChannels> crossovers;
    std::array<juce::dsp::Oscillator<double>, 2> lfos;
    juce::dsp::WaveShaper<double> shaper;

    juce::SmoothedValue<double> crossoverSmooth;
    juce::SmoothedValue<double> rateSmooth;
    juce::SmoothedValue<double> rotationSmooth;
    juce::SmoothedValue<double> driveSmooth;
    juce::SmoothedValue<double> mixSmooth;
    juce::SmoothedValue<double> outputSmooth;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
