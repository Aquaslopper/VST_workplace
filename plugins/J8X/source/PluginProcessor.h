#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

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
    double getTailLengthSeconds() const override { return 16.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    static constexpr int maxVoices = 8;
    static constexpr int maxHeld = 16;

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct Env
    {
        EnvStage stage = EnvStage::Idle;
        double level = 0.0;
        void reset() noexcept { stage = EnvStage::Idle; level = 0.0; }
        void noteOn() noexcept { stage = EnvStage::Attack; }
        void noteOff() noexcept { if (stage != EnvStage::Idle) stage = EnvStage::Release; }
        double process(double dt, double aSec, double dSec, double sLevel, double rSec) noexcept;
    };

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
        double phase1 = 0.0;
        double phase2 = 0.0;
        double prevVco2 = 0.0;
        double lfoPhase = 0.0;
        double lfoHold = 0.0;
        double lfoDelayEnv = 0.0;
        double hpfX1 = 0.0;
        double hpfY1 = 0.0;
        double ladS1 = 0.0;
        double ladS2 = 0.0;
        double ladS3 = 0.0;
        double ladS4 = 0.0;
        double stealGain = 1.0;
        double keyScale1 = 1.0;
        double keyScale2 = 1.0;
        uint32_t noiseSeed = 0x9e3779b9u;
        Env env1;
        Env env2;

        void hardReset() noexcept
        {
            active = held = sustained = false;
            note = -1;
            velocity = 1.0;
            phase1 = phase2 = prevVco2 = 0.0;
            lfoPhase = lfoHold = lfoDelayEnv = 0.0;
            hpfX1 = hpfY1 = ladS1 = ladS2 = ladS3 = ladS4 = 0.0;
            stealGain = 1.0;
            keyScale1 = 1.0;
            keyScale2 = 1.0;
            env1.reset();
            env2.reset();
        }
        void clearFilters() noexcept
        {
            hpfX1 = hpfY1 = ladS1 = ladS2 = ladS3 = ladS4 = 0.0;
        }
    };

    enum Param
    {
        vcoLfoMod, vcoEnvMod, vcoModSw, pwm, pwmMode,
        vco1Wave, vco1Range, crossMod, vco1Level, vco2Level, hpfCutoff,
        vco2Wave, vco2Range, vco2Low, vco2Sub, vco2Fine, vco2Sync,
        vcfCutoff, vcfReso, vcfSlope, vcfEnvMod, vcfEnvSel, vcfLfoMod, vcfKey,
        vcaLevel, vcaLfo, env1A, env1D, env1S, env1R, env1Key, env1Pol,
        env2A, env2D, env2S, env2R, env2Key,
        lfoWave, lfoRate, lfoDelay,
        chorus, portaTime, portaOn, arpOn, arpRate, arpRange, arpMode, assigner,
        tune, volume, bendPitch, bendFilter, modRise, modVco, modVcf,
        effectType, effectTone, effectDepth, delayType, delayTime, delayLevel,
        reverbType, reverbTime, reverbLevel,
        paramCount
    };

    std::array<juce::AudioParameterFloat*, paramCount> fltParams {};
    std::array<juce::AudioParameterChoice*, paramCount> chcParams {};
    std::array<juce::AudioParameterBool*, paramCount> bolParams {};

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
    double modLfoPhase = 0.0;
    bool sustainDown = false;
    double lastFreqHz = 261.63;
    bool lastNoteActive = false;

    std::array<int, maxHeld> monoStack {};
    int monoStackSize = 0;

    std::array<int, maxHeld> arpHeld {};
    std::array<double, maxHeld> arpVelocities {};
    int arpHeldSize = 0;
    int arpCurrentNote = -1;
    double arpPhase = 0.0;
    int arpStep = 0;
    int arpDir = 1;
    bool arpEnabled = false;
    uint32_t arpSeed = 0x51a7c3d9u;

    juce::AudioBuffer<double> chorusBuffer;
    int chorusSize = 0;
    int chorusWrite = 0;
    double chorusPhase = 0.0;

    // Preallocated stereo delay and four-comb stereo reverb network.
    juce::AudioBuffer<double> effectDelayBuffer;
    int effectDelaySize = 0;
    int effectDelayWrite = 0;
    double effectToneStateL = 0.0;
    double effectToneStateR = 0.0;
    double effectModPhase = 0.0;
    int crusherHoldCounter = 0;
    double crusherHeldL = 0.0;
    double crusherHeldR = 0.0;
    std::array<std::array<double, 4>, 2> phaserX1 {};
    std::array<std::array<double, 4>, 2> phaserY1 {};
    std::array<std::array<std::vector<double>, 4>, 2> reverbLines;
    std::array<std::array<int, 4>, 2> reverbLineWrites {};
    std::array<std::array<double, 4>, 2> reverbDampState {};
    double fxToneSmoothed = 0.5;
    double fxDepthSmoothed = 0.0;
    double fxDelayTimeSmoothed = 0.35;
    double fxDelayLevelSmoothed = 0.0;
    double fxReverbTimeSmoothed = 2.0;
    double fxReverbLevelSmoothed = 0.0;

    double currentSampleRate = 44100.0;
    double dt = 1.0 / 44100.0;
    double smCutoff = 2000.0;
    double smReso = 0.7;
    double smHpf = 20.0;
    double smMasterGain = 0.5;
    uint32_t fpdL = 0x783ad71bu;
    uint32_t fpdR = 0xb67026d3u;

    void handleMidi(const juce::MidiMessage& msg) noexcept;
    void triggerNoteOn(int note, double velocity = 1.0) noexcept;
    void triggerNoteOff(int note) noexcept;
    void arpNoteOn(int note, double velocity) noexcept;
    void arpNoteOff(int note) noexcept;
    double readFlt(Param p) const noexcept;
    int readChc(Param p) const noexcept;
    bool readBol(Param p) const noexcept;
    template <typename T> void render(juce::AudioBuffer<T>& audio, juce::MidiBuffer& midi);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
