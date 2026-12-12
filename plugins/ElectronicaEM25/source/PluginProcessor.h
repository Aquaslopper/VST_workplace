#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <cstdint>
#include <vector>

// Electronica EM-25 — Soviet polyphonic string synthesizer (1985).
//
// Signal flow follows the hardware schematics (reference/electr25/schematics):
//   master generator (ShemaH) -> top-octave dividers in the keyboard (ShemaA/B)
//   -> footage buses -> SELECTOR: register mix + attack/decay for STRINGS/ORGAN (ShemaD)
//   -> fixed output filter -> CHORUS (ShemaG, always in the path, no panel controls)
//   -> ГРОМКОСТЬ (volume) -> stereo out.
// WINDS (ShemaE) taps the footage buses directly and has its own shared envelope,
// resonant filter and modulator (LFO), whose pitch output modulates the master
// generator — i.e. global vibrato — per the manual.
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
    static constexpr int maxVoices = 16;
    // Keyboard split (manual: left = accompaniment registers, right = solo registers).
    // The exact split key is not documented in the scans; C4 is used here.
    static constexpr int splitNote = 60;

    // Linear block-to-block parameter smoother (A -> B interpolation, no zipper noise).
    struct Sm
    {
        double cur = 0.0;
        double tgt = 0.0;
        double step = 0.0;

        void snap(double v) { cur = tgt = v; }
        void target(double v, double invN) { tgt = v; step = (tgt - cur) * invN; }
        double tick() { cur += step; return cur; }
    };

    enum StrStage { strIdle = 0, strAttack, strSustain, strRelease };
    enum WndStage { wndAttack = 0, wndDecay, wndSustain, wndRelease };

    struct Voice
    {
        bool active = false;
        bool keyDown = false;
        bool ringRelease = false; // rides the shared WINDS release after the last key went up
        int note = 0;
        uint32_t age = 0;
        std::array<double, 4> phase {};    // divider phases: 16', 8', 4', 2'
        std::array<double, 4> baseInc {};
        double strEnv = 0.0;               // per-voice STRINGS/ORGAN attack/decay envelope
        int strStage = strIdle;
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);

    void handleMidiMessage(const juce::MidiMessage& message);
    void startVoice(int note);
    void releaseVoice(int note);
    void resetSynthState();
    int countHeldKeys() const;

    // TRANSPOSER column (panel fig.5)
    juce::AudioParameterFloat* pTune = nullptr;      // СТРОЙ ±1/4 tone
    juce::AudioParameterFloat* pTime = nullptr;      // ВРЕМЯ — pedal shift ramp speed
    juce::AudioParameterFloat* pInterval = nullptr;  // ИНТЕРВАЛ — pedal shift interval
    juce::AudioParameterFloat* pPitch = nullptr;     // ТРАНСПОЗЕР slider ±1 octave (fader)
    juce::AudioParameterBool*  pOctave = nullptr;    // ОКТАВА button (+1 octave)
    juce::AudioParameterFloat* pVolume = nullptr;    // ГРОМКОСТЬ

    // STRINGS column (shared attack/decay with ORGAN per manual 6.2.2)
    std::array<juce::AudioParameterFloat*, 5> pStrLvl {}; // 16'L, 8'L, 4'L, 8'R, 4'R
    juce::AudioParameterFloat* pStrAttack = nullptr;
    juce::AudioParameterFloat* pStrDecay = nullptr;
    juce::AudioParameterBool*  pTails = nullptr;     // Кнопка СПАД: overlapping tails on/off

    // ORGAN column
    std::array<juce::AudioParameterFloat*, 7> pOrgLvl {}; // 16'L, 8'L, 4'L, 2'L, 8'R, 4'R, 2'R

    // SELECTOR column (section enable buttons with LEDs)
    juce::AudioParameterBool* pSelStrings = nullptr;
    juce::AudioParameterBool* pSelOrgan = nullptr;
    juce::AudioParameterBool* pSelWinds = nullptr;

    // WINDS column (ДУХОВЫЕ, ShemaE)
    std::array<juce::AudioParameterFloat*, 5> pWndLvl {}; // 16'L, 8'L, 4'L, 8'R, 4'R
    juce::AudioParameterFloat* pVibrato = nullptr;   // ВИБРАТО — LFO depth on the master generator
    juce::AudioParameterFloat* pSpeed = nullptr;     // СКОРОСТЬ — LFO speed
    juce::AudioParameterFloat* pDelay = nullptr;     // ЗАДЕРЖКА — LFO fade-in time
    juce::AudioParameterFloat* pWndAttack = nullptr; // АТАКА
    juce::AudioParameterFloat* pWndDecay = nullptr;  // СПАД
    juce::AudioParameterFloat* pWndSustain = nullptr;// ПОДДЕРЖКА
    juce::AudioParameterFloat* pWndRelease = nullptr;// ЗАТУХАНИЕ
    juce::AudioParameterFloat* pEnvAmount = nullptr; // ОГИБАЮЩАЯ — envelope -> filter
    juce::AudioParameterFloat* pModAmount = nullptr; // МОДУЛЯТОР — LFO -> filter
    juce::AudioParameterFloat* pCutoff = nullptr;    // СРЕЗ
    juce::AudioParameterFloat* pAccent = nullptr;    // АКЦЕНТ — formant emphasis at cutoff (resonance)
    juce::AudioParameterBool*  pWndMono = nullptr;   // filter/env trigger: poly (any key) / mono (all released)

    // ---- voices and shared section state ----
    std::array<Voice, maxVoices> voices {};
    uint32_t ageCounter = 0;
    int heldCount = 0;

    double windsEnv = 0.0;   // single shared envelope generator for the whole WINDS section
    int windsStage = 2;      // WndStage: starts in sustain (idle at level 0)

    double lfoPhase = 0.0;   // modulator (LFO), [0,1) turns
    double lfoLevel = 0.0;   // fade-in level gated by the WINDS section / ЗАДЕРЖКА

    double pedalValue = 0.0; // accent pedal (MIDI CC64) ramp toward pedalTarget
    double pedalTarget = 0.0;

    // fixed STRINGS/ORGAN output filter (selector sheet: "filter used in synths 1983-1986")
    double slpIc1 = 0.0, slpIc2 = 0.0;
    double slpA1 = 0.0, slpA2 = 0.0, slpA3 = 0.0;

    // WINDS resonant lowpass (TPT state variable)
    double vcfIc1 = 0.0, vcfIc2 = 0.0;

    // Chorus (ShemaG) — fixed hardware, no panel controls
    std::vector<double> chorusBuffer; // preallocated in prepareToPlay
    int chorusMask = 0;
    int chorusWrite = 0;
    double chorusPhase = 0.0;
    double chorusPhaseInc = 0.0;

    // per-sample smoothers
    std::array<Sm, 5> strSm {};
    std::array<Sm, 7> orgSm {};
    std::array<Sm, 5> wndSm {};
    Sm volSm, cutSm, lfoSpeedSm, pitchSm, envAmtSm, modAmtSm;

    double currentSampleRate = 44100.0;
    double invSampleRate = 1.0 / 44100.0;

    // Airwindows-style xorshift32 dither / denormal handling
    uint32_t fpdL = 0x1a2b3c4du;
    uint32_t fpdR = 0x5e6f7a8bu;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
