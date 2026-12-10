#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>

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
    static constexpr int numErTaps = 8;
    static constexpr double maxPreDelaySeconds = 0.52;

    struct Biquad
    {
        double a0 = 1.0, a1 = 0.0, a2 = 0.0, b1 = 0.0, b2 = 0.0;
        double s1 = 0.0, s2 = 0.0;

        void reset() noexcept { s1 = 0.0; s2 = 0.0; }

        void setLowpass(double freq, double q, double sampleRate) noexcept;
        void setHighpass(double freq, double q, double sampleRate) noexcept;
        void setFirstOrderAllpass(double freq, double sampleRate) noexcept;

        double process(double x) noexcept
        {
            const double y = x * a0 + s1;
            s1 = x * a1 - y * b1 + s2;
            s2 = x * a2 - y * b2;
            return y;
        }
    };

    struct LR4Crossover
    {
        Biquad lp1, lp2, hp1, hp2;

        void reset() noexcept
        {
            lp1.reset();
            lp2.reset();
            hp1.reset();
            hp2.reset();
        }

        void setFrequency(double freq, double sampleRate) noexcept;

        void process(double x, double& lowOut, double& highOut) noexcept
        {
            lowOut = lp2.process(lp1.process(x));
            highOut = hp2.process(hp1.process(x));
        }
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    void resetReverbState();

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

    // Pre-allocated delay buffers
    juce::AudioBuffer<double> preDelayBuffer;
    int preDelayBufferSize = 0;
    int preDelayWritePos = 0;
    double currentPreDelaySamples = 0.0;

    juce::AudioBuffer<double> erBuffer;
    int erBufferSize = 0;
    int erWritePos = 0;

    juce::AudioBuffer<double> diffuserBuffers[numInputDiffusers];
    int diffuserBufferSize = 0;
    int diffuserWritePos = 0;
    std::array<double, numInputDiffusers> currentDiffuserDelays {};

    juce::AudioBuffer<double> tankDiffBuffer;
    int tankDiffBufferSize = 0;
    int tankDiffWritePos = 0;
    std::array<double, numTankDiffusers> currentTankDiffDelays {};

    juce::AudioBuffer<double> fdnBuffer;
    int fdnBufferSize = 0;
    int fdnWritePos = 0;
    std::array<double, numFdnLines> currentFdnDelaySamples {};
    std::array<double, numFdnLines> fdnDampState {};
    std::array<double, 4> lfoPhases {};

    // Gold-plate L/R low-mid dispersion allpasses
    Biquad dispL1, dispL2, dispR1, dispR2;

    // Output tone, crossover & sidechain state
    std::array<Biquad, maxChannels> wetLowCut {};
    std::array<Biquad, maxChannels> wetHighCut {};
    std::array<LR4Crossover, maxChannels> split500Hz {};
    std::array<LR4Crossover, maxChannels> splitLowMono {};
    double scEnvelope = 0.0;

    // Parameter smoothing & sample rate state
    double currentSampleRate = 44100.0;
    double delaySmoothCoef = 0.001;
    bool stateInitialized = false;

    double dryA = 1.0;
    double wetA = 0.35;
    double erA = 0.35;
    double widthA = 1.0;
    double sidechainA = 0.40;
    double duckingA = 0.60;
    double diffusionA = 0.78;
    double volGainA = 1.0;

    uint32_t fpdL = 17;
    uint32_t fpdR = 19;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
