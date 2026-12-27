#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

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
    double getTailLengthSeconds() const override { return 8.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    struct ScopeFrame
    {
        float left = 0.0f;
        float right = 0.0f;
    };

    static constexpr int kScopeFifoCapacity = 2048;
    int pullScopeFrames(ScopeFrame* dest, int maxFrames) noexcept;

private:
    class Editor;

    enum ParamIndex
    {
        kShift = 0,
        kShiftRange,
        kSideband,
        kDetune,
        kRouting,
        kDelayTime,
        kTempoSync,
        kSyncDiv,
        kFeedback,
        kPingPong,
        kModRate,
        kModDepth,
        kDrive,
        kHpf,
        kLpf,
        kWidth,
        kMix,
        kOutput,
        kNumParams
    };

    // 12-pole Hilbert quadrature network (Costello / Hutchins dome poles) + local quadrature oscillator.
    struct HilbertDome
    {
        static constexpr int kNumStages = 12;
        std::array<double, kNumStages> coeff {};
        std::array<double, kNumStages> xState {};
        std::array<double, kNumStages> yState {};
        double phase = 0.0;

        void prepare(double sampleRate) noexcept;
        void reset() noexcept;
        void processQuad(double input, double& outI, double& outQ) noexcept;
    };

    struct DcBlocker
    {
        double rCoeff = 0.995;
        double gain = 0.9975;
        double x1 = 0.0;
        double y1 = 0.0;

        void prepare(double sampleRate, double cutoffHz) noexcept;
        void reset() noexcept { x1 = 0.0; y1 = 0.0; }
        double process(double x) noexcept;
    };

    struct OnePoleLowpass
    {
        double aCoeff = 0.2;
        double y1 = 0.0;

        void prepare(double sampleRate, double cutoffHz) noexcept;
        void reset() noexcept { y1 = 0.0; }
        double process(double x) noexcept;
    };

    template <typename SampleType>
    void renderBlock(juce::AudioBuffer<SampleType>& buffer);

    double readHostBpm() const noexcept;
    double computeTargetDelaySamples(double hostBpm) const noexcept;
    void snapSmoothersToParameters() noexcept;
    void updateFilterCutoffs(double hpfHz, double lpfHz, bool force) noexcept;
    void pushScopeSample(float leftSample, float rightSample) noexcept;

    std::array<juce::AudioProcessorParameterWithID*, kNumParams> paramByIndex {};

    juce::AudioParameterFloat* pShift = nullptr;
    juce::AudioParameterChoice* pShiftRange = nullptr;
    juce::AudioParameterChoice* pSideband = nullptr;
    juce::AudioParameterFloat* pDetune = nullptr;
    juce::AudioParameterChoice* pRouting = nullptr;

    juce::AudioParameterFloat* pDelayTime = nullptr;
    juce::AudioParameterBool* pTempoSync = nullptr;
    juce::AudioParameterChoice* pSyncDiv = nullptr;
    juce::AudioParameterFloat* pFeedback = nullptr;
    juce::AudioParameterBool* pPingPong = nullptr;

    juce::AudioParameterFloat* pModRate = nullptr;
    juce::AudioParameterFloat* pModDepth = nullptr;
    juce::AudioParameterFloat* pDrive = nullptr;
    juce::AudioParameterFloat* pHpf = nullptr;
    juce::AudioParameterFloat* pLpf = nullptr;

    juce::AudioParameterFloat* pWidth = nullptr;
    juce::AudioParameterFloat* pMix = nullptr;
    juce::AudioParameterFloat* pOutput = nullptr;

    using LinearDelay = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>;
    using TptSvf = juce::dsp::StateVariableTPTFilter<double>;

    std::array<HilbertDome, 2> preDome {};
    std::array<HilbertDome, 2> loopDome {};
    std::array<DcBlocker, 2> dcBlocker {};
    std::array<OnePoleLowpass, 2> antiRunawayLp {};
    std::array<TptSvf, 2> loopHpf {};
    std::array<TptSvf, 2> loopLpf {};
    LinearDelay delayLineL { 192000 };
    LinearDelay delayLineR { 192000 };

    double currentSampleRate = 44100.0;
    int maxDelaySamples = 192000;
    double delayGlideCoeff = 0.0028;
    double smoothedDelaySamples = 14112.0;
    double modPhase = 0.0;
    double lastAppliedHpfHz = -1.0;
    double lastAppliedLpfHz = -1.0;
    bool dspPrepared = false;

    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothShiftHz { 0.6 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothDetuneHz { 0.35 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothFeedback { 0.45 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothModRate { 0.45 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothModDepth { 0.15 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothDrive { 0.10 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothHpfHz { 60.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothLpfHz { 7500.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothWidthPct { 100.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothMixPct { 35.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothOutputDb { 0.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothRouteInLoop { 1.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothPingCross { 1.0 };
    std::array<juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear>, 4> smoothSideband {};

    // Lock-free audio-to-UI metering & vector-dome telemetry.
    juce::AbstractFifo scopeFifo { kScopeFifoCapacity };
    std::array<ScopeFrame, kScopeFifoCapacity> scopeBuffer {};
    int scopeDecimator = 0;

    std::atomic<float> uiInputPeak { 0.0f };
    std::atomic<float> uiOutputPeak { 0.0f };
    std::atomic<float> uiLoopClip { 0.0f };
    std::atomic<float> uiPhaseLeft { 0.0f };
    std::atomic<float> uiPhaseRight { 0.0f };
    std::atomic<float> uiEffectiveDelayMs { 320.0f };
    std::atomic<int> activeQuickPatch { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
