#pragma once

#include "PsxSpuTables.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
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

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override
    {
        return (pRevFreeze != nullptr && pRevFreeze->get())
            ? std::numeric_limits<double>::infinity()
            : 12.0;
    }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Editor helpers for hardware preset loading & buffer clearing.
    void loadHardwarePreset(int index);
    int detectHardwarePreset() const noexcept;
    void requestClearReverbBuffer(bool manualFlush = false) noexcept
    {
        clearManualHold.store(manualFlush, std::memory_order_relaxed);
        clearRevRequest.store(true, std::memory_order_release);
    }
    float getVuLevel() const noexcept { return vuLevel.load(std::memory_order_relaxed); }
    float getPeakFlag() const noexcept { return peakFlag.load(std::memory_order_relaxed); }

    enum Param
    {
        // Input / ADPCM / Pitch / Gaussian / PMON
        adpcmOn = 0, adpcmAmt, adpcmShift, adpcmFilter,
        vxPitch, gaussOn, pmonAmt, pmonGlitch,

        // Noise Generator (1F801D94h / SPUCNT)
        noiseShift, noiseStep, noiseMix, noiseFollow, noiseToRev, noiseExt,

        // Envelope Follower / Sweep Volume Mode
        envOn, envExp, envHold, envAtk, envDec, envSus, envRel, sweepAmt,

        // Reverb Modes & Macros
        revClock, revBits, revSize, revXfeed, revSkew,
        revFreeze, revIirBug, revWrapGlitch, monoTv, mix, outGain,

        // General / Post-SPU Reverb Shaping (Core & Space)
        revPreDelay, revDecay, revLowCut, revDamping,
        revWidth, revDiffusion, revModRate, revModDepth,

        // All 35 Exact PS1 SPU Reverb Hardware Registers
        reg_vLOUT, reg_vROUT, reg_mBASE,
        reg_dAPF1, reg_dAPF2, reg_vIIR,
        reg_vCOMB1, reg_vCOMB2, reg_vCOMB3, reg_vCOMB4, reg_vWALL,
        reg_vAPF1, reg_vAPF2,
        reg_mLSAME, reg_mRSAME,
        reg_mLCOMB1, reg_mRCOMB1, reg_mLCOMB2, reg_mRCOMB2,
        reg_dLSAME, reg_dRSAME,
        reg_mLDIFF, reg_mRDIFF,
        reg_mLCOMB3, reg_mRCOMB3, reg_mLCOMB4, reg_mRCOMB4,
        reg_dLDIFF, reg_dRDIFF,
        reg_mLAPF1, reg_mRAPF1, reg_mLAPF2, reg_mRAPF2,
        reg_vLIN, reg_vRIN,

        numParams
    };

