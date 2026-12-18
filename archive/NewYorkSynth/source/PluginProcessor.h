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

private:
    static constexpr int maxVoices = 6;
    static constexpr int numOscs = 3;

    // Ohmicide-style per-oscillator distortion strip: each mode is a distinct circuit model
    // (12AX7 triode, Jiles-Atherton tape, gear/spring mech, FMV-stack amp, wavefolder, PM, crush).
    // Drive = circuit intensity, Saturation = wet amount of the shaped signal. No hidden limiters here:
    // the only limiter in the plugin is Gain Red at the end of the chain.
    struct DistStage
    {
        double dcX1 = 0.0;
        double dcY1 = 0.0;
        double preHpX1 = 0.0;
        double preHpY1 = 0.0;
        double c2X1 = 0.0;
        double c2Y1 = 0.0;
        double lpState = 0.0;
        double gridCapBias = 0.0;
        double jaHPrev = 0.0;
        double jaM = 0.0;
        double slewM = 0.0;
        double svfIc1 = 0.0;
        double svfIc2 = 0.0;
        double fmvLow = 0.0;
        double fmvMid = 0.0;
        double cabLp = 0.0;
        double cabMid = 0.0;
        double envSag = 0.0;
        double prevIn = 0.0;
        double springPos = 0.0;
        double springVel = 0.0;
        double fmState = 0.0;
        double holdSample = 0.0;
        double holdCounter = 0.0;
        double rattlePhase = 0.0;

        // Sample-rate / drive-dependent circuit constants cached so process() never
        // recomputes exp/tan of constants on every call (audio-thread CPU saver).
        double ksr = -1.0;
        double kdEff = -1.0;
        double cPreR = 0.0;
        double cSagAtt = 0.0;
        double cSagRel = 0.0;
        double cDcR = 0.0;
        double cTubeMillerC = 0.0;
        double cTubeChg = 0.0;
        double cTubeRel = 0.0;
        double cTubeC2R = 0.0;
        double cTapePreC = 0.0;
        double cTapeBumpG = 0.0;
        double cAmpHpR = 0.0;
        double cAmpLowC = 0.0;
        double cAmpMidC = 0.0;
        double cAmpTanG = 0.0;
        double cAmpCabC = 0.0;
        double cAmpCabMidC = 0.0;

        void updateConstants(double sampleRate, double dEff) noexcept;

        void reset() noexcept
        {
            dcX1 = 0.0;
            dcY1 = 0.0;
            preHpX1 = 0.0;
            preHpY1 = 0.0;
            c2X1 = 0.0;
            c2Y1 = 0.0;
            lpState = 0.0;
            gridCapBias = 0.0;
            jaHPrev = 0.0;
            jaM = 0.0;
            slewM = 0.0;
            svfIc1 = 0.0;
            svfIc2 = 0.0;
            fmvLow = 0.0;
            fmvMid = 0.0;
            cabLp = 0.0;
            cabMid = 0.0;
            envSag = 0.0;
            prevIn = 0.0;
            springPos = 0.0;
            springVel = 0.0;
            fmState = 0.0;
            holdSample = 0.0;
            holdCounter = 0.0;
            rattlePhase = 0.0;
            ksr = -1.0;
            kdEff = -1.0;
        }

        double process(double x, int type, double drive, double sat, double bias, double sampleRate) noexcept;
    };

    struct Pressure5Bus
    {
        double muSpeedA = 1000.0;
        double muSpeedB = 1000.0;
        double muCoeffA = 1.0;
        double muCoeffB = 1.0;
        double lastL = 0.0;
        double lastR = 0.0;
        double slewMax = 0.0;
        bool flip = false;

        // Sample-rate-dependent constants, computed once per block in prepare()
        double cRelease = 0.0;
        double cFastest = 0.0;
        double cMewiness = 0.0;

        void prepare(double sampleRate) noexcept;
        void reset() noexcept
        {
            muSpeedA = 1000.0;
            muSpeedB = 1000.0;
            muCoeffA = 1.0;
            muCoeffB = 1.0;
            lastL = 0.0;
            lastR = 0.0;
            slewMax = 0.0;
            flip = false;
        }

        void process(double& L, double& R, double sampleRate) noexcept;
    };

    struct TptSvf
    {
        double ic1eq = 0.0;
        double ic2eq = 0.0;

        void reset() noexcept
        {
            ic1eq = 0.0;
            ic2eq = 0.0;
        }

        void process(double v0, double g, double resNorm, double drive, double clipDrive,
                     double& lpOut, double& bpOut, double& hpOut) noexcept;
    };

    struct Voice
    {
        enum class EnvStage { idle, attack, decay, sustain, release };

        bool active = false;
        bool sustained = false;
        int noteNumber = 60;
        uint64_t noteAge = 0;
        double velocity = 1.0;

        double targetFreqHz = 261.63;
        double currentFreqHz = 261.63;
        double panPos = 0.0;

        // Cached transcendentals, recomputed only when their inputs change
        double kfFreq = -1.0;
        double kfTrk = -1.0;
        double kfVal = 1.0;
        double svfFC = -1.0;
        double svfG = 0.0;
        double cutX = 0.0;
        double cutPowVal = 1.0;
        bool cutPowValid = false;

        std::array<double, numOscs> phases {};
        std::array<std::array<double, 2>, numOscs> superPhases {};
        std::array<DistStage, numOscs> oscDist {};
        std::array<DistStage, numOscs> oscDistR {};

        EnvStage envStage = EnvStage::idle;
        double envLevel = 0.0;
        double envReleaseStart = 0.0;
        double envReleasePos = 0.0;

        TptSvf svf1L;
        TptSvf svf1R;
        TptSvf svf2L;
        TptSvf svf2R;

        void reset() noexcept
        {
            active = false;
            sustained = false;
            panPos = 0.0;
            envStage = EnvStage::idle;
            envLevel = 0.0;
            envReleaseStart = 0.0;
            envReleasePos = 0.0;
            phases.fill(0.0);
            static constexpr std::array<double, 2> kInitSuperPhases { 0.13, 0.29 };
            for (auto& sp : superPhases)
                sp = kInitSuperPhases;
            kfFreq = -1.0;
            kfTrk = -1.0;
            svfFC = -1.0;
            cutPowValid = false;
            for (auto& d : oscDist)
                d.reset();
            for (auto& d : oscDistR)
                d.reset();
            svf1L.reset();
            svf1R.reset();
            svf2L.reset();
            svf2R.reset();
        }
    };

    struct OscParamSet
    {
        juce::AudioParameterChoice* wave = nullptr;
        juce::AudioParameterFloat* pitch = nullptr;
        juce::AudioParameterFloat* fine = nullptr;
        juce::AudioParameterFloat* level = nullptr;
        juce::AudioParameterChoice* distType = nullptr;
        juce::AudioParameterFloat* drive = nullptr;
        juce::AudioParameterFloat* sat = nullptr;
        juce::AudioParameterFloat* bias = nullptr;
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);

    void handleMidiMessage(const juce::MidiMessage& msg);
    void startVoice(int noteNumber, float velocity);
    void releaseVoice(int noteNumber);
    void resetSynthState();

    // Parameters: 3 Oscillator Columns (Ohmicide-inspired per-oscillator distortion strips)
    std::array<OscParamSet, numOscs> oscParams {};

    // Parameters: Filter
    juce::AudioParameterFloat* cutoffParam = nullptr;
    juce::AudioParameterFloat* resoParam = nullptr;
    juce::AudioParameterFloat* envAmtParam = nullptr;
    juce::AudioParameterFloat* fltDriveParam = nullptr;
    juce::AudioParameterFloat* fltClipParam = nullptr;
    juce::AudioParameterChoice* fltModeParam = nullptr;
    juce::AudioParameterFloat* keyTrkParam = nullptr;

    // Parameters: Env & LFO
    juce::AudioParameterFloat* attackParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sustainParam = nullptr;
    juce::AudioParameterFloat* releaseParam = nullptr;
    juce::AudioParameterFloat* lfoRateParam = nullptr;
    juce::AudioParameterFloat* lfoWarpParam = nullptr;
    juce::AudioParameterFloat* lfoToPitchParam = nullptr;
    juce::AudioParameterFloat* lfoToCutoffParam = nullptr;
    juce::AudioParameterFloat* lfoPitchDepthParam = nullptr;
    juce::AudioParameterFloat* lfoCutDepthParam = nullptr;

    // Parameters: NY Parallel & Output
    juce::AudioParameterChoice* busFlavorParam = nullptr;
    juce::AudioParameterFloat* busDriveParam = nullptr;
    juce::AudioParameterFloat* nyParallelParam = nullptr;
    juce::AudioParameterFloat* gainRedParam = nullptr;
    juce::AudioParameterFloat* volParam = nullptr;
    juce::AudioParameterFloat* spreadParam = nullptr;
    juce::AudioParameterFloat* glideParam = nullptr;

    // Voice & Global DSP State
    std::array<Voice, maxVoices> voices {};
    uint64_t voiceCounter = 0;
    bool sustainPedal = false;
    double pitchBendSemis = 0.0;
    double modWheel = 0.0;
    double lastPlayedHz = 0.0;

    // Global LFO with zero-DC symmetric Warp state
    double lfoPhase = 0.0;
    double lfoSmooth = 0.0;

    // Bus NY Parallel Compression (Airwindows Pressure5) + Smile EQ + Texture state
    std::array<DistStage, 2> busDist {};
    Pressure5Bus nyPressure {};
    std::array<double, 2> nyHpX1 {};
    std::array<double, 2> nyHpY1 {};
    std::array<double, 2> nyLowState {};
    std::array<double, 2> nyMidState {};
    std::array<double, 2> nyHighState {};
    double limiterGrDb = 0.0;
    std::vector<double> spreadBufM; // power-of-two, sized to the sample rate in resetSynthState
    size_t spreadMask = 0;
    size_t spreadWriteIdx = 0;

    // SuperSaw stereo gain table + normalizer (depend on Spread alone)
    double superCachedSpread = -1.0;
    std::array<double, 2> superGL {};
    std::array<double, 2> superGR {};
    double superNorm = 1.0;

    double currentSampleRate = 44100.0;
    std::array<double, numOscs> oscLevelA { 0.85, 0.60, 0.55 };
    std::array<double, numOscs> oscDriveA { 0.0, 0.0, 0.0 };
    std::array<double, numOscs> oscSatA { 0.0, 0.0, 0.0 };
    std::array<double, numOscs> oscBiasA { 0.0, 0.0, 0.0 };
    double cutoffA = 1800.0;
    double resoA = 0.35;
    double envAmtA = 0.35;
    double fltDriveA = 0.0;
    double fltClipA = 0.0;
    double keyTrkA = 0.35;
    double sustainA = 0.72;
    double lfoRateA = 2.4;
    double lfoWarpA = 0.15;
    double lfoToPitchA = 0.0;
    double lfoToCutoffA = 0.0;
    double lfoPitchDepthA = 6.0;
    double lfoCutDepthA = 3.5;
    double nyParallelA = 0.35;
    double busDriveA = 0.45;
    double gainRedA = 1.0;
    double spreadA = 0.40;
    double volGainA = 1.0;

    uint32_t fpdL = 17;
    uint32_t fpdR = 19;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
