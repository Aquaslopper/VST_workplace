#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kMaxChannels = 2;
    static constexpr int kNumLines = 16;
    static constexpr int kNumTaps = 24;
    static constexpr int kNumCards = 12;
    static constexpr double kSafetyClamp = 2.0;          // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackClipCeiling = 0.5;  // -6.02 dBFS static ceiling (DSP_RULES.md §2)
    static constexpr double kStateCeiling = 2.0;         // bounded filter states (DSP_RULES.md §4)
    static constexpr double kReferenceRate = 44100.0;    // voicing reference (realtime-safety-rules.md B3)
    static constexpr double kMaxPreDelayMs = 200.0;
    static constexpr double kMaxModDepthMs = 1.2;        // absolute excursion at Mod Depth 100 % [DESIGN]
    static constexpr double kMaxFeedbackGain = 0.99;     // never binds legally (max legal is 0.98533)

    // Mutually prime FDN base lengths, samples at the 44.1 kHz reference.
    static constexpr std::array<int, kNumLines> kBaseLengthsPrime {
        1559, 1613, 1663, 1741, 1787, 1831, 1907, 1973,
        2017, 2089, 2143, 2203, 2273, 2339, 2411, 2473
    };
    // Schroeder all-pass stage delays, samples at the same reference.
    static constexpr std::array<int, 4> kDiffuserDelaysPrime { 131, 197, 257, 337 };

    struct EarlyTap
    {
        float timeMs;
        float pan;     // -1 (left) .. +1 (right)
        float rawGain; // > 0, non-increasing; normalised per channel in prepare
    };

    static constexpr std::array<EarlyTap, kNumTaps> kEarlyTaps {{
        {   6.0f, -0.80f, 1.00f }, {  10.0f, -0.30f, 0.88f }, {  14.5f,  0.60f, 0.80f },
        {  19.0f,  0.10f, 0.72f }, {  24.0f, -0.55f, 0.65f }, {  29.5f,  0.85f, 0.58f },
        {  35.0f, -0.15f, 0.52f }, {  40.5f,  0.45f, 0.47f }, {  46.0f, -0.70f, 0.42f },
        {  52.0f,  0.25f, 0.38f }, {  58.0f, -0.40f, 0.34f }, {  64.0f,  0.70f, 0.31f },
        {  71.0f, -0.60f, 0.28f }, {  78.0f,  0.40f, 0.25f }, {  85.0f, -0.20f, 0.23f },
        {  92.0f,  0.80f, 0.21f }, {  99.0f, -0.85f, 0.19f }, { 105.5f, 0.15f, 0.17f },
        { 111.0f, -0.45f, 0.15f }, { 116.5f,  0.62f, 0.14f }, { 121.5f, -0.10f, 0.12f },
        { 126.0f,  0.50f, 0.11f }, { 130.5f, -0.65f, 0.10f }, { 134.5f,  0.30f, 0.09f }
    }};

    struct CardCoefficients
    {
        double sizeMul;
        double decayMul;
        double washAdd;
        double dampHighOffsetDb;
        double modMul;
        double earlyMul;
    };

    static constexpr const char* kCardNames[kNumCards] {
        "Jan - Matsu",       "Feb - Ume",            "Mar - Sakura",
        "Apr - Wisteria",    "May - Iris",           "Jun - Peony",
        "Jul - Lespedeza",   "Aug - Susuki",         "Sep - Chrysanthemum",
        "Oct - Maple",       "Nov - Willow in Rain", "Dec - Paulownia"
    };

    // Month order; November (index 10) is the neutral reference.
    static constexpr std::array<CardCoefficients, kNumCards> kCards {{
        { 0.78, 0.70, -0.28,  4.0, 0.55, 1.20 },
        { 0.85, 0.80, -0.15,  2.0, 0.75, 1.10 },
        { 1.00, 0.95,  0.02,  0.5, 0.90, 1.05 },
        { 1.08, 1.05,  0.08, -1.0, 1.15, 0.95 },
        { 0.92, 0.88, -0.05,  1.5, 0.85, 1.10 },
        { 1.15, 1.15,  0.10, -2.0, 1.25, 0.90 },
        { 1.05, 1.00,  0.05, -0.5, 1.00, 1.00 },
        { 1.32, 1.50,  0.12, -3.0, 1.45, 0.85 },
        { 1.10, 1.10, -0.10,  1.0, 0.70, 1.05 },
        { 0.98, 0.92, -0.18,  2.5, 0.80, 1.15 },
        { 1.00, 1.00,  0.00,  0.0, 1.00, 1.00 },
        { 1.22, 1.28,  0.18, -4.0, 1.65, 0.80 }
    }};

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
    juce::AudioParameterFloat* preDelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* edgeParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* dampHighParam = nullptr;
    juce::AudioParameterFloat* dampMidParam = nullptr;
    juce::AudioParameterFloat* dampLowParam = nullptr;
    juce::AudioParameterFloat* mineralParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* cardParam = nullptr;

    double getSampleRateHz() const noexcept { return currentSampleRate; }
    float getDisplayPeak() const noexcept { return displayPeak.load(std::memory_order_relaxed); }

