#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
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

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return maxDelaySeconds; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    class Editor;

    static constexpr int maxVoices = 12;
    static constexpr size_t numSteps = 16;
    static constexpr size_t numModSlots = 6;
    static constexpr size_t numDiffusers = 4;
    static constexpr size_t numFdnLines = 8;
    static constexpr size_t scopeSize = 256;
    static constexpr double maxDelaySeconds = 6.0;
    static constexpr double maxChorusSeconds = 0.06;

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct Env
    {
        EnvStage stage = EnvStage::Idle;
        double level = 0.0;

        void reset() noexcept { stage = EnvStage::Idle; level = 0.0; }
        void noteOn() noexcept { stage = EnvStage::Attack; }
        void noteOff() noexcept { if (stage != EnvStage::Idle) stage = EnvStage::Release; }
        double process(double dt, double aSec, double dSec, double sLevel, double rSec, bool loopAD) noexcept;
    };

    struct TimbreStage
    {
        double dcX1 = 0.0, dcY1 = 0.0, holdVal = 0.0, holdCnt = 0.0;
        void reset() noexcept { dcX1 = dcY1 = holdVal = holdCnt = 0.0; }
        double process(double x, int mode, double drive, double bias, double dcCoef, double sr) noexcept;
    };

    struct Voice
    {
        bool active = false, held = false, sustained = false;
        int note = -1;
        uint64_t age = 0;
        double velocity = 0.0, freqHz = 261.63, targetFreqHz = 261.63;
        double carPhase = 0.0, superL = 0.0, superR = 0.0, modPhase = 0.0, syncPhase = 0.0, subPhase = 0.0;
        double rndNote = 0.0, driftVal = 0.0, driftTarget = 0.0, driftCnt = 0.0;
        double panL = 0.707, panR = 0.707;
        double vactrol = 0.0, pingEnv = 0.0;
        double lpgS1 = 0.0, lpgS2 = 0.0;
        double ladS1 = 0.0, ladS2 = 0.0, ladS3 = 0.0, ladS4 = 0.0;
        double svfIc1 = 0.0, svfIc2 = 0.0;
        double stealGain = 1.0;
        uint32_t driftSeed = 0x9e3779b9u;
        Env env1, env2;
        TimbreStage timbre;

        void clearFilters() noexcept
        {
            lpgS1 = lpgS2 = ladS1 = ladS2 = ladS3 = ladS4 = svfIc1 = svfIc2 = 0.0;
            timbre.reset();
        }
        void hardReset() noexcept
        {
            active = held = sustained = false;
            note = -1;
            carPhase = superL = superR = modPhase = syncPhase = subPhase = 0.0;
            vactrol = pingEnv = 0.0;
            stealGain = 1.0;
            env1.reset();
            env2.reset();
            clearFilters();
        }
    };

    // Fast indexable parameter table
    enum Param
    {
        oscWave, oscShape, oscSub, oscSync,
        modRatio, modFm, modRing, oscDrift,
        oscSpread, glide, voices, monoMode,
        timbreMode, timbreDrive, timbreBias,
        fltMode, fltCutoff, fltReso, fltDrive, fltEnv, fltKey, fltFm,
        routePar,
        lpgMode, lpgOffset, lpgStrike, lpgDecay,
        ampA, ampD, ampS, ampR,
        modA, modD, modS, modR, env2Loop,
        lfoWave, lfoRate, lfoWarp,
        uncRate, uncSlew, uncAmt,
        mod0Src, mod0Amt, mod1Src, mod1Amt, mod2Src, mod2Amt,
        mod3Src, mod3Amt, mod4Src, mod4Amt, mod5Src, mod5Amt,
        choMix, choRate, choDepth,
        dlyMix, dlyFb, dlyTactL, dlyTactR, dlyTone,
        revMix, revSize, revDecay, revDamp,
        masterDrive, masterGain,
        stepOn, stepRate, stepDepth, stepLp,
        gate01,
        paramCount = gate01 + static_cast<int>(numSteps)
    };

    std::array<juce::AudioParameterFloat*, paramCount> fltParams {};
    std::array<juce::AudioParameterChoice*, paramCount> chcParams {};
    std::array<juce::AudioParameterBool*, paramCount> bolParams {};
    std::array<juce::RangedAudioParameter*, paramCount> allParams {};

    // Voice & MIDI state
    std::array<Voice, maxVoices> voiceList {};
    uint64_t noteAge = 0;
    double pitchBendSemis = 0.0, modWheel = 0.0;
    bool sustainDown = false;
    int lastMonoNote = -1;
    std::array<int, 16> monoStack {};
    int monoStackSize = 0;

    // Global modulation state
    double lfoPhase = 0.0, lfoHold = 0.0, lfoVal = 0.0;
    double uncPhase = 0.0, uncTarget = 0.0, uncVal = 0.0;
    uint32_t uncSeed = 0x51a7c3d9u;
    uint32_t noteSeed = 0x2468ace1u;
    uint32_t fpdL = 0x783ad71bu, fpdR = 0xb67026d3u;

    // Step gate state (zero-crossing switching)
    std::array<double, 2> stepGate {}, stepPole {}, stepLow {};
    std::array<double, 2> stepLatchedGate {}, stepLatchedPole {}, stepPrevFilt {}, stepPrevDiff {};
    std::array<int, 2> stepGateWait {}, stepPoleWait {};
    double freeStepPhase = 0.0;
    int maxZeroCrossWait = 1102;

    // Chorus buffer
    juce::AudioBuffer<double> chorusBuffer;
    int chorusSize = 0, chorusWrite = 0;
    double chorusPhase = 0.0;

    // 2-tap stereo BPM delay
    juce::AudioBuffer<double> delayBuffer;
    int delaySize = 0, delayWrite = 0;
    double delayCurL = 1.0, delayCurR = 1.0, delaySmoothCoef = 0.001;
    std::array<double, 2> delayLp {};
    bool delayReady = false;

    // 8-line Hadamard FDN Plate Reverb + 4 prime input diffusers
    std::array<juce::AudioBuffer<double>, numDiffusers> diffBufL, diffBufR;
    std::array<int, numDiffusers> diffSize {}, diffWrite {};
    std::array<juce::AudioBuffer<double>, numFdnLines> fdnBuf;
    std::array<int, numFdnLines> fdnSize {}, fdnWrite {};
    std::array<double, numFdnLines> fdnLp {}, fdnBaseLen {};
    double revLfoPhase = 0.0;

    // Smoothed block parameters
    double smCutoff = 1350.0, smReso = 0.22, smShape = 0.42, smSub = 0.28;
    double smFm = 0.03, smRing = 0.0, smDrive = 0.18, smBias = 0.0;
    double smLpgOffset = 1.0, smMasterGain = 0.63;
    double currentSampleRate = 44100.0, dt = 1.0 / 44100.0, dcCoef = 0.001;

    // Lock-free UI telemetry
    std::atomic<int> runningStep { -1 };
    std::atomic<float> vuLevel { 0.0f };
    std::atomic<float> peakFlag { 0.0f };
    std::atomic<float> lpgGlow { 0.0f };
    std::atomic<int> scopeWrite { 0 };
    std::array<std::atomic<float>, scopeSize> scopeRing {};
    int scopeDecim = 0;
    float uiVu = 0.0f;
    int uiPeakHold = 0;

    // Helpers
    void handleMidi(const juce::MidiMessage& msg) noexcept;
    void triggerNoteOn(int note, float velocity) noexcept;
    void triggerNoteOff(int note) noexcept;
    void updateStereoPan(int maxV, double spread) noexcept;
    double readFlt(Param p) const noexcept;
    int readChc(Param p) const noexcept;
    bool readBol(Param p) const noexcept;
    void processReverb(double inL, double inR, double size, double decay, double damp,
                       double& outL, double& outR) noexcept;
    template <typename T> void render(juce::AudioBuffer<T>& audio, juce::MidiBuffer& midi);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
