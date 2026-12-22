#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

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

private:
    static constexpr int maxChannels = 2;
    static constexpr int numFdnLines = 8;
    static constexpr int numInputDiffusers = 4;
    static constexpr int numTankDiffusers = 4;
    static constexpr int filterUpdateInterval = 16;
    static constexpr double maxPreDelaySeconds = 0.52;

    using Delay = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>;
    using Smoothed = juce::SmoothedValue<double>;

    // Exponential glide for delay times, so Room Size and Pre-Delay moves bend smoothly
    struct Glide
    {
        double current = 0.0;
        double target = 0.0;

        double next(double coef) noexcept
        {
            current += (target - current) * coef;
            return current;
        }
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    void resetReverbState();
    void updateParameterTargets();
    void updateToneFilters();

    // Parameters: Space
    juce::AudioParameterFloat* preDelayParam = nullptr;
    juce::AudioParameterFloat* roomSizeParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* diffusionParam = nullptr;

    // Parameters: Tone
    juce::AudioParameterFloat* earlyReflParam = nullptr;
    juce::AudioParameterFloat* lowCutParam = nullptr;
    juce::AudioParameterFloat* highCutParam = nullptr;
    juce::AudioParameterFloat* widthParam = nullptr;

    // Parameters: DeepVerb (Low Mono + Sidechain + sub-knobs Attack/Release/Ducking)
    juce::AudioParameterFloat* lowMonoParam = nullptr;
    juce::AudioParameterFloat* sidechainParam = nullptr;
    juce::AudioParameterFloat* scAttackParam = nullptr;
    juce::AudioParameterFloat* scReleaseParam = nullptr;
    juce::AudioParameterFloat* scDuckingParam = nullptr;

    // Parameters: Output
    juce::AudioParameterFloat* dryParam = nullptr;
    juce::AudioParameterFloat* wetParam = nullptr;
    juce::AudioParameterFloat* volParam = nullptr;

    // Delay networks (allocated in prepareToPlay)
    Delay preDelayLine;
    Delay earlyReflections;
    Delay inputDiffusers; // Channel = stage * 2 + side
    Delay tankDiffusers;
    Delay tank;

    // Filters, envelope & modulation
    juce::dsp::FirstOrderTPTFilter<double> tankDamping;
    std::array<juce::dsp::FirstOrderTPTFilter<double>, 4> dispersion; // L1, L2, R1, R2
    juce::dsp::StateVariableTPTFilter<double> wetLowCut;
    juce::dsp::StateVariableTPTFilter<double> wetHighCut;
    juce::dsp::LinkwitzRileyFilter<double> duckingSplit;
    juce::dsp::LinkwitzRileyFilter<double> lowMonoSplit;
    juce::dsp::BallisticsFilter<double> duckingEnvelope;
    std::array<juce::dsp::Oscillator<double>, numFdnLines> lfos;

    // Delay-time glides
    double glideCoef = 0.001;
    Glide preDelayGlide, earlyGlide, diffuserGlide, tankDiffuserGlide, tankGlide;

    // Control smoothing
    Smoothed dryLevel, wetLevel, earlyLevel, widthAmount, sidechainAmount, duckingAmount, diffusionAmount, outputGain;
    Smoothed dampingHz, dampingMix, lowCutHz, highCutHz, lowMonoHz, lowMonoMix;
    std::array<Smoothed, numFdnLines> decayGains;

    double currentSampleRate = 44100.0;
    bool prepared = false;
    bool snapToTargets = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
