#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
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

    // Editor access to the parameters it places (no APVTS in this repo).
    juce::AudioProcessorParameter* findParameter(const char* id) noexcept;

private:
    static constexpr int kNumFdnLines = 16;
    static constexpr int kNumEarlyTaps = 24;
    static constexpr int kNumDiffuserStages = 4;
    static constexpr int kNumCards = 12;

    using Smoothed = juce::SmoothedValue<double>;

    struct Card
    {
        double sizeScale;
        double washDelta;     // percentage points
        double earlyScale;
        double edgeDelta;     // percentage points
        double dampHighDelta; // percentage points
        double dampMidDelta;
        double dampLowDelta;
        double modScale;
        double decayScale;
        double harmonicsDelta; // percentage points
    };

    static const std::array<Card, kNumCards>& cardTable() noexcept;
    static const char* cardName(int index) noexcept;

    template <typename Sample>
    void processAudio(juce::AudioBuffer<Sample>& buffer);

    void resetState() noexcept;
    void snapSmoothersToParameters() noexcept;
    Card cardTarget(int indexA, int indexB, double morph) const noexcept;
    void setSmoothedCard(const Card& card) noexcept;

    // Parameters (plain addParameter, frozen IDs — see DESIGN.md record).
    juce::AudioParameterFloat* preDelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* edgeParam = nullptr;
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
    juce::AudioParameterFloat* morphParam = nullptr;

    Smoothed preDelayMs, earlyLevel, edge, wash, decaySec, sizePct;
    Smoothed dampHigh, dampMid, dampLow, harmonics, modDepth, modRate;
    Smoothed dryGainSmooth, wetGainSmooth;

    // Smoothed card-morph vector (100 ms one-pole crossfade).
    Card cardSm { 0.85, -5.0, 1.10, -20.0, -20.0, -5.0, 0.0, 0.80, 0.90, 0.0 };
    double cardCoef = 0.0;

    double sampleRate = 44100.0;
    bool prepared = false;

    // Precomputed in prepareToPlay (physical units, never per-block).
    double dcBlockerCoef = 0.0;   // 15 Hz
    double dampLp1Coef = 0.0;     // 700 Hz low crossover
    double dampLp2Coef = 0.0;     // 6000 Hz high crossover
    double meanBaseDelaySec = 0.0374;
    std::array<double, kNumFdnLines> baseDelaySec {};
    std::array<double, kNumFdnLines> modRateFactor {};
    std::array<double, kNumEarlyTaps> earlyLenSamples {};
    std::array<double, kNumEarlyTaps> earlyGainL {};
    std::array<double, kNumEarlyTaps> earlyGainR {};
    std::array<int, kNumDiffuserStages> diffuserLenSamples {};

    // Damping frequency-response grid (20 Hz..20 kHz, log), filled in prepare.
    // Per block the worst-case |H_damp| over this grid bounds the RT gain so
    // the effective loop gain stays < 1 at every frequency (DESIGN.md).
    static constexpr int kDampGridSize = 256;
    std::array<double, kDampGridSize> dampGridLowRe {};
    std::array<double, kDampGridSize> dampGridLowIm {};
    std::array<double, kDampGridSize> dampGridMidRe {};
    std::array<double, kDampGridSize> dampGridMidIm {};
    std::array<double, kDampGridSize> dampGridHighRe {};
    std::array<double, kDampGridSize> dampGridHighIm {};

    // Ring buffers (allocated only in prepareToPlay).
    std::vector<float> preBufL, preBufR, earlyBuf;
    std::array<std::vector<float>, kNumFdnLines> fdnBuf;
    std::array<std::array<std::vector<float>, kNumDiffuserStages>, 2> diffuserXBuf;
    std::array<std::array<std::vector<float>, kNumDiffuserStages>, 2> diffuserYBuf;
    int preWrite = 0;
    int earlyWrite = 0;
    int fdnWrite = 0;
    std::array<std::array<int, kNumDiffuserStages>, 2> diffuserWrite {};

    // Per-line recursive state (double, clamped to ±2 on every write).
    std::array<double, kNumFdnLines> dcInPrev {};
    std::array<double, kNumFdnLines> dcOutPrev {};
    std::array<double, kNumFdnLines> dampLp1State {};
    std::array<double, kNumFdnLines> dampLp2State {};
    std::array<double, kNumFdnLines> modPhase {};
    std::array<double, kNumEarlyTaps> earlyLpState {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
