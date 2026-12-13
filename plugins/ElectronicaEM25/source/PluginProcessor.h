#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <vector>
#include <cstdint>

// Electronica EM-25 (Электроника ЭМ-25) — Soviet string synthesizer.
// DSP-first pass. Signal model follows the museum manual/schematics
// (reference/electr25/):
//   - One master generator (ShemaH) whose pitch is controlled globally
//     (СТРОЙ/ТРАНСПОЗЕР/ОКТАВА/ВИБРАТО) => all footage is derived from it.
//   - Keyboard divider chains (ShemaA/B) produce footage taps per key.
//   - STRINGS + ORGAN share attack/decay envelope behavior (ShemaD, §6.2.2).
//   - WINDS has its own ADSR + filter/modulator (ShemaE, §6.2.3).
//   - CHORUS is a fixed hardware effect (ShemaG).
//   - ГРОМКОСТЬ is the on-panel master volume (pedal on hardware; no VST pedal).
//
// Footage registers (16'/8'/4'/2') are LEVELS for the left/right KEYBOARD
// halves (split), not stereo routing and not octave transpose.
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

    juce::MidiKeyboardState& getKeyboardState() noexcept { return keyboardState; }

public:
    static constexpr int kLowestNote  = 36; // C2
    static constexpr int kHighestNote = 84; // C6 (49-key instrument)

private:
    static constexpr int kNumKeys     = kHighestNote - kLowestNote + 1; // 49
    static constexpr int kSplitNote   = 60; // C4: first key of the right half (keyboard split)

    struct Sm
    {
        double cur = 0.0;
        double tgt = 0.0;
        double step = 0.0;

        void snap(double v) noexcept { cur = tgt = v; step = 0.0; }
        void target(double v, double invN) noexcept { tgt = v; step = (tgt - cur) * invN; }
        void tick() noexcept { cur += step; }
    };

    enum class StrStage { idle = 0, attack, sustain, release };
    enum class WndStage { attack = 0, decay, sustain, release };

    struct Voice
    {
        bool active = false;
        bool keyDown = false;
        bool wndRing = false;   // keeps oscillator available during shared winds release tail
        int  note = 0;
        uint32_t age = 0;

        double   strEnv = 0.0;
        StrStage strStage = StrStage::idle;
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);

    void handleMidiMessage(const juce::MidiMessage& message);
    void startVoice(int note);
    void releaseVoice(int note);
    void allNotesOff();
    void resetSynthState();
    int  countHeldKeys() const noexcept;

    static double sanitize(double v) noexcept;
    static double softLimit(double x) noexcept;

    juce::MidiKeyboardState keyboardState;

    // POWER (СЕТЬ)
    juce::AudioParameterBool*  pPower = nullptr;

    // TRANSPOSER (рис.5)
    juce::AudioParameterFloat* pTune = nullptr;       // СТРОЙ
    juce::AudioParameterFloat* pTime = nullptr;       // ВРЕМЯ
    juce::AudioParameterFloat* pInterval = nullptr;   // ИНТЕРВАЛ
    juce::AudioParameterFloat* pVolume = nullptr;     // ГРОМКОСТЬ (on-panel master volume)
    juce::AudioParameterBool*  pOctave = nullptr;     // ОКТАВА
    juce::AudioParameterFloat* pTranspose = nullptr;  // ТРАНСПОЗЕР slider (-/+)

    // STRINGS (рис.2, §6.2.2) - shared envelope with ORGAN
    juce::AudioParameterFloat* pStrAttack = nullptr;
    juce::AudioParameterFloat* pStrDecay = nullptr;
    juce::AudioParameterBool*  pStrTails = nullptr;   // СПАД button (tail layering)
    std::array<juce::AudioParameterFloat*, 5> pStrReg {}; // 16'L,8'L,4'L,8'R,4'R

    // ORGAN (рис.3, §6.2.2)
    std::array<juce::AudioParameterFloat*, 7> pOrgReg {}; // 16'L,8'L,4'L,2'L,8'R,4'R,2'R

    // SELECTOR (рис.4, §6.2.1)
    juce::AudioParameterBool* pSelStrings = nullptr;
    juce::AudioParameterBool* pSelOrgan = nullptr;
    juce::AudioParameterBool* pSelWinds = nullptr;

    // WINDS / ДУХОВЫЕ (рис.1, §6.2.3)
    juce::AudioParameterFloat* pWndVibrato = nullptr;  // ВИБРАТО (depth, global master-generator FM)
    std::array<juce::AudioParameterFloat*, 5> pWndReg {}; // 16'L,8'L,4'L,8'R,4'R
    juce::AudioParameterFloat* pWndSpeed = nullptr;    // СКОРОСТЬ
    juce::AudioParameterFloat* pWndDelay = nullptr;    // ЗАДЕРЖКА (LFO fade-in)
    juce::AudioParameterFloat* pWndAttack = nullptr;   // А
    juce::AudioParameterFloat* pWndDecay = nullptr;    // С
    juce::AudioParameterFloat* pWndSustain = nullptr;  // П
    juce::AudioParameterFloat* pWndRelease = nullptr;  // З
    juce::AudioParameterBool*  pWndMono = nullptr;     // mono/multi envelope trigger
    juce::AudioParameterFloat* pWndEnvAmount = nullptr; // ОГИБАЮЩАЯ -> filter
    juce::AudioParameterFloat* pWndModAmount = nullptr; // МОДУЛЯТОР -> filter
    juce::AudioParameterFloat* pWndCutoff = nullptr;    // СРЕЗ
    juce::AudioParameterFloat* pWndAccent = nullptr;    // АКЦЕНТ

    // ---- Master generator (ShemaH): one oscillator per pitch class at top octave.
    static constexpr int kMasterOctaveBase = 84; // C6
    std::array<double, 12> masterPhase {};  // [0,1)
    std::array<double, 12> masterCycles {}; // unwrapped cycle count, wrapped at 65536
    std::array<double, 12> masterInc {};    // per-sample increment at base pitch

    // ---- Voice state (one per instrument key)
    std::array<Voice, kNumKeys> voices {};
    uint32_t ageCounter = 0;
    int heldCount = 0;

    // ---- Shared WINDS envelope (ShemaE)
    double   windsEnv = 0.0;
    WndStage windsStage = WndStage::sustain;

    // ---- LFO / modulator
    double lfoPhase = 0.0;
    double lfoLevel = 0.0;

    // ---- Transposer pedal-like glide value (driven by CC64 / interval+time)
    double pedalPos = 0.0;
    double pedalTarget = 0.0;

    // ---- Fixed STRINGS/ORGAN output lowpass (ShemaD / selector block)
    double strLpIc1 = 0.0;
    double strLpIc2 = 0.0;
    double strLpA1 = 0.0;
    double strLpA2 = 0.0;
    double strLpA3 = 0.0;

    // ---- WINDS resonant lowpass (ShemaE)
    double vcfIc1 = 0.0;
    double vcfIc2 = 0.0;

    // ---- Chorus (ShemaG), fixed hardware effect
    std::vector<double> chorusBuf;
    int chorusMask = 0;
    int chorusWrite = 0;
    double chorusPhase = 0.0;
    double chorusPhaseInc = 0.0;

    // ---- Smoothers
    std::array<Sm, 5> strSm {};
    std::array<Sm, 7> orgSm {};
    std::array<Sm, 5> wndSm {};
    Sm tuneSm, transposeSm, volumeSm, cutoffSm, speedSm, envAmtSm, modAmtSm, vibratoSm;

    double sampleRateHz = 44100.0;
    double invSampleRate = 1.0 / 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
