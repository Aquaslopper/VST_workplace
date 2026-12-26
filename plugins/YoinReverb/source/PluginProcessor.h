#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cstdint>
#include <vector>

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

    // FDN prime lengths in samples at 44.1 kHz (28.96-98.62 ms). Exposed for
    // the headless prime/distinctness check; the processor is the source of truth.
    static constexpr int kNumFdnLines = 16;
    static constexpr int kNumCards = 12;
    static constexpr std::array<int, kNumFdnLines> kFdnBaseDelaysAt44100 {
        1277, 1459, 1627, 1861, 2039, 2251, 2437, 2671,
        2843, 3067, 3307, 3517, 3697, 3917, 4129, 4349
    };

    // Per-card macro-topology offsets (values in DESIGN.md §4). Public so the
    // card table can live at file scope in the .cpp.
    struct CardSpec
    {
        float sizeScale;
        float decayScale;
        float washAdd;
        float earlyScale;
        float earlyToneAdd;
        float dampHighAdd;
        float dampMidAdd;
        float dampLowAdd;
        float modDepthScale;
        float modRateScale;
        float mineralAdd;
    };

private:
    using DelayLine = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd>;
    using Smoothed = juce::SmoothedValue<double>;

    static constexpr int kNumInputDiffuserStages = 4;
    static constexpr int kNumEarlyTapsPerChannel = 12;

    struct FdnLine
    {
        DelayLine delay;
        double dcBlockLpState = 0.0; // own 1-pole state (DESIGN.md §1 DC-blocker note)
        juce::dsp::StateVariableTPTFilter<double> dampLowHp;
        juce::dsp::StateVariableTPTFilter<double> dampMidLp;
        juce::dsp::StateVariableTPTFilter<double> dampMidHp;
        juce::dsp::StateVariableTPTFilter<double> dampHighLp;
        int maxDelaySamples = 4;
    };

    struct DiffuserStage
    {
        std::vector<double> xHistory;
        std::vector<double> yHistory;
        int writeIndex = 0;
        int delaySamples = 1;
        double coeff = 0.5;
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer);

    void resetReverbState();
    void updateParameterTargets();
    double readEarlyRing(const std::vector<double>& ring, double delaySamples) const noexcept;
    double processDiffuserChannel(int channel, double input) noexcept;

    // Parameters (plain AudioParameterFloat, no APVTS; see DESIGN.md §3).
    juce::AudioParameterFloat* predelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* earlyToneParam = nullptr;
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
    std::array<juce::AudioParameterFloat*, kNumCards> cardParams {};

    // Smoothing (one shared ramp advance per sample, never per channel).
    Smoothed smoothPredelay, smoothEarlyLevel, smoothEarlyTone, smoothWash;
    Smoothed smoothDecay, smoothSize, smoothDampHigh, smoothDampMid, smoothDampLow;
    Smoothed smoothHarmonics, smoothModDepth, smoothModRate, smoothDry, smoothWet;
    std::array<Smoothed, kNumCards> smoothCards;

    // Pre-delay and early-reflection storage (allocated in prepareToPlay).
    std::array<DelayLine, 2> preDelays;
    std::vector<double> earlyRingL, earlyRingR;
    int earlyRingWrite = 0;
    int earlyRingCapacity = 0;
    std::array<double, 2 * kNumEarlyTapsPerChannel> earlyTapAlpha {};
    std::array<double, 2 * kNumEarlyTapsPerChannel> earlyTapLpState {};

    // Input diffusers: [channel][stage].
    std::array<std::array<DiffuserStage, kNumInputDiffuserStages>, 2> diffusers;

    // FDN lines and Hadamard scattering variants ([variant][row][col], entries +-1).
    std::array<FdnLine, kNumFdnLines> fdnLines;
    std::array<std::array<std::array<int, kNumFdnLines>, kNumFdnLines>, 4> hadamardVariants {};

    // Asynchronous per-line modulation (persisted phase, block-size independent).
    std::array<double, kNumFdnLines> lfoPhase {};

    double currentSampleRate = 44100.0;
    double dcBlockCoeff = 0.0;
    bool prepared = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
