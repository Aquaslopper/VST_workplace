#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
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
    static constexpr int kNumVoices = 8;
    static constexpr int kMaxDelayMs = 600;

    struct DCBlocker
    {
        double x1 = 0.0;
        double y1 = 0.0;
        double r = 0.9978;

        void prepare(double sampleRate) noexcept
        {
            const double sr = (sampleRate > 1.0) ? sampleRate : 44100.0;
            constexpr double twoPi = 6.28318530717958647692;
            r = std::exp(-twoPi * 15.0 / sr);
            reset();
        }

        void reset() noexcept
        {
            x1 = 0.0;
            y1 = 0.0;
        }

        double process(double x) noexcept
        {
            if (!(x >= -100.0 && x <= 100.0))
                x = 0.0;
            double y = x - x1 + r * y1;
            if (!(y >= -100.0 && y <= 100.0))
            {
                x1 = 0.0;
                y1 = 0.0;
                return 0.0;
            }
            x1 = x;
            y1 = y;
            return y;
        }
    };

    struct TPTSVF
    {
        double ic1eq = 0.0;
        double ic2eq = 0.0;

        void reset() noexcept
        {
            ic1eq = 0.0;
            ic2eq = 0.0;
        }

        double processLP(double v0, double g, double k) noexcept
        {
            const double a1 = 1.0 / (1.0 + g * (g + k));
            const double a2 = g * a1;
            const double a3 = g * a2;
            const double v3 = v0 - ic2eq;
            const double v1 = a1 * ic1eq + a2 * v3;
            const double v2 = ic2eq + a2 * ic1eq + a3 * v3;
            double next1 = 2.0 * v1 - ic1eq;
            double next2 = 2.0 * v2 - ic2eq;
            ic1eq = (next1 >= -100.0 && next1 <= 100.0) ? next1 : 0.0;
            ic2eq = (next2 >= -100.0 && next2 <= 100.0) ? next2 : 0.0;
            return (v2 >= -100.0 && v2 <= 100.0) ? v2 : 0.0;
        }
    };

    enum class EnvStage : uint8_t
    {
        Idle,
        Attack,
        Decay,
        Sustain,
        Release
    };

    struct Voice
    {
        bool active = false;
        bool held = false;
        bool sustained = false;
        int midiNote = -1;
        uint64_t age = 0;

        double baseFreq = 440.0;
        double velocity = 0.0;
        double panL = 0.70710678;
        double panR = 0.70710678;

        double phaseA = 0.0;
        double phaseB = 0.0;
        double phaseShimmer = 0.0;

        double airEnv = 0.0;
        double airFilter = 0.0;

        EnvStage envStage = EnvStage::Idle;
        double envValue = 0.0;
        double releaseStart = 0.0;

        TPTSVF filterL;
        TPTSVF filterR;

        void reset() noexcept
        {
            active = false;
            held = false;
            sustained = false;
            midiNote = -1;
            phaseA = 0.0;
            phaseB = 0.0;
            phaseShimmer = 0.0;
            airEnv = 0.0;
            airFilter = 0.0;
            envStage = EnvStage::Idle;
            envValue = 0.0;
            releaseStart = 0.0;
            filterL.reset();
            filterR.reset();
        }
    };

    struct BlockParams
    {
        double morph = 0.35;
        double shimmer = 0.40;
        double detune = 0.22;
        double air = 0.18;
        double cutoffHz = 3800.0;
        double resoQ = 1.25;
        double envAmt = 0.45;
        double attackMs = 65.0;
        double decayMs = 420.0;
        double sustain = 0.68;
        double releaseMs = 950.0;
        double motion = 0.30;
        double space = 0.38;
        double drive = 0.12;
        double levelDb = -6.0;
    };

    void handleMidiMessage(const juce::MidiMessage& msg) noexcept;
    void noteOn(int midiNote, float velocity) noexcept;
    void noteOff(int midiNote) noexcept;
    void allNotesOff() noexcept;
    double nextNoise() noexcept;
    BlockParams readParams() const noexcept;
    void resetDspState() noexcept;

    template <typename SampleType>
    void processBuffer(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages) noexcept;

    // Parameters (owned by AudioProcessor via addParameterGroup)
    juce::AudioParameterFloat* morphParam = nullptr;
    juce::AudioParameterFloat* shimmerParam = nullptr;
    juce::AudioParameterFloat* detuneParam = nullptr;
    juce::AudioParameterFloat* airParam = nullptr;

    juce::AudioParameterFloat* cutoffParam = nullptr;
    juce::AudioParameterFloat* resoParam = nullptr;
    juce::AudioParameterFloat* envAmtParam = nullptr;

    juce::AudioParameterFloat* attackParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sustainParam = nullptr;
    juce::AudioParameterFloat* releaseParam = nullptr;

    juce::AudioParameterFloat* motionParam = nullptr;
    juce::AudioParameterFloat* spaceParam = nullptr;
    juce::AudioParameterFloat* driveParam = nullptr;
    juce::AudioParameterFloat* levelParam = nullptr;

    // Runtime state (preallocated off the audio thread)
    double currentSampleRate = 44100.0;
    uint64_t noteCounter = 0;
    double pitchBendSemis = 0.0;
    bool sustainPedalDown = false;
    double lfoPhase = 0.0;
    uint32_t rngState = 0x9E3779B9u;

    std::array<Voice, kNumVoices> voices {};

    // Stereo sympathetic halo delay
    std::vector<double> delayBufL;
    std::vector<double> delayBufR;
    size_t delayWritePos = 0;
    double delayDampL = 0.0;
    double delayDampR = 0.0;
    DCBlocker delayDcL;
    DCBlocker delayDcR;

    // Final DC blockers
    DCBlocker outDcL;
    DCBlocker outDcR;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
