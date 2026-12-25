#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int kNumLines = 16;
    static constexpr int kNumTaps = 24;
    static constexpr int kNumDiffStages = 4;
    static constexpr int kMaxChannels = 2;
    static constexpr double kSafetyClamp = 2.0;            // +6 dBFS hard guard (AGENTS.md §7)
    static constexpr double kFeedbackClipCeiling = 0.5;    // -6.02 dBFS static ceiling (DSP_RULES.md §2)
    static constexpr double kStateCeiling = 2.0;           // bounded filter states (DSP_RULES.md §4)
    static constexpr double kInjectionGain = 2.0;          // [DESIGN] gain staging, DESIGN.md
    static constexpr double kWetTapScale = 0.75;           // [DESIGN] gain staging, DESIGN.md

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
    juce::AudioParameterFloat* edgeParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* dampHighParam = nullptr;
    juce::AudioParameterFloat* dampMidParam = nullptr;
    juce::AudioParameterFloat* dampLowParam = nullptr;
    juce::AudioParameterFloat* pigmentParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterChoice* cardParam = nullptr;

    // Lock-free display telemetry, written once per block on the audio thread.
    float getDisplayPeak() const noexcept { return displayPeak.load(std::memory_order_relaxed); }

    // Per-FDN-line telemetry for the editor's field display: RMS of the
    // line's shaped loop signal over the last block, and its last-sample
    // modulation deviation in samples (drift * depth * length).
    float getLineLevel(int line) const noexcept
    {
        return (line >= 0 && line < kNumLines)
                   ? lineLevels[static_cast<size_t>(line)].load(std::memory_order_relaxed)
                   : 0.0f;
    }
    float getLineModDev(int line) const noexcept
    {
        return (line >= 0 && line < kNumLines)
                   ? lineModDevs[static_cast<size_t>(line)].load(std::memory_order_relaxed)
                   : 0.0f;
    }

    // Copies the last numSamples output samples (oldest first) from the
    // lock-free waveform ring. Safe to call from the message thread.
    void copyWaveform(float* leftOut, float* rightOut, int numSamples) const noexcept
    {
        const int head = waveformHead.load(std::memory_order_relaxed);
        const int count = juce::jlimit(0, kWaveformSize, numSamples);
        const int start = head - count;
        for (int i = 0; i < count; ++i)
        {
            const int idx = (start + i) & kWaveformMask;
            leftOut[i] = waveformLeft[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
            rightOut[i] = waveformRight[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
        }
    }

private:
    struct CardMacro
    {
        double decayScale;
        double sizeScale;
        double washAdd;
        double dampHighAdd;
        double dampMidAdd;
        double dampLowAdd;
        double earlyAdd;
        double modScale;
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
    void updateBlockTargets(bool initialiseSmoothers);
    const CardMacro& cardMacroForIndex(int index) const noexcept;
    double readLinear(const float* ring, int mask, int writePos, double delaySamples) const noexcept;
    double readCubicClamped(const float* ring, int mask, int writePos, double delaySamples) const noexcept;

    template <typename SampleType>
    void processInternal(juce::AudioBuffer<SampleType>& buffer);

    // Hadamard signs H[row][col] in {-1, +1}, Sylvester construction.
    std::array<int, kNumLines * kNumLines> hadamardSigns {};

    // Rings (pow2 capacity, allocated in prepareToPlay).
    std::array<std::vector<float>, kNumLines> fdnRings;
    std::array<std::vector<float>, kMaxChannels> predelayRings;
    std::array<std::vector<float>, kMaxChannels> earlyRings;
    std::array<std::array<std::vector<float>, kNumDiffStages>, kMaxChannels> diffRings;
    std::array<int, kNumLines> fdnMasks {};
    std::array<double, kNumLines> fdnBaseSamples {};
    std::array<int, kMaxChannels> predelayMasks {};
    std::array<int, kMaxChannels> earlyMasks {};
    std::array<std::array<int, kNumDiffStages>, kMaxChannels> diffMasks {};
    std::array<double, kNumDiffStages> diffDelaySamples {};
    std::array<double, kNumTaps> tapDelaySamplesL {};
    std::array<double, kNumTaps> tapDelaySamplesR {};
    std::array<double, kNumTaps> tapGainL {};
    std::array<double, kNumTaps> tapGainR {};

    int fdnWritePos = 0;
    int predelayWritePos = 0;
    int earlyWritePos = 0;
    std::array<int, kNumDiffStages> diffPos {};

    // Per-line / per-channel recursive state (double, clamped to ±2 on write).
    std::array<double, kNumLines> dcPrevX {};
    std::array<double, kNumLines> dcPrevY {};
    std::array<double, kNumLines> dampLp120 {};
    std::array<double, kNumLines> dampLp1000 {};
    std::array<double, kNumLines> modPhase {};
    std::array<double, kMaxChannels> wetDcPrevX {};
    std::array<double, kMaxChannels> wetDcPrevY {};
    std::array<std::array<double, kNumTaps>, kMaxChannels> earlyLpState {};

    double predelaySmoothedSamples = 0.0;
    double predelayTargetSamples = 0.0;
    double currentSampleRate = 44100.0;
    double dcAlpha = 0.0;
    double glideAlpha = 0.0;
    double dampCoeff120 = 0.0;
    double dampCoeff1000 = 0.0;
    double edgeDarkCoeff = 0.0;

    juce::SmoothedValue<double> earlyDbSmooth;
    juce::SmoothedValue<double> edgeCoeffSmooth;
    juce::SmoothedValue<double> washSmooth;
    juce::SmoothedValue<double> sizeSmooth;
    juce::SmoothedValue<double> dampHighDbSmooth;
    juce::SmoothedValue<double> dampMidDbSmooth;
    juce::SmoothedValue<double> dampLowDbSmooth;
    juce::SmoothedValue<double> pigmentSmooth;
    juce::SmoothedValue<double> modDepthSmooth;
    juce::SmoothedValue<double> modRateSmooth;
    juce::SmoothedValue<double> mixSmooth;
    std::array<juce::SmoothedValue<double>, kNumLines> decayGainSmooth;
    juce::SmoothedValue<double> cardDecaySmooth;
    juce::SmoothedValue<double> cardSizeSmooth;
    juce::SmoothedValue<double> cardWashSmooth;
    juce::SmoothedValue<double> cardDampHighSmooth;
    juce::SmoothedValue<double> cardDampMidSmooth;
    juce::SmoothedValue<double> cardDampLowSmooth;
    juce::SmoothedValue<double> cardEarlySmooth;
    juce::SmoothedValue<double> cardModSmooth;

    std::atomic<float> displayPeak { 0.0f };
    std::array<std::atomic<float>, kNumLines> lineLevels {};
    std::array<std::atomic<float>, kNumLines> lineModDevs {};

    // Stereo wet-tap sign vectors applied to the clipped feedback vector.
    // Deliberately NOT Hadamard rows: tapping the post-Hadamard vector with
    // Hadamard rows collapses each tap to a single line (H*H = 16I). These
    // fixed hash-derived sign rows are mutually orthogonal (dot = 0) and
    // every one of the 16 lines contributes to both taps. Same 0.25 scale
    // and |feedback| <= 0.5 bound as before, so the wet hard bound stays
    // kWetTapScale * 0.25 * 16 * 0.5 = 1.5.
    static constexpr std::array<int, kNumLines> kWetSignL {
        1, -1, 1, -1, 1, -1, 1, -1, -1, 1, 1, 1, 1, 1, 1, 1
    };
    static constexpr std::array<int, kNumLines> kWetSignR {
        -1, -1, -1, -1, 1, 1, 1, -1, 1, 1, -1, -1, 1, -1, -1, 1
    };

    // Output waveform ring for the editor's live display: plain index
    // advanced on the audio thread, snapshot head published per block,
    // slots are relaxed atomics so the message thread can read safely.
    static constexpr int kWaveformSize = 2048;
    static constexpr int kWaveformMask = kWaveformSize - 1;
    std::array<std::atomic<float>, kWaveformSize> waveformLeft {};
    std::array<std::atomic<float>, kWaveformSize> waveformRight {};
    std::atomic<int> waveformHead { 0 };
    int waveformWriteIndex = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
