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
    void releaseResources() override { reset(); }
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }
    bool enqueueKeyboardNote(int note, float velocity, bool isNoteOn) noexcept;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 12.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    float meterLevel() const noexcept { return peakLevel.load(std::memory_order_relaxed); }

private:
    static constexpr int maxVoices = 8; // the S-DSP voice count
    static constexpr int maxHeld = 24;

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct Voice
    {
        bool active = false;
        bool held = false;
        bool sustained = false;
        int note = -1;
        double velocity = 1.0;
        uint64_t age = 0;
        double freqHz = 261.63;
        double targetFreqHz = 261.63;
        double phaseA = 0.0;
        double phaseB = 0.0;
        double lfoPhase = 0.0;
        double lfoHold = 0.0;
        double envLevel = 0.0;
        EnvStage envStage = EnvStage::Idle;
        double stealGain = 1.0;
        double crushHeld = 0.0;
        int crushCounter = 0;
        uint32_t noiseSeed = 0x9e3779b9u;
        juce::dsp::StateVariableTPTFilter<double> vcfStage1;
        juce::dsp::StateVariableTPTFilter<double> vcfStage2;

        void hardReset()
        {
            active = held = sustained = false;
            note = -1;
            velocity = 1.0;
            phaseA = phaseB = lfoPhase = lfoHold = envLevel = 0.0;
            envStage = EnvStage::Idle;
            stealGain = 1.0;
            crushHeld = 0.0;
            crushCounter = 0;
        }

        void clearFilters()
        {
            vcfStage1.reset();
            vcfStage2.reset();
        }

        void noteOn()
        {
            envStage = EnvStage::Attack;
        }

        void noteOff() noexcept
        {
            if (envStage != EnvStage::Idle)
                envStage = EnvStage::Release;
        }

        double processEnv(double dt, double attackSec, double decaySec, double sustainLevel, double releaseSec) noexcept;
    };

    enum Param
    {
        waveA, waveB, levelA, levelB, oscBOct, detune, pulseWidth, crush,
        cutoff, resonance, envAmt, keyFollow, drive,
        attack, decay, sustain, release,
        lfoWave, lfoRate, lfoPitch, lfoFilter, lfoAmp,
        echoTime, echoFeedback, echoLevel, echoTone,
        volume, tune, glide, bendRange, polyphony, voiceMode, spread,
        paramCount
    };

    std::array<juce::AudioParameterFloat*, paramCount> fltParams {};
    std::array<juce::AudioParameterChoice*, paramCount> chcParams {};
    std::array<juce::AudioParameterInt*, paramCount> intParams {};

    struct KeyboardEvent
    {
        uint8_t note = 0;
        float velocity = 0.0f;
        bool isNoteOn = false;
    };
    static constexpr uint32_t keyboardQueueSize = 256;
    static_assert(std::atomic<uint32_t>::is_always_lock_free,
                  "The GUI keyboard queue requires lock-free 32-bit atomics");
    std::array<KeyboardEvent, keyboardQueueSize> keyboardQueue {};
    std::atomic<uint32_t> keyboardWrite { 0 };
    std::atomic<uint32_t> keyboardRead { 0 };
    std::atomic<bool> keyboardOverflowPanic { false };

    std::array<Voice, maxVoices> voices {};
    uint64_t noteAge = 0;
    double pitchBend = 0.0;
    double modWheel = 0.0;
    double modLevel = 0.0;
    bool sustainDown = false;

    std::array<int, maxHeld> monoStack {};
    int monoStackSize = 0;

    // SPC echo: stereo feedback delay, canonical loop order (DSP_RULES.md).
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> echoDelay;
    int echoMaxSamples = 0;
    std::array<double, 2> echoDcPrevX { 0.0, 0.0 };
    std::array<double, 2> echoDcPrevY { 0.0, 0.0 };
    std::array<double, 2> echoDampState { 0.0, 0.0 };
    double echoDelaySmoothedSamples = 0.0;

    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smCutoff { 6000.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smReso { 0.71 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smMasterGain { 0.5 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smEchoTime { 144.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smEchoFeedback { 0.4 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smEchoLevel { 0.3 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smEchoTone { 4500.0 };

    std::atomic<float> peakLevel { 0.0f };
    uint32_t fpdL = 0x783ad71bu;
    uint32_t fpdR = 0xb67026d3u;

    bool dspPrepared = false;
    double currentSampleRate = 44100.0;
    double dt = 1.0 / 44100.0;

    void handleMidi(const juce::MidiMessage& msg) noexcept;
    void triggerNoteOn(int note, double velocity) noexcept;
    void triggerNoteOff(int note) noexcept;
    double readFlt(Param p) const noexcept;
    int readChc(Param p) const noexcept;
    int readInt(Param p) const noexcept;
    template <typename T> void render(juce::AudioBuffer<T>& audio, juce::MidiBuffer& midi);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