private:
    struct Ring
    {
        std::vector<float> buffer;
        int mask = 0; // capacity - 1 (capacity is a power of two)

        void prepare(int requiredSamples)
        {
            int capacity = 16;
            while (capacity < requiredSamples)
                capacity <<= 1;
            buffer.assign(static_cast<size_t>(capacity), 0.0f);
            mask = capacity - 1;
        }

        void clear() noexcept { std::fill(buffer.begin(), buffer.end(), 0.0f); }
        float at(std::int64_t index) const noexcept
        {
            return buffer[static_cast<size_t>(index & mask)];
        }
        void write(std::int64_t index, float value) noexcept
        {
            buffer[static_cast<size_t>(index & mask)] = value;
        }
    };

    struct BiquadState
    {
        double s1 = 0.0;
        double s2 = 0.0;
    };

    struct BiquadCoeffs
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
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
    double readCubicClamped(const Ring& ring, double readPosition) const noexcept;

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer);

    std::array<Ring, kNumLines> fdnRings;
    std::array<Ring, kMaxChannels> preDelayRings;
    Ring earlyRing;
    // [channel][stage]: input-history and output-history rings for the all-passes.
    std::array<std::array<Ring, 4>, kMaxChannels> diffuserXRings;
    std::array<std::array<Ring, 4>, kMaxChannels> diffuserYRings;

    juce::SmoothedValue<double> preDelaySmooth;
    juce::SmoothedValue<double> earlyGainSmooth;
    juce::SmoothedValue<double> edgeSmooth;      // smoothed 0..1, coeff derived per sample
    juce::SmoothedValue<double> washSmooth;
    juce::SmoothedValue<double> decaySmooth;
    juce::SmoothedValue<double> sizeSmooth;
    juce::SmoothedValue<double> dampHighSmooth;  // smoothed linear gains (0,1]
    juce::SmoothedValue<double> dampMidSmooth;
    juce::SmoothedValue<double> dampLowSmooth;
    juce::SmoothedValue<double> mineralSmooth;
    juce::SmoothedValue<double> modDepthSmooth;
    juce::SmoothedValue<double> modRateSmooth;
    juce::SmoothedValue<double> mixSmooth;
    juce::SmoothedValue<double> cardSmooth;

    std::array<double, kNumLines> dcPrevX {};
    std::array<double, kNumLines> dcPrevY {};
    std::array<std::array<BiquadState, 3>, kNumLines> dampStates {};
    std::array<double, kNumTaps> earlyTapStates {};
    std::array<double, kNumLines> modPhases {};
    std::array<double, kNumLines> smoothedLengths {};
    std::array<double, kNumLines> injL {};
    std::array<double, kNumLines> injR {};
    std::array<double, kNumLines> outL {};
    std::array<double, kNumLines> outR {};
    std::array<double, kNumLines> modRateFactors {};
    std::array<std::array<double, kNumTaps>, kMaxChannels> earlyTapGains {};
    std::array<double, 3> dampCos {};
    std::array<double, 3> dampSin {};
    std::array<double, 3> dampAlpha {};

    double currentSampleRate = 44100.0;
    double dcAlpha = 0.0;        // 15 Hz DC-blocker pole
    double glideAlpha = 0.0;     // 20 Hz delay-length glide
    double smoothedPreDelay = 0.0;
    std::int64_t writeCounter = 0;
    int fdnMaxLength = 0;        // largest legal read length, samples (ring safety clamp)

    std::atomic<float> displayPeak { 0.0f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