private:
    class Editor;

    static constexpr double kSpuRate = 44100.0;
    static constexpr double kRevRateBase = 22050.0;
    static constexpr size_t kMaxReverbBufLen = 1048576; // 1M doubles (~8 MB, ~47.5 s @ 22.05 kHz!)

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct AdpcmChannel
    {
        std::array<int32_t, 28> blockBuf {};
        int blockPos = 0;
        int autoShift = 0;
        int autoFilter = 0;
        int32_t s1 = 0;
        int32_t s2 = 0;
        int32_t encS1 = 0;
        int32_t encS2 = 0;
        double peakRes = 0.0;
        double peakAmp = 2048.0;
        double blockPeakAmp = 0.0;
        void reset() noexcept
        {
            blockBuf.fill(0);
            blockPos = 0;
            autoShift = 4;
            autoFilter = 0;
            s1 = s2 = encS1 = encS2 = 0;
            peakRes = 0.0;
            peakAmp = 2048.0;
            blockPeakAmp = 0.0;
        }
    };

    struct PitchChannel
    {
        double inAcc = 0.0;
        int inCount = 0;
        double lastHeld = 0.0;
        uint32_t counter = 0;
        std::array<int32_t, 4> hist {}; // oldest, older, old, new
        int32_t lastOut16 = 0;
        void reset() noexcept
        {
            inAcc = 0.0;
            inCount = 0;
            lastHeld = 0.0;
            counter = 0;
            hist.fill(0);
            lastOut16 = 0;
        }
    };

    struct SpuEnv
    {
        EnvStage stage = EnvStage::Idle;
        double level = 0.0; // 0.0 .. 1.0
        double stagePos = 0.0;
        double relStartLevel = 1.0;
        bool gateOpen = false;
        void reset() noexcept
        {
            stage = EnvStage::Idle;
            level = 0.0;
            stagePos = 0.0;
            relStartLevel = 1.0;
            gateOpen = false;
        }
        double step44k(bool trigger, bool retrigger, bool expMode,
                       int atkIdx, int decIdx, int susLevelIdx, int relIdx) noexcept;
    };

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0;
        double a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;

        void reset() noexcept { z1 = z2 = 0.0; }
        void setLowPass(double fc, double sr) noexcept;
        void setHighPass(double fc, double sr) noexcept;
        double process(double x) noexcept;
    };

    struct AllpassLine
    {
        std::vector<double> buf;
        size_t pos = 0;

        void allocate(size_t len)
        {
            buf.assign(std::max<size_t>(4, len), 0.0);
            pos = 0;
        }
        void reset() noexcept
        {
            std::fill(buf.begin(), buf.end(), 0.0);
            pos = 0;
        }
        double process(double x, double g) noexcept;
    };

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer);

    double stepAdpcm(AdpcmChannel& ch, double inSample, double amt, int shiftSel, int filterSel) noexcept;
    double stepNoise44k(int shift, int stepVal) noexcept;
    void stepReverbTick(double inL, double inR,
                        int clockMode, int bitMode,
                        double sizeScale, double decayMacro, double xfeed, double skew,
                        bool freeze, bool iirBug, bool wrapGlitch,
                        double revRate,
                        double dApf1F, double dApf2F,
                        const std::array<double, 12>& vols,
                        const std::array<int32_t, 35>& regs,
                        double& outL, double& outR) noexcept;
    void clearReverbBuffersNow() noexcept;
    double quantizeBufSample(double v, int bitMode) const noexcept;
    void resetDspState() noexcept;

    std::array<juce::AudioProcessorParameter*, numParams> allParams {};

    juce::AudioParameterBool* pAdpcmOn = nullptr;
    juce::AudioParameterFloat* pAdpcmAmt = nullptr;
    juce::AudioParameterInt* pAdpcmShift = nullptr;   // 0=AUTO, 1..13 = shift 0..12
    juce::AudioParameterChoice* pAdpcmFilter = nullptr;
    juce::AudioParameterInt* pVxPitch = nullptr;      // 0..0x4000 (0x1000 = 44.1 kHz)
    juce::AudioParameterBool* pGaussOn = nullptr;
    juce::AudioParameterFloat* pPmonAmt = nullptr;
    juce::AudioParameterBool* pPmonGlitch = nullptr;

    juce::AudioParameterInt* pNoiseShift = nullptr;   // 0..15
    juce::AudioParameterInt* pNoiseStep = nullptr;    // 4..15 (clamped 4..7 unless noiseExt)
    juce::AudioParameterFloat* pNoiseMix = nullptr;
    juce::AudioParameterFloat* pNoiseFollow = nullptr;
    juce::AudioParameterBool* pNoiseToRev = nullptr;
    juce::AudioParameterBool* pNoiseExt = nullptr;

    juce::AudioParameterBool* pEnvOn = nullptr;
    juce::AudioParameterBool* pEnvExp = nullptr;
    juce::AudioParameterBool* pEnvHold = nullptr;
    juce::AudioParameterInt* pEnvAtk = nullptr;       // 0..31 shift
    juce::AudioParameterInt* pEnvDec = nullptr;       // 0..15 shift
    juce::AudioParameterInt* pEnvSus = nullptr;       // 0..15 level
    juce::AudioParameterInt* pEnvRel = nullptr;       // 0..31 shift
    juce::AudioParameterFloat* pSweepAmt = nullptr;   // -1..1

    juce::AudioParameterChoice* pRevClock = nullptr;  // 22.05k, 11.0k, FULL
    juce::AudioParameterChoice* pRevBits = nullptr;   // 16-BIT, 8-BIT, FLOAT
    juce::AudioParameterFloat* pRevSize = nullptr;    // 0.10..3.00
    juce::AudioParameterFloat* pRevXfeed = nullptr;   // 0..1
    juce::AudioParameterFloat* pRevSkew = nullptr;    // -1..1
    juce::AudioParameterBool* pRevFreeze = nullptr;
    juce::AudioParameterBool* pRevIirBug = nullptr;
    juce::AudioParameterBool* pRevWrapGlitch = nullptr;
    juce::AudioParameterBool* pMonoTv = nullptr;
    juce::AudioParameterFloat* pMix = nullptr;
    juce::AudioParameterFloat* pOutGain = nullptr;

    juce::AudioParameterFloat* pRevPreDelay = nullptr;  // 0..250 ms
    juce::AudioParameterFloat* pRevDecay = nullptr;     // 0..2.0 (1.0 = exact PS1 vWALL, 2.0 = outer space!)
    juce::AudioParameterFloat* pRevLowCut = nullptr;    // 20..600 Hz post-reverb HPF
    juce::AudioParameterFloat* pRevDamping = nullptr;   // 800..20000 Hz post-reverb LPF
    juce::AudioParameterFloat* pRevWidth = nullptr;     // 0..2.0 post-reverb M/S width
    juce::AudioParameterFloat* pRevDiffusion = nullptr; // 0..1.0 post-reverb 4-stage APF diffuser
    juce::AudioParameterFloat* pRevModRate = nullptr;   // 0.05..5.0 Hz post-reverb chorus rate
    juce::AudioParameterFloat* pRevModDepth = nullptr;  // 0..1.0 post-reverb chorus depth

    std::array<juce::AudioParameterInt*, 35> pRegs {};

    // Runtime state
    static constexpr size_t kMaxApfBufLen = 131072; // 4 x 131072 doubles (~4 MB) private non-overlapping APF lines
    double currentSampleRate = 44100.0;
    std::vector<double> revBuf;
    std::array<std::vector<double>, 4> apfBuf; // 0=L1, 1=R1, 2=L2, 3=R2
    size_t apfPos = 0;
    size_t revActiveLen = 22256;
    size_t revPos = 0;
    double revPhase = 0.0;
    double revPrevOutL = 0.0, revPrevOutR = 0.0;
    double revCurOutL = 0.0, revCurOutR = 0.0;
    double aaLpL = 0.0, aaLpR = 0.0;
    double wrapLpL = 0.0, wrapLpR = 0.0;
    double dcX1L = 0.0, dcY1L = 0.0;
    double dcX1R = 0.0, dcY1R = 0.0;
    double lenDipGain = 1.0;
    double lenDipPhase = 1.0;
    bool lenDipActive = false;
    std::array<size_t, 4> lastWrIdx { SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX };
    std::array<double, 4> lastWrVal { 0.0, 0.0, 0.0, 0.0 };
    int32_t lastMbaseReg = -1;

    // 44.1 kHz SPU sub-clock state (noise, ADSR, pitch/Gaussian)
    double spuPhase = 0.0;
    int32_t noiseTimer = 0;
    uint16_t noiseLevel = 0;
    double lastNoise = 0.0;
    double followEnv = 0.0;
    double envTrigEnv = 0.0;
    double envSlowEnv = 0.0;
    int envRetrigCool = 0;
    double sweepPhase = 0.0;

    std::array<AdpcmChannel, 2> adpcm {};
    std::array<PitchChannel, 2> pitchCh {};
    SpuEnv spuEnv;

    // Post-SPU shaping state (pre-delay, 4-stage stereo diffuser, chorus mod, HPF/LPF)
    std::vector<double> preDelayBufL, preDelayBufR;
    size_t preDelayPos = 0;
    std::array<AllpassLine, 4> diffL {}, diffR {};
    std::vector<double> modBufL, modBufR;
    size_t modPos = 0;
    double modPhase = 0.0;
    Biquad lowCutL, lowCutR, dampL, dampR;

    // Real dual-grain Hann-windowed pitch-shifter delay buffer (supports VxPITCH, GAUSS, PMON, SIGN!)
    static constexpr size_t kPitchBufLen = 8192;
    std::array<std::vector<double>, 2> pitchBuf;
    size_t pitchWritePos = 0;
    std::array<double, 2> grainPhase { 0.0, 0.5 };
    double smPitchRatio = 1.0;
    double pmonEnv = 0.0;
    double smFreezeBlend = 0.0;
    double smNoiseToRev = 1.0;
    double smSweepDepth = 0.0;

    // Smoothing & click-free transition state
    bool smoothInit = false;
    double smMix = 0.38;
    double smOutGain = 1.0;
    double smAdpcmAmt = 0.0;
    double smNoiseMix = 0.0;
    double smPmonAmt = 0.0;
    double smPreDelayMs = 0.0;
    double smSizeScale = 1.0;
    double smDecayMacro = 1.0;
    double smXfeed = 0.0;
    double smSkew = 0.0;
    double smDapf1 = 0x01A5;
    double smDapf2 = 0x0139;
    double smWidth = 1.0;
    double smDiffusion = 0.0;
    double smModDepth = 0.0;
    double smMonoBlend = 0.0;
    double smEnvBlend = 0.0;
    double smLowCutBlend = 0.0;
    double smDampBlend = 0.0;
    // Order: vLOUT, vROUT, vIIR, vCOMB1..4, vWALL, vAPF1, vAPF2, vLIN, vRIN
    std::array<double, 12> smRegsVol {};

    // Click-free preset / CLR RAM cosine S-curve fade state (0=idle, 1=fading out, 2=holding zero, 3=fading in)
    int clearState = 0;
    double clearPhase = 1.0;
    double clearGain = 1.0;
    double clearHoldRemaining = 0.0;
    double clearHoldTarget = 0.0;
    double lastWetEnv = 0.0;

    // Click-free discrete mode-switch & integer register cosine S-curve crossfade
    bool modeInit = false;
    uint32_t lastModeHash = 0;
    uint64_t lastOffsetHash = 0;
    std::array<int32_t, 35> apRegs {};
    int modeFadeState = 0; // 0=idle, 1=fading out, 2=fading in
    double modePhase = 1.0;
    double modeGain = 1.0;
    bool modeClearTank = false;
    int apClockMode = 0;
    int apBitMode = 0;
    bool apFreeze = false;
    bool apIirBug = false;
    bool apWrapGlitch = false;
    bool apGauss = true;
    bool apNoiseToRev = true;
    bool apPmonGlitch = false;

    // Zero-Doppler dual-tap crossfade for private Schroeder APF delay knobs (dAPF1/dAPF2)
    std::array<double, 2> curDapf { 0x01A5, 0x0139 };
    std::array<double, 2> tgtDapf { 0x01A5, 0x0139 };
    std::array<double, 2> apfXfadePos { 0.0, 0.0 };
    std::array<bool, 2> apfXfadeActive { false, false };

    // Airwindows-style xorshift32 denormal/dither state
    uint32_t fpdL = 1;
    uint32_t fpdR = 1;

    // UI telemetry atomics
    std::atomic<bool> clearRevRequest { false };
    std::atomic<bool> clearManualHold { false };
    std::atomic<float> vuLevel { 0.0f };
    std::atomic<float> peakFlag { 0.0f };
    std::atomic<float> envPlayhead { -1.0f };
    std::atomic<int> envStageUi { 0 };
    std::atomic<bool> gateLit { false };
    std::atomic<uint32_t> revBytesUi { 0xADE0u };
    std::atomic<bool> revOverflowUi { false };
    std::atomic<uint16_t> mbaseUi { 0xEA44u };
    double uiPeakHoldSec = 0.0;
    double vuBallistic = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
