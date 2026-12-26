#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kCardCount = 12;
    static constexpr int kLines = 16;
    static constexpr int kTaps = 24;
    static constexpr int kAllpassStages = 4;

    enum ParamIndex
    {
        Predelay,
        EarlyLevel,
        Edge,
        Wash,
        Decay,
        Size,
        DampHigh,
        DampMid,
        DampLow,
        Harmonics,
        ModDepth,
        ModRate,
        Dry,
        Wet,
        EarlyCard,
        TailCard,
        NumParams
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

    juce::RangedAudioParameter& getParam(ParamIndex index) const;
    static const juce::StringArray& getCardNames();

private:
    enum SmoothIndex
    {
        SPredelay, SEarlyGain, SEdge, SWash, SDecay, SSize, SDampHigh, SDampMid, SDampLow,
        SHarmonics, SModDepth, SModRate, SDry, SWet,
        SCardWash, SCardEdge, SCardDelay, SCardCross, SCardHf, SCardMod, SCardHarm,
        NumSmooth
    };

    void updateBlockTargets();
    void processCore(float* left, float* right, int numSamples);
    void refreshCoefficients(double edgeNorm, double decaySeconds, double scale);

    std::array<juce::RangedAudioParameter*, NumParams> params {};
    std::array<juce::SmoothedValue<double>, NumSmooth> smoothers;

    double sampleRate = 44100.0;
    int capacitySamples = 0;

    // Pre-delay, early reflections, diffuser and FDN delay lines.
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> preDelay;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> earlyLine;
    std::array<juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd>, kAllpassStages> allpassLines;
    std::array<juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd>, kLines> fdnLines;

    std::array<double, kTaps> earlyTapGainL {}, earlyTapGainR {};
    std::array<double, kTaps> earlyTapMsL {}, earlyTapMsR {};
    std::array<double, kAllpassStages> allpassMs {};
    std::array<int, kLines> primeSamples {};

    // Shared TPT one-pole coefficients; the state arrays below are per channel.
    double gDcBlock = 0.0, gBandLimit = 0.0, gLowCut = 0.0, gHighCut = 0.0, gEdge = 0.0;
    std::array<double, kLines> dcState {}, bandState {}, lowState {}, highState {};
    std::array<double, 2> edgeState {};
    std::array<double, kLines> lfoPhaseA {}, lfoPhaseB {};
    std::array<double, kLines> lineGain {};
    double lastEdge = -1.0, lastDecay = -1.0, lastScale = -1.0;

    // Mid-body band: JUCE state-variable bandpass, one channel per FDN line.
    juce::dsp::StateVariableTPTFilter<float> midFilter;
    double midBandReciprocalQ = 1.0;

    std::array<float, 512> scratchL {}, scratchR {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
