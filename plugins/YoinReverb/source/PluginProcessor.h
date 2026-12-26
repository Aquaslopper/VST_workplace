#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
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

    // Public parameter pointers for editor binding
    juce::AudioParameterFloat* preDelayParam = nullptr;
    juce::AudioParameterFloat* earlyLevelParam = nullptr;
    juce::AudioParameterFloat* earlySoftParam = nullptr;
    juce::AudioParameterFloat* washParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sizeParam = nullptr;
    juce::AudioParameterFloat* dampHighParam = nullptr;
    juce::AudioParameterFloat* dampMidParam = nullptr;
    juce::AudioParameterFloat* dampLowParam = nullptr;
    juce::AudioParameterFloat* harmonicsParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* dryLevelParam = nullptr;
    juce::AudioParameterFloat* wetLevelParam = nullptr;
    juce::AudioParameterChoice* cardParam = nullptr;

    static const juce::StringArray cardNames;

private:
    template <typename SampleType>
    void processBlockInternal(juce::AudioBuffer<SampleType>& buffer);

    static constexpr int numTaps = 24;
    static constexpr int numDiffusers = 4;
    static constexpr int numFdn = 16;
    static constexpr int maxPreDelaySamples = 96000;
    static constexpr int fdnBufferSize = 65536; // power of 2 ring buffer
    static constexpr int fdnBufferMask = fdnBufferSize - 1;

    struct EarlyTap
    {
        float delayMs;
        float gainL;
        float gainR;
    };
    static const std::array<EarlyTap, numTaps> earlyLattice;

    struct CardProfile
    {
        float sizeMult;
        float diffBias;
        float modMult;
        float dampHighMult;
        float decayMult;
        float harmonicsMult;
        float earlyMult;
    };
    static const std::array<CardProfile, 12> cardProfiles;

    // Pre-delay buffer
    std::vector<float> preDelayBufferL;
    std::vector<float> preDelayBufferR;
    int preDelayWritePos = 0;

    // Early reflections filter states
    float earlyFilterStateL = 0.0f;
    float earlyFilterStateR = 0.0f;

    // Schroeder Allpass Diffusers (4 stages x 2 channels)
    struct AllpassDiffuser
    {
        std::vector<float> buffer;
        int writePos = 0;
        int delaySamples = 100;
        void reset(int size)
        {
            buffer.assign(static_cast<size_t>(size), 0.0f);
            writePos = 0;
            delaySamples = size;
        }
        inline float process(float in, float coeff) noexcept
        {
            if (buffer.empty()) return in;
            const float bufOut = buffer[static_cast<size_t>(writePos)];
            const float w = in - coeff * bufOut;
            const float out = bufOut + coeff * w;
            buffer[static_cast<size_t>(writePos)] = w;
            writePos = (writePos + 1) % delaySamples;
            return out;
        }
    };
    std::array<AllpassDiffuser, numDiffusers> diffusersL;
    std::array<AllpassDiffuser, numDiffusers> diffusersR;

    // 16-channel FDN
    struct FdnChannel
    {
        std::vector<float> buffer;
        int writePos = 0;
        int basePrimeSamples = 1000;
        float currentDelaySamples = 1000.0f;

        // In-loop DC blocker state (15 Hz)
        float dcX1 = 0.0f;
        float dcY1 = 0.0f;

        // In-loop 3-band damping filter states
        float lpState = 0.0f;
        float hpState = 0.0f;
        float midState = 0.0f;

        // Wandering LFO phase
        double lfoPhase = 0.0;
        double lfoRateMult = 1.0;
    };
    std::array<FdnChannel, numFdn> fdnChannels;

    // Smoothed parameter values
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedPreDelay;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedEarlyLevel;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedEarlySoft;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedWash;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedDecay;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedSize;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedDampHigh;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedDampMid;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedDampLow;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedHarmonics;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedModDepth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedModRate;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedDry;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedWet;

    double currentSampleRate = 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
