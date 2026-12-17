#pragma once

#include "PsxSpuTables.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstddef>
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

    void loadHardwarePreset(int index);
    int getActivePreset() const noexcept
    {
        return pRevPreset != nullptr ? pRevPreset->getIndex() : psxspu::kDefaultPresetIndex;
    }

    void requestClearReverbBuffer(bool manualFlush = false) noexcept
    {
        clearManualHold.store(manualFlush, std::memory_order_relaxed);
        clearRevRequest.store(true, std::memory_order_release);
    }
    float getVuLevel() const noexcept { return vuLevel.load(std::memory_order_relaxed); }
    float getPeakFlag() const noexcept { return peakFlag.load(std::memory_order_relaxed); }

    enum Param
    {
        revPreset = 0,

        // ADPCM & Pitch
        adpcmOn, adpcmAmt, adpcmShift, adpcmClamp,
        vxPitch, gaussOn, pmonAmt, pmonGlitch,

        // SPU 16-bit LFSR Noise
        noiseShift, noiseStep, noiseMix, noiseFollow, noiseToRev, noiseExt,

        // Envelope & Sweep
        envOn, envExp, envHold, envAtk, envDec, envSus, envRel, sweepAmt,

        // Reverb Core (21 RAM-offset regs + 4 comb gains + 4 tank trims stay internal per preset)
        revClock, revBits, revFreeze, revWrapGlitch, gtlTimeMs, gtlPitchOct,
        reg_vIIR, reg_vWALL, revXfeed,
        combTime1, combTime2, combTime3, combTime4,
        reg_vAPF1, reg_vAPF2, reg_dAPF1, reg_dAPF2,
        revSkew,

        // Post-SPU Reverb Shaping
        revPreDelay, revSize, revDecay, revLowCut, revDamping,
        revWidth, revDiffusion, revModRate, revModDepth,

        // I/O & Output (true DAW stereo in/out, independent of presets)
        inGainL, inGainR, outGainL, outGainR,
        mix, outGain, monoTv,

        numParams
    };

