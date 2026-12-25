#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr int kNumLines = 16;
    static constexpr int kNumEarlyTaps = 24;
    static constexpr int kNumDiffuserStages = 4;
    static constexpr double kSafetyClamp = 2.0;            // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackClipCeiling = 0.5;    // -6.02 dBFS static ceiling (DSP_RULES.md §2)
    static constexpr double kStateCeiling = 2.0;           // bounded filter states (DSP_RULES.md §4)

    // Distinct primes at the 44.1 kHz voicing reference (DESIGN.md); pairwise coprime.
    static constexpr std::array<double, kNumLines> kPrimeLengths44 {
        1559.0, 1613.0, 1663.0, 1753.0, 1823.0, 1907.0, 1993.0, 2053.0,
        2129.0, 2213.0, 2311.0, 2399.0, 2473.0, 2579.0, 2687.0, 2791.0
    };

    struct CardFactors
    {
        double lengthScale;
        double decayScale;
        double dampingScale;
        double modulationScale;
        double washAdd;
        double earlyScale;
    };

    static constexpr std::array<CardFactors, 12> kCards {
        CardFactors { 0.85, 0.80, 1.30, 0.50, -0.20, 1.15 }, // Jan - Matsu
        CardFactors { 0.90, 0.85, 1.15, 0.60, -0.10, 1.10 }, // Feb - Ume
        CardFactors { 0.95, 0.90, 1.10, 0.70,  0.00, 1.05 }, // Mar - Sakura
        CardFactors { 1.00, 1.00, 1.00, 0.80,  0.05, 1.00 }, // Apr - Fuji
        CardFactors { 1.00, 1.05, 0.95, 0.90,  0.10, 0.95 }, // May - Shobu
        CardFactors { 1.05, 1.10, 0.85, 1.00,  0.15, 0.90 }, // Jun - Botan
        CardFactors { 1.10, 1.15, 0.80, 1.10,  0.15, 0.85 }, // Jul - Hagi
        CardFactors { 1.15, 1.30, 0.70, 1.20,  0.20, 0.80 }, // Aug - Susuki
        CardFactors { 1.05, 1.00, 0.90, 0.85,  0.10, 0.95 }, // Sep - Kiku
        CardFactors { 1.00, 0.95, 1.00, 0.75,  0.05, 1.10 }, // Oct - Momiji
        CardFactors { 1.20, 1.25, 0.45, 1.90,  0.30, 0.65 }, // Nov - Yanagi
        CardFactors { 1.10, 1.20, 0.75, 1.30,  0.20, 0.85 }  // Dec - Kiri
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

    // Non-owning pointers to the parameters owned by this processor (via the groups).
    juce::AudioParameterFloat* predelayParam = nullptr;
    juce::AudioParameterFloat* earlyParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* dampingParam = nullptr;
    juce::AudioParameterFloat* lowParam = nullptr;
    juce::AudioParameterFloat* modulationParam = nullptr;
    juce::AudioParameterFloat* pigmentParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* outputParam = nullptr;
    juce::AudioParameterChoice* cardParam = nullptr;

    // Lock-free display telemetry, written once per block on the audio thread.
    float getDisplayPeak() const noexcept { return displayPeak.load(std::memory_order_relaxed); }
    float getLineLevel(int line) const noexcept
    {
        return lineLevels[static_cast<size_t>(juce::jlimit(0, kNumLines - 1, line))].load(std::memory_order_relaxed);
    }
    float getWetPeakL() const noexcept { return wetPeakL.load(std::memory_order_relaxed); }
    float getWetPeakR() const noexcept { return wetPeakR.load(std::memory_order_relaxed); }

private:
    struct DiffuserStage
    {
        std::vector<float> inputRing;
        std::vector<float> outputRing;
        int writePos = 0;
        int delaySamples = 1;
    };

    static double sanitize(double value) noexcept
    {
        // Range check, not std::isnan: Release builds use /fp:fast (AGENTS.md §7).
        return (value >= -100.0 && value <= 100.0) ? value : 0.0;
    }

    static double clampState(double value) noexcept
    {
        const double sanitised = sanitize(value);
        return sanitised > kStateCeiling ? kStateCeiling
               : sanitised < -kStateCeiling ? -kStateCeiling
                                            : sanitised;
    }

    void resetDspState();
    void allocateRings(double sampleRate);

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer);

    // Preallocated rings, sized in prepareToPlay only (float: delay lines stay float).
    std::array<std::vector<float>, kMaxChannels> predelayRings;
    std::vector<float> earlyRing;
    std::array<DiffuserStage, kNumDiffuserStages> diffuserStages;
    std::array<std::vector<float>, kNumLines> fdnRings;
    int predelayWritePos = 0;
    int earlyWritePos = 0;
    int fdnWritePos = 0;
    int fdnCapacity = 0;

    std::array<double, kNumLines> dcPrevX {};
    std::array<double, kNumLines> dcPrevY {};
    std::array<double, kNumLines> dampLowState {};
    std::array<double, kNumLines> dampMidState {};
    std::array<double, kNumLines> dampHiState {};
    std::array<double, kNumLines> modPhase {};
    double earlyDcPrevX = 0.0;
    double earlyDcPrevY = 0.0;
    std::array<double, kNumEarlyTaps> earlyTapState {};
    std::array<double, kNumEarlyTaps> earlyTapCoeff {};
    std::array<double, kNumEarlyTaps> earlyTapDelaySamples {};
    std::array<double, kNumEarlyTaps> earlyTapGain {};
    std::array<double, kNumEarlyTaps> earlyPanGainL {};
    std::array<double, kNumEarlyTaps> earlyPanGainR {};

    juce::SmoothedValue<double> predelaySmooth;
    juce::SmoothedValue<double> earlySmooth;
    juce::SmoothedValue<double> sizeSmooth;
    juce::SmoothedValue<double> decaySmooth;
    juce::SmoothedValue<double> washSmooth;
    juce::SmoothedValue<double> dampingHzSmooth;
    juce::SmoothedValue<double> lowHzSmooth;
    juce::SmoothedValue<double> modulationSmooth;
    juce::SmoothedValue<double> pigmentSmooth;
    juce::SmoothedValue<double> mixSmooth;
    juce::SmoothedValue<double> outputGainSmooth;
    juce::SmoothedValue<double> cardLengthSmooth;
    juce::SmoothedValue<double> cardDecaySmooth;
    juce::SmoothedValue<double> cardDampingSmooth;
    juce::SmoothedValue<double> cardModulationSmooth;
    juce::SmoothedValue<double> cardWashSmooth;
    juce::SmoothedValue<double> cardEarlySmooth;

    double currentSampleRate = 44100.0;
    double dcAlpha = 0.0;

    std::atomic<float> displayPeak { 0.0f };
    std::array<std::atomic<float>, kNumLines> lineLevels {};
    std::atomic<float> wetPeakL { 0.0f };
    std::atomic<float> wetPeakR { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
