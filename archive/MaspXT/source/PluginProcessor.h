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
    double getTailLengthSeconds() const override { return 6.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    class Editor;

    static constexpr int maxVoices = 8;
    static constexpr size_t noiseTableSize = 1024;

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct Env
    {
        EnvStage stage = EnvStage::Idle;
        double level = 0.0;
        double stagePos = 0.0; // normalized progress 0..1 inside A/D/R for CRT playhead

        void reset() noexcept { stage = EnvStage::Idle; level = 0.0; stagePos = 0.0; }
        void noteOn() noexcept { stage = EnvStage::Attack; stagePos = 0.0; }
        void noteOff() noexcept
        {
            if (stage != EnvStage::Idle)
            {
                stage = EnvStage::Release;
                stagePos = 0.0;
            }
        }
        double process(double dt, double aSec, double dSec, double sLevel, double rSec) noexcept;
        double processAD(double dt, double aSec, double dSec) noexcept;
    };

    struct Svf2
    {
        double ic1 = 0.0;
        double ic2 = 0.0;

        void reset() noexcept { ic1 = ic2 = 0.0; }
        void step(double x, double g, double k, bool analog,
                  double& hp, double& bp, double& lp) noexcept;
    };

    struct Layer
    {
        double p1 = 0.0, p2 = 0.0, p3 = 0.0;
        double fltOffset = 1.0;
        double driftVal = 0.0, driftTarget = 0.0, driftCnt = 0.0;
        uint32_t noiseSeed = 0x9e3779b9u;
        uint32_t driftSeed = 0x85ebca6bu;
        Svf2 svf1, svf2;

        void clearFilters() noexcept { svf1.reset(); svf2.reset(); }
        void reset() noexcept
        {
            p1 = p2 = p3 = 0.0;
            fltOffset = 1.0;
            driftVal = driftTarget = driftCnt = 0.0;
            clearFilters();
        }
    };

    struct Voice
    {
        bool active = false, held = false, sustained = false;
        int note = -1;
        uint64_t age = 0;
        double velocity = 0.0, freqHz = 261.63, stealGain = 1.0;
        double lfo1Phase = 0.0, lfo1Hold = 0.0, lfo1Delay = 0.0;
        double lfo2Phase = 0.0, lfo2Hold = 0.0, lfo2Delay = 0.0;
        Env ampEnv, fltEnv, modEnv;
        std::array<Layer, 2> layers {};

        void hardReset() noexcept
        {
            active = held = sustained = false;
            note = -1;
            velocity = 0.0;
            stealGain = 1.0;
            lfo1Phase = lfo1Hold = lfo1Delay = 0.0;
            lfo2Phase = lfo2Hold = lfo2Delay = 0.0;
            ampEnv.reset();
            fltEnv.reset();
            modEnv.reset();
            for (auto& l : layers) l.reset();
        }
    };

    enum Param
    {
        fltMode = 0, fltCutoff, fltReso, fltEnvAmt, fltKey,
        osc1Wave, osc1Coarse, osc1Fine,
        osc2Wave, osc2Coarse, osc2Fine,
        oscMix, ringMod,
        osc3Wave, osc3Amt, oscPw, oscFm,
        ampAtk, ampDec, ampSus, ampRel,
        fltAtk, fltDec, fltSus, fltRel, envLink,
        lfo1Amt, lfo1Rate, lfo1Delay, lfo1Wave, lfo1Dest, lfo1Sync, lfo1Reset,
        lfo2Amt, lfo2Rate, lfo2Delay, lfo2Wave, lfo2Dest, lfo2Sync, lfo2Reset,
        modAtk, modDec, modAmt, modDest,
        velAmp, velFlt,
        outTone, outDrive, outDriveAmt, outVol,
        optDual, optAnalog, optWNoise,
        numParams
    };

    template <typename T>
    void render(juce::AudioBuffer<T>& buffer, juce::MidiBuffer& midi);

    void handleMidi(const juce::MidiMessage& msg);
    void noteOn(int note, float velocity);
    void noteOff(int note);
    void allNotesOff() noexcept;
    double readBpm() const noexcept;
    double evalLfoWave(int wave, double phase, double hold) noexcept;
    double sampleNoiseTable(double phase) const noexcept;

    std::array<juce::AudioProcessorParameter*, numParams> allParams {};
    juce::AudioParameterChoice* pFltMode = nullptr;
    juce::AudioParameterFloat* pFltCutoff = nullptr;
    juce::AudioParameterFloat* pFltReso = nullptr;
    juce::AudioParameterFloat* pFltEnv = nullptr;
    juce::AudioParameterFloat* pFltKey = nullptr;

    juce::AudioParameterChoice* pOsc1Wave = nullptr;
    juce::AudioParameterFloat* pOsc1Coarse = nullptr;
    juce::AudioParameterFloat* pOsc1Fine = nullptr;

    juce::AudioParameterChoice* pOsc2Wave = nullptr;
    juce::AudioParameterFloat* pOsc2Coarse = nullptr;
    juce::AudioParameterFloat* pOsc2Fine = nullptr;

    juce::AudioParameterFloat* pOscMix = nullptr;
    juce::AudioParameterBool* pRingMod = nullptr;

    juce::AudioParameterChoice* pOsc3Wave = nullptr;
    juce::AudioParameterFloat* pOsc3Amt = nullptr;
    juce::AudioParameterFloat* pOscPw = nullptr;
    juce::AudioParameterFloat* pOscFm = nullptr;

    juce::AudioParameterFloat* pAmpAtk = nullptr;
    juce::AudioParameterFloat* pAmpDec = nullptr;
    juce::AudioParameterFloat* pAmpSus = nullptr;
    juce::AudioParameterFloat* pAmpRel = nullptr;

    juce::AudioParameterFloat* pFltAtk = nullptr;
    juce::AudioParameterFloat* pFltDec = nullptr;
    juce::AudioParameterFloat* pFltSus = nullptr;
    juce::AudioParameterFloat* pFltRel = nullptr;
    juce::AudioParameterBool* pEnvLink = nullptr;

    juce::AudioParameterFloat* pLfo1Amt = nullptr;
    juce::AudioParameterFloat* pLfo1Rate = nullptr;
    juce::AudioParameterFloat* pLfo1Delay = nullptr;
    juce::AudioParameterChoice* pLfo1Wave = nullptr;
    juce::AudioParameterChoice* pLfo1Dest = nullptr;
    juce::AudioParameterBool* pLfo1Sync = nullptr;
    juce::AudioParameterBool* pLfo1Reset = nullptr;

    juce::AudioParameterFloat* pLfo2Amt = nullptr;
    juce::AudioParameterFloat* pLfo2Rate = nullptr;
    juce::AudioParameterFloat* pLfo2Delay = nullptr;
    juce::AudioParameterChoice* pLfo2Wave = nullptr;
    juce::AudioParameterChoice* pLfo2Dest = nullptr;
    juce::AudioParameterBool* pLfo2Sync = nullptr;
    juce::AudioParameterBool* pLfo2Reset = nullptr;

    juce::AudioParameterFloat* pModAtk = nullptr;
    juce::AudioParameterFloat* pModDec = nullptr;
    juce::AudioParameterFloat* pModAmt = nullptr;
    juce::AudioParameterChoice* pModDest = nullptr;

    juce::AudioParameterFloat* pVelAmp = nullptr;
    juce::AudioParameterFloat* pVelFlt = nullptr;

    juce::AudioParameterFloat* pOutTone = nullptr;
    juce::AudioParameterBool* pOutDrive = nullptr;
    juce::AudioParameterFloat* pOutDriveAmt = nullptr;
    juce::AudioParameterFloat* pOutVol = nullptr;

    juce::AudioParameterBool* pOptDual = nullptr;
    juce::AudioParameterBool* pOptAnalog = nullptr;
    juce::AudioParameterBool* pOptWNoise = nullptr;

    double currentSampleRate = 44100.0;
    double pitchBendSemis = 0.0;
    bool sustainPedal = false;
    uint64_t noteCounter = 0;

    // Free-running LFO phases used when RESET is disabled on a voice trigger.
    double lfo1FreePhase = 0.0, lfo1FreeHold = 0.0;
    double lfo2FreePhase = 0.0, lfo2FreeHold = 0.0;

    // Block-to-block smoothed continuous parameters.
    bool smoothInit = false;
    double smCutoff = 0.56, smReso = 0.28, smFltEnv = 0.58;
    double smOscMix = 0.50, smOsc3Amt = 0.0, smPw = 0.0, smFm = 0.0;
    double smTone = 0.50, smDriveAmt = 0.35, smVol = 0.72;

    // Distortion Tone filter state (per channel, active when Drive is enabled).
    double toneLpL = 0.0, toneLpR = 0.0;
    double toneTiltL = 0.0, toneTiltR = 0.0;

    // Fixed cyclic noise wavetable used when W.NOISE is off.
    std::array<double, noiseTableSize> noiseTable {};

    uint32_t globalSeed = 0x51a7e3b9u;
    uint32_t fpdL = 1u, fpdR = 2u;

    std::array<Voice, maxVoices> voices {};

    // Read by the editor at 30 Hz for CRT envelope playheads and peak LED.
    std::atomic<float> ampPlayhead { -1.0f };
    std::atomic<float> fltPlayhead { -1.0f };
    std::atomic<float> peakFlag { 0.0f };
    int uiPeakHold = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