private:
    class Editor;

    static constexpr double kSpuRate = 44100.0;
    static constexpr double kRevRateBase = 22050.0;
    static constexpr size_t kMaxReverbBufLen = 1048576;
    static constexpr size_t kMaxCombBufLen = 262144;
    static constexpr size_t kMaxApfBufLen = 131072;
    static constexpr size_t kPitchBufLen = 8192;

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct AdpcmChannel
    {
        std::array<int32_t, 28> blockBuf {};
        int blockPos = 0;
        int autoShift = 4;
        int autoFilter = 0;
        int32_t s1 = 0;
        int32_t s2 = 0;
        int32_t encS1 = 0;
        int32_t encS2 = 0;
        double peakRes = 0.0;
        double peakAmp = 2048.0;
        double blockPeakAmp = 0.0;
        int cachedShiftSel = -1;
        int cachedAutoShift = -1;
        double cachedPeakAmp = -1.0;
        double cachedScale = 256.0;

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
            cachedShiftSel = -1;
            cachedAutoShift = -1;
            cachedPeakAmp = -1.0;
            cachedScale = 256.0;
        }
    };

    struct SpuEnv
    {
        struct Coeffs
        {
            double atkRate = 0.0;
            double decCoef = 0.0;
            double decMinStep = 0.0;
            double susTarget = 0.5625;
            double relCoef = 0.0;
            double relMinStep = 0.0;
            double relLinStep = 0.0;
        };

        EnvStage stage = EnvStage::Idle;
        double level = 0.0;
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
        static Coeffs makeCoeffs(int atkIdx, int decIdx, int susIdx, int relIdx) noexcept;
        double step44k(bool trigger, bool retrigger, bool expMode, const Coeffs& c) noexcept;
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
            const size_t n = std::max<size_t>(4, len);
            if (buf.size() != n)
                buf.resize(n);
            reset();
        }
        void reset() noexcept
        {
            std::fill(buf.begin(), buf.end(), 0.0);
            pos = 0;
        }
        double process(double x, double g) noexcept;
    };

    struct PeakLimiter
    {
        double grDb = 0.0;
        int holdCounter = 0;

        void reset() noexcept
        {
            grDb = 0.0;
            holdCounter = 0;
        }
        double process(double& l, double& r, double threshDb, double kneeDb,
                       double threshLin, double kneeStartLin, double kneeEndLin,
                       int holdSamples, double relCoef) noexcept;
        void releaseOnly(double& l, double& r, double relCoef) noexcept;
    };

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer);

    double stepAdpcm(AdpcmChannel& ch, double inSample, double amt, int shiftSel) noexcept;
    double stepNoise44k(int shift, int stepVal) noexcept;
    void stepReverbTick(double inL, double inR,
                        int presetIdx, int clockMode, int bitMode,
                        double sizeScale, double decayMacro, double xfeed, double skew,
                        double wrapAmt,
                        double revRate,
                        double dApf1F, double dApf2F,
                        const std::array<double, 4>& combMs,
                        const std::array<double, 12>& vols,
                        double& outL, double& outR) noexcept;
    void clearReverbBuffersNow() noexcept;
    double quantizeBufSample(double v, int bitMode) const noexcept;
    void updateSampleRateCoeffs() noexcept;
    void resetDspState() noexcept;

    std::array<juce::AudioProcessorParameter*, numParams> allParams {};

    juce::AudioParameterChoice* pRevPreset = nullptr;

    juce::AudioParameterBool* pAdpcmOn = nullptr;
    juce::AudioParameterFloat* pAdpcmAmt = nullptr;
    juce::AudioParameterInt* pAdpcmShift = nullptr;
    juce::AudioParameterFloat* pAdpcmClamp = nullptr;
    juce::AudioParameterFloat* pVxPitch = nullptr;
    juce::AudioParameterBool* pGaussOn = nullptr;
    juce::AudioParameterFloat* pPmonAmt = nullptr;
    juce::AudioParameterBool* pPmonGlitch = nullptr;

    juce::AudioParameterInt* pNoiseShift = nullptr;
    juce::AudioParameterInt* pNoiseStep = nullptr;
    juce::AudioParameterFloat* pNoiseMix = nullptr;
    juce::AudioParameterFloat* pNoiseFollow = nullptr;
    juce::AudioParameterBool* pNoiseToRev = nullptr;
    juce::AudioParameterBool* pNoiseExt = nullptr;

    juce::AudioParameterBool* pEnvOn = nullptr;
    juce::AudioParameterBool* pEnvExp = nullptr;
    juce::AudioParameterBool* pEnvHold = nullptr;
    juce::AudioParameterInt* pEnvAtk = nullptr;
    juce::AudioParameterInt* pEnvDec = nullptr;
    juce::AudioParameterInt* pEnvSus = nullptr;
    juce::AudioParameterInt* pEnvRel = nullptr;
    juce::AudioParameterFloat* pSweepAmt = nullptr;

    juce::AudioParameterChoice* pRevClock = nullptr;
    juce::AudioParameterChoice* pRevBits = nullptr;
    juce::AudioParameterBool* pRevFreeze = nullptr;
    juce::AudioParameterFloat* pRevWrapGlitch = nullptr; // WRAP GLT: feedback amount (FEED)
    juce::AudioParameterFloat* pGtlTimeMs = nullptr;     // WRAP GLT: spacing between stacked layers
    juce::AudioParameterFloat* pGtlPitchOct = nullptr;   // WRAP GLT: whole octaves per repeat
    juce::AudioParameterFloat* pRevXfeed = nullptr;
    juce::AudioParameterFloat* pRevSkew = nullptr;
    juce::AudioParameterBool* pMonoTv = nullptr;
    juce::AudioParameterFloat* pMix = nullptr;
    juce::AudioParameterFloat* pOutGain = nullptr;

    juce::AudioParameterFloat* pRevPreDelay = nullptr;
    juce::AudioParameterFloat* pRevSize = nullptr;
    juce::AudioParameterFloat* pRevDecay = nullptr;
    juce::AudioParameterFloat* pRevLowCut = nullptr;
    juce::AudioParameterFloat* pRevDamping = nullptr;
    juce::AudioParameterFloat* pRevWidth = nullptr;
    juce::AudioParameterFloat* pRevDiffusion = nullptr;
    juce::AudioParameterFloat* pRevModRate = nullptr;
    juce::AudioParameterFloat* pRevModDepth = nullptr;

    // Visible reverb core controls (loaded from presets) + true DAW stereo I/O (preset-independent).
    juce::AudioParameterFloat* pInL = nullptr;
    juce::AudioParameterFloat* pInR = nullptr;
    juce::AudioParameterFloat* pOutL = nullptr;
    juce::AudioParameterFloat* pOutR = nullptr;
    juce::AudioParameterFloat* pVIir = nullptr;
    juce::AudioParameterFloat* pVWall = nullptr;
    std::array<juce::AudioParameterFloat*, 4> pCombTime {};
    juce::AudioParameterFloat* pVApf1 = nullptr;
    juce::AudioParameterFloat* pVApf2 = nullptr;
    juce::AudioParameterFloat* pDApf1 = nullptr;
    juce::AudioParameterFloat* pDApf2 = nullptr;

    // Sample-rate & precomputed coefficients
    double currentSampleRate = 44100.0;
    std::array<double, 3> aaCoefs {};
    double regCoef = 0.0;
    double apfCoef = 0.0;
    double sizeCoef = 0.0;
    double maxSizeStep = 0.0;
    double blendCoef = 0.0;
    double freezeCoef = 0.0;
    double pitchCoef = 0.0;
    double fadeDownStep = 0.0;
    double fadeUpStep = 0.0;
    double apfXfadeStep = 0.0;
    double combXfadeStep = 0.0;
    int limHoldSamples = 1;
    double limRelCoef = 0.999;
    double dcR = 0.998;
    double wetEnvRel = 0.9995;
    double followAtk = 0.0;
    double followRel = 0.0;
    double slowAtk = 0.0;
    double slowRel = 0.0;
    int retrigCoolSamples = 1;
    double lastLowCutHz = -1.0;
    double lastDampHz = -1.0;
    int lastCompClock = -1;
    double lastCompViir = -2.0;
    double cachedCompViir = 0.0;

    // Runtime DSP buffers & state
    std::vector<double> revBuf;      // shared-RAM tank (hardware topology)
    std::vector<double> revBufPriv;  // private tank RAM: never aliases revBuf
    std::array<std::vector<double>, 4> combBuf;
    size_t combPos = 0;
    std::array<std::vector<double>, 4> apfBuf;
    size_t apfPos = 0;
    size_t revActiveLen = 22256;
    size_t revPos = 0;
    double revPhase = 0.0;
    double revPrevOutL = 0.0, revPrevOutR = 0.0;
    double revCurOutL = 0.0, revCurOutR = 0.0;
    double aaLpL = 0.0, aaLpR = 0.0;
    // WRAP GLT tone shaping: cascaded one-pole LP on the shared-RAM tank output
    // only (the private tank is never filtered, so 0% is untouched).
    double wrapLp1L = 0.0, wrapLp2L = 0.0;
    double wrapLp1R = 0.0, wrapLp2R = 0.0;
    double wrapLpCoef = 1.0;        // cached coefficient for the current amount
    double wrapLpCoefAmt = -1.0;    // amount the cached coefficient was built for
    double wrapLimRate = -1.0;      // tank rate the limiter timings were built for
    int wrapLimHold = 1;            // hold in tank ticks (~3 ms at revRate)
    double wrapLimRel = 0.999;      // release coefficient per tank tick (~65 ms)
    double dcX1L = 0.0, dcY1L = 0.0;
    double dcX1R = 0.0, dcY1R = 0.0;
    double lenDipPhase = 1.0;
    bool lenDipActive = false;
    std::array<size_t, 4> lastWrIdx { SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX };
    std::array<double, 4> lastWrVal { 0.0, 0.0, 0.0, 0.0 };
    std::array<size_t, 4> lastWrIdxShrd { SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX };
    std::array<double, 4> lastWrValShrd { 0.0, 0.0, 0.0, 0.0 };
    int lastPresetLenIdx = -1;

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
    SpuEnv spuEnv;

    std::vector<double> preDelayBufL, preDelayBufR;
    size_t preDelayPos = 0;
    std::array<AllpassLine, 4> diffL {}, diffR {};
    std::vector<double> modBufL, modBufR;
    size_t modPos = 0;
    double modPhase = 0.0;
    Biquad lowCutL, lowCutR, dampL, dampR;

    std::array<std::vector<double>, 2> pitchBuf;
    size_t pitchWritePos = 0;
    double grainPhase = 0.0;
    double smPitchRatio = 1.0;
    double pmonEnv = 0.0;

    // Smoothing & click-free transition state
    bool smoothInit = false;
    double smInL = 1.0;
    double smInR = 1.0;
    double smOutL = 1.0;
    double smOutR = 1.0;
    double smMix = 0.38;
    double smOutGain = 1.0;
    double smAdpcmAmt = 0.0;
    double smAdpcmClamp = 0.0;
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
    double smFreezeBlend = 0.0;
    double smNoiseToRev = 1.0;
    double smSweepDepth = 0.0;
    // Order: vLOUT, vROUT, vIIR, vCOMB1..4, vWALL, vAPF1, vAPF2, vLIN, vRIN
    std::array<double, 12> smRegsVol {};

    double cachedClampAmt = -1.0;
    double clampThreshDb = 0.0;
    double clampKneeDb = 0.0;
    double clampThreshLin = 1.0;
    double clampKneeStartLin = 1.0;
    double clampKneeEndLin = 1.0;
    PeakLimiter adpcmLimiter;
    PeakLimiter masterLimiter;
    PeakLimiter wrapLimiter; // WRAP GLT brickwall: shared-RAM tank output only

    int clearState = 0; // 0=idle, 1=fade out, 2=hold zero, 3=fade in
    double clearPhase = 1.0;
    double clearGain = 1.0;
    double clearHoldRemaining = 0.0;
    double clearHoldTarget = 0.0;
    double lastWetEnv = 0.0;

    bool modeInit = false;
    uint32_t lastModeHash = 0;
    int apPreset = psxspu::kDefaultPresetIndex;
    int modeFadeState = 0; // 0=idle, 1=fade out, 2=fade in
    double modePhase = 1.0;
    double modeGain = 1.0;
    bool modeClearTank = false;
    int apClockMode = 0;
    int apBitMode = 0;
    double apWrapAmt = 0.0; // retired: the shared-RAM wrap morph is no longer routed to the output

    // ---- WRAP GLT: 8-tap octave delay stack (AGENTS.md §7) ----------------
    // Eight taps on the reverb wet, spaced by gtl_time_ms, each shifted one
    // whole octave further than the last, weighted by the geometric feedback
    // series. Sum of weights is 1-g^8 <= 1, so the stack cannot add gain, and
    // there is no recursion: a finite tap set is bounded by construction.
    static constexpr int kGtlLayers = 8;      // SPU reverb has 8 write destinations
    static constexpr int kGtlGainN = 512;     // raised-cosine crossfade table
    static constexpr double kGtlWindow = 1024.0; // shifter head travel, samples
    std::vector<double> gtlBufL, gtlBufR;
    size_t gtlPos = 0;
    std::array<double, kGtlLayers> gtlSweep {};        // per-layer head phase, samples
    std::array<double, kGtlGainN> gtlGainTable {};     // 0.5-0.5cos(2*pi*i/N)
    double smGtlFeed = 0.0;
    double smGtlTimeMs = 5.0;
    double smGtlPitchOct = 0.0;
    double gtlAaLpL = 0.0, gtlAaLpR = 0.0;             // anti-alias LP ahead of the heads
    double gtlDcX1L = 0.0, gtlDcY1L = 0.0;             // DC blocker after the heads
    double gtlDcX1R = 0.0, gtlDcY1R = 0.0;
    bool apGauss = true;
    bool apPmonGlitch = false;

    std::array<double, 2> curDapf { 0x01A5, 0x0139 };
    std::array<double, 2> tgtDapf { 0x01A5, 0x0139 };
    std::array<double, 2> apfXfadePos { 0.0, 0.0 };
    std::array<bool, 2> apfXfadeActive { false, false };

    std::array<double, 4> curComb { 45.0, 185.4, 92.2, 174.1 };
    std::array<double, 4> tgtComb { 45.0, 185.4, 92.2, 174.1 };
    std::array<double, 4> combXfadePos { 0.0, 0.0, 0.0, 0.0 };
    std::array<bool, 4> combXfadeActive { false, false, false, false };

    uint32_t fpdL = 0x783ad71bu;
    uint32_t fpdR = 0xb67026d3u;

    std::atomic<bool> clearRevRequest { false };
    std::atomic<bool> clearManualHold { false };
    std::atomic<float> vuLevel { 0.0f };
    std::atomic<float> peakFlag { 0.0f };
    std::atomic<float> envPlayhead { -1.0f };
    std::atomic<bool> gateLit { false };
    double uiPeakHoldSec = 0.0;
    double vuBallistic = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
