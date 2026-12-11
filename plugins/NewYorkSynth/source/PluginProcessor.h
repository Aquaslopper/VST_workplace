#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>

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
    static constexpr int maxVoices = 8;
    static constexpr int numOscs = 3;

    struct WestCoastFolderADAA
    {
        static constexpr int pts = 14;
        std::array<double, pts> xs {};
        std::array<double, pts> ys {};
        std::array<double, pts> slopes {};
        std::array<double, pts> intercepts {};
        double xPrev = 0.0;
        double adPrev = 0.0;
        bool initialized = false;

        WestCoastFolderADAA() noexcept;

        void reset() noexcept
        {
            xPrev = 0.0;
            adPrev = 0.0;
            initialized = false;
        }

        double process(double x) noexcept;
    };

    struct DistStage
    {
        double dcX1 = 0.0;
        double dcY1 = 0.0;
        double prevIn = 0.0;

        // Airwindows Tube2 state
        double tubePrev = 0.0;

        // Airwindows ToTape5 state
        std::array<double, 3> midRoller {};
        std::array<double, 3> headBump {};
        int tapeFlip = 1;
        uint32_t tapeRng = 17;

        // Airwindows Slew2 (2x oversampled ATA) state
        double lataLast1 = 0.0;
        double lataLast2 = 0.0;
        double lataLast3 = 0.0;
        double lataLastOut = 0.0;
        double lataA = 0.0;
        double lataB = 0.0;
        double lataC = 0.0;
        double lataPrevDiff = 0.0;
        bool lataFlip = false;

        // Airwindows Drive state
        double drvIirA = 0.0;
        double drvIirB = 0.0;
        bool drvFlip = false;

        // Surge XT WestCoastFolderADAA state
        WestCoastFolderADAA buchlaFolder;

        // FM state
        double fmState = 0.0;

        // Airwindows DeRez2 state
        double drPos = 0.0;
        double drIncA = 1.0;
        double drIncB = 0.0;
        double drHeld = 0.0;
        double drLastIn = 0.0;
        double drLastOut = 0.0;
        double drLastDry = 0.0;

        void reset() noexcept
        {
            dcX1 = 0.0;
            dcY1 = 0.0;
            prevIn = 0.0;
            tubePrev = 0.0;
            midRoller.fill(0.0);
            headBump.fill(0.0);
            tapeFlip = 1;
            tapeRng = 17;
            lataLast1 = 0.0;
            lataLast2 = 0.0;
            lataLast3 = 0.0;
            lataLastOut = 0.0;
            lataA = 0.0;
            lataB = 0.0;
            lataC = 0.0;
            lataPrevDiff = 0.0;
            lataFlip = false;
            drvIirA = 0.0;
            drvIirB = 0.0;
            drvFlip = false;
            buchlaFolder.reset();
            fmState = 0.0;
            drPos = 0.0;
            drIncA = 1.0;
            drIncB = 0.0;
            drHeld = 0.0;
            drLastIn = 0.0;
            drLastOut = 0.0;
            drLastDry = 0.0;
        }

        double process(double x, int type, double drive, double bias, double sampleRate) noexcept;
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

        void process(double v0, double cutoffHz, double resNorm, double drive, double sampleRate,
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

        std::array<double, numOscs> phases {};
        std::array<std::array<double, 6>, numOscs> superPhases {};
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
            static constexpr std::array<double, 6> kInitSuperPhases { 0.13, 0.29, 0.41, 0.59, 0.73, 0.89 };
            for (auto& sp : superPhases)
                sp = kInitSuperPhases;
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

    // Bus NY Parallel Compression (Airwindows Pressure5) + Smile EQ + Texture state
    std::array<DistStage, 2> busDist {};
    Pressure5Bus nyPressure {};
    std::array<double, 2> nyHpX1 {};
    std::array<double, 2> nyHpY1 {};
    std::array<double, 2> nyLowState {};
    std::array<double, 2> nyMidState {};
    std::array<double, 2> nyHighState {};
    double limiterGrDb = 0.0;

    double currentSampleRate = 44100.0;
    std::array<double, numOscs> oscLevelA { 0.85, 0.60, 0.55 };
    std::array<double, numOscs> oscDriveA { 0.25, 0.30, 0.20 };
    std::array<double, numOscs> oscBiasA { 0.0, 0.0, 0.0 };
    double cutoffA = 1800.0;
    double resoA = 0.35;
    double envAmtA = 0.35;
    double fltDriveA = 0.25;
    double keyTrkA = 0.35;
    double sustainA = 0.72;
    double lfoRateA = 2.4;
    double lfoWarpA = 0.15;
    double lfoToPitchA = 0.0;
    double lfoToCutoffA = 0.18;
    double nyParallelA = 0.35;
    double busDriveA = 0.45;
    double gainRedA = 0.0;
    double spreadA = 0.40;
    double volGainA = 1.0;

    uint32_t fpdL = 17;
    uint32_t fpdR = 19;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
