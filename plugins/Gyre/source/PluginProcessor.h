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
    void reset() override;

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

private:
    enum ParamIndex
    {
        paramShift = 0,
        paramMotion,
        paramDepth,
        paramSpread,
        paramDelay,
        paramFeedback,
        paramMix,
        paramOutput,
        numParameters
    };

    static constexpr int maxChannels = 2;
    static constexpr int quadratureSections = 4;

    // One second-order allpass of the 90 degree phase-difference network:
    // y[n] = a^2 * (x[n] + y[n-2]) - x[n-2].
    struct AllpassSection
    {
        double coeff2 = 0.0;
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

        void reset() noexcept;
        void setCoefficient(double a) noexcept;
        double process(double input) noexcept;
    };

    // Analytic-signal pair: real part from the narrow-pole chain, imaginary part
    // from the wide-pole chain plus the one-sample delay the pair requires.
    struct QuadraturePair
    {
        std::array<AllpassSection, quadratureSections> realChain;
        std::array<AllpassSection, quadratureSections> imagChain;
        double imagDelay = 0.0;

        void reset() noexcept;
        void process(double input, double& realOut, double& imagOut) noexcept;
    };

    struct SineTable
    {
        static constexpr int size = 2048;
        std::array<double, size + 1> values {};
        void fill() noexcept;
        double at(double phase01) const noexcept;
    };

    template <typename SampleType>
    void renderBlock(juce::AudioBuffer<SampleType>& buffer);

    void resetDspState();
    void updateFilterCutoffs();

    std::array<juce::AudioParameterFloat*, numParameters> params {};

    std::array<QuadraturePair, maxChannels> quadrature;
    std::array<double, maxChannels> oscillatorPhase {};

    juce::dsp::StateVariableTPTFilter<double> loopHighpass;
    juce::dsp::StateVariableTPTFilter<double> loopLowpass;
    juce::dsp::StateVariableTPTFilter<double> wetHighpass;
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> delayLine;

    juce::SmoothedValue<double> shiftSmoother;
    juce::SmoothedValue<double> motionSmoother;
    juce::SmoothedValue<double> depthSmoother;
    juce::SmoothedValue<double> spreadSmoother;
    juce::SmoothedValue<double> feedbackSmoother;
    juce::SmoothedValue<double> mixSmoother;
    juce::SmoothedValue<double> outputSmoother;

    SineTable sineTable;

    double lfoPhase = 0.0;
    double delaySamples = 1.0;
    double currentSampleRate = 44100.0;
    int maxDelaySamples = 4;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
