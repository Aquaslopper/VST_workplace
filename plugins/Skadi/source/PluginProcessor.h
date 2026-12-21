#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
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
    double getTailLengthSeconds() const override { return 20.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // ---- Lock-free transport from the editor wheels (message thread -> audio thread).
    void setUiPitchWheel(float normalised) noexcept { uiPitch.store(normalised, std::memory_order_relaxed); }
    void setUiModWheel(float normalised) noexcept    { uiMod.store(normalised, std::memory_order_relaxed); }

    // ---- Lock-free telemetry for the editor (audio thread -> message thread).
    float getShaperLevel() const noexcept { return shaperLevel.load(std::memory_order_relaxed); }
    float getModAPhase() const noexcept   { return modAPhase.load(std::memory_order_relaxed); }
    float getModCPhase() const noexcept   { return modCPhase.load(std::memory_order_relaxed); }
    int   getActiveVoices() const noexcept{ return activeVoices.load(std::memory_order_relaxed); }

private:
    // Fast indexable parameter table. IDs are stable for host automation.
    // Deliberately NOT AudioProcessorValueTreeState: plain parameter groups
    // keep the existing flat "skadi" XML state format bit-compatible with
    // saved projects, and keep this plugin eligible for the partial headless
    // harness (AGENTS.md section 5 forbids pulling APVTS into it). The cached
    // AudioParameterFloat/Choice/Bool pointers below are the raw-parameter
    // access path: their get()/getIndex() are lock-free atomic loads.
    enum Param
    {
        // Voice / global
        polyphony, velocity, portamento, voices, atk, gshift, gmod, keytrack, ktshift, spread,
        // MOD A (LFO 1)
        ma_wave, ma_sync, ma_env, ma_lfo, ma_rate, ma_pitch, ma_index, ma_shift,
        // MOD C (LFO 2 / router)
        mc_wave, mc_sync, mc_env, mc_lfo, mc_rate, mc_motion, mc_vol, mc_filter, mc_moda,
        // OSC A
        oa_wave, oa_motion, oa_sweep, oa_index, oa_indexmod, oa_shift, oa_octave, oa_fine,
        oa_atk, oa_dec, oa_sus, oa_rel, oa_vol,
        // OSC B
        ob_wave, ob_motion, ob_sweep, ob_index, ob_indexmod, ob_shift, ob_octave, ob_fine,
        ob_atk, ob_dec, ob_sus, ob_rel, ob_vol,
        // Filter envelope
        fe_atk, fe_dec, fe_sus, fe_rel, fe_inv, fe_amt,
        // Shaper
        sh_env, sh_kbd, sh_amt, sh_drive, sh_mix, sh_curve, sh_tone, semi,
        // Effects slot
        fx_mode, fx_mix, fx_time, fx_feedback, fx_pan, fx_width,
        // Master
        m_drive, m_driveamt, m_volume, m_mute, m_softclip, m_bypass,
        // Reverb
        rv_size, rv_decay, rv_damp,
        // Wavetable bank select (new IDs; all pre-existing IDs unchanged)
        oa_wt, ob_wt,
        paramCount
    };

    static constexpr int maxVoices = 16;
    static constexpr int wtFrames = 16;
    static constexpr int wtSize = 1024;
    static constexpr int wtBankCount = 6; // Saw, Square, Pulse, Triangle, Formant, Harmonic

    // Envelopes are juce::ADSR (see Voice below): sample rate is pushed from
    // prepareToPlay() and parameters are refreshed per block in render(), so
    // held notes still track automation. No hand-rolled envelope state.

    struct Voice
    {
        bool active = false, held = false, sustained = false;
        int note = -1;
        uint64_t age = 0;
        double velocity = 0.8;
        double atkScale = 1.0;
        double freq = 261.63, targetFreq = 261.63;
        double phaseA = 0.0, phaseB = 0.0;
        double sweepA = 0.0, sweepB = 0.0;
        double smCutoff = 1500.0;
        double panL = 0.7071067811865476, panR = 0.7071067811865476;
        uint32_t noiseSeed = 0x9E3779B9u;
        juce::ADSR ampA, ampB, fenv;

        void hardReset() noexcept
        {
            active = held = sustained = false;
            note = -1;
            phaseA = phaseB = sweepA = sweepB = 0.0;
            smCutoff = 1500.0;
            ampA.reset(); ampB.reset(); fenv.reset();
        }
    };

    // Global LFO (MOD A / MOD C).
    struct Lfo
    {
        double phase = 0.0;
        void reset() noexcept { phase = 0.0; }
    };

    // Compact Schroeder plate: 4 damped combs + 2 allpasses, soft-clipped feedback.
    struct Schroeder
    {
        static constexpr int numComb = 4;
        static constexpr int numAp = 2;
        static constexpr int maxDelaySamples = 32768;

        std::array<juce::dsp::DelayLine<double>, numComb> combs;
        std::array<juce::dsp::DelayLine<double>, numAp> allpass;
        std::array<double, numComb> lp {};
        std::array<double, numComb> combDelaySec {};
        std::array<double, numComb> combGain {};
        double apDelaySec[numAp] { 0.005, 0.0017 };
        double apGain = 0.7;
        double sampleRate = 44100.0;
        double dampCoef = 1.0;
        double channelScale = 1.0;

        void prepare(double sampleRate, double maxSeconds, double channelScale);
        void reset() noexcept;
        void setParams(double size01, double decaySeconds, double damp01) noexcept;
        double process(double x) noexcept;
    };

    template <typename Sample> void render(juce::AudioBuffer<Sample>&, juce::MidiBuffer&);
    void handleMidi(const juce::MidiMessage&) noexcept;
    void noteOn(int note, float velocity01) noexcept;
    void noteOff(int note) noexcept;
    void allNotesOff() noexcept;
    void updateVoiceAllocation() noexcept;
    double lfoValue(const Lfo& lfo, int wave) const noexcept;
    static double polyBlep(double t, double dt) noexcept;
    double oscSample(int mode, double& phase, double freq, double sampleDt,
                     double pos, double pdIndex, const float* wavetableBank) const noexcept;
    // Shaper curve, invoked through shaper (juce::dsp::WaveShaper) with the
    // per-sample mirrors shapeDrive/shapeCurve/shapeDrive01 already updated.
    double shapeSample(double x) noexcept;

    std::array<juce::RangedAudioParameter*, paramCount> p {};
    std::array<juce::AudioParameterFloat*, paramCount> flt {};
    std::array<juce::AudioParameterChoice*, paramCount> chc {};
    std::array<juce::AudioParameterBool*, paramCount> bol {};

    float f(Param id) const noexcept { auto* q = flt[id]; return q != nullptr ? q->get() : 0.0f; }
    int c(Param id) const noexcept   { auto* q = chc[id]; return q != nullptr ? q->getIndex() : 0; }
    bool b(Param id) const noexcept  { auto* q = bol[id]; return q != nullptr && q->get(); }

    // Voices & MIDI state
    std::array<Voice, maxVoices> voiceList {};
    std::array<juce::dsp::StateVariableTPTFilter<double>, maxVoices> filters {};
    uint64_t noteAge = 0;
    double pitchBendSemis = 0.0, midiModWheel = 0.0;
    bool sustainDown = false;
    double monoFreq = 261.63;
    int lastMonoNote = -1;
    int monoStackSize = 0;
    std::array<int, 16> monoStack {};

    // Global modulators / processes
    Lfo modA, modC;
    double sampleRate = 44100.0, dt = 1.0 / 44100.0;
    double bpm = 120.0;
    double envFollower = 0.0;
    double avgNote = 60.0;
    double fxPhase = 0.0;
    double chorusLfoPhase = 0.0;

    // Built-in wavetable banks (generated at construction, off the audio
    // thread): [bank type][frame][sample]. JUCE ships no Wavetable class and
    // dsp::Oscillator is a single fixed waveform, so there is no user-file
    // loading; instead each oscillator selects one of these morphing sets.
    std::array<std::array<float, wtFrames * wtSize>, wtBankCount> wavetableBanks {};

    // FX / reverb delay storage
    // Modulated chorus taps use Lagrange3rd interpolation (compile-time
    // DelayLine template argument); fixed delay / comb taps stay Linear.
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Lagrange3rd> fxChorusL, fxChorusR;
    juce::dsp::DelayLine<double> fxDelayL, fxDelayR;
    Schroeder fxReverbL, fxReverbR;    // used when fx_mode = Reverb
    Schroeder mainReverbL, mainReverbR; // always-on REVERB module
    // Shaper tone tilt (StateVariableTPTFilter lowpass, blended with dry).
    juce::dsp::StateVariableTPTFilter<double> toneFilterL, toneFilterR;
    // Shaper curve (explicit user-selected effect, juce::dsp::WaveShaper).
    juce::dsp::WaveShaper<double, std::function<double(double)>> shaper;
    double shapeDrive = 1.0, shapeDrive01 = 0.0;
    int shapeCurve = 0;
    uint32_t shaperSeed = 0x2B992DDFu;

    // Smoothed controls (advanced once per sample in render()).
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothVolume { 1.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smoothDrive { 1.0 };

    std::atomic<bool> prepared { false }; // set in prepareToPlay, cleared on release

    // Lock-free UI transport & telemetry
    std::atomic<float> uiPitch { 0.0f }, uiMod { 0.0f };
    std::atomic<float> shaperLevel { 0.0f }, modAPhase { 0.0f }, modCPhase { 0.0f };
    std::atomic<int> activeVoices { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
