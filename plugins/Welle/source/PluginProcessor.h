#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cstdint>

namespace welle
{

inline constexpr int kNumVoices = 8;
inline constexpr int kScopeSize = 128;

// Waveform indices shared by OSC 1 / OSC 2 choice parameters.
inline constexpr int kWaveSine = 0;
inline constexpr int kWaveTriangle = 1;
inline constexpr int kWaveSaw = 2;
inline constexpr int kWavePulse = 3;
inline constexpr int kWaveSquare = 4;
inline constexpr int kWaveNoise = 5;

// Modulation destination indices (shared shape for LFO and mod wheel).
inline constexpr int kLfoDestFilter = 0;
inline constexpr int kLfoDestPitch = 1;
inline constexpr int kLfoDestPan = 2;
inline constexpr int kLfoDestTremolo = 3;
inline constexpr int kDestPwm = 4;

// Mod-wheel destination indices (None means the wheel augments the LFO).
inline constexpr int kModDestNone = 0;
inline constexpr int kModDestFilter = 1;
inline constexpr int kModDestPitch = 2;
inline constexpr int kModDestPan = 3;
inline constexpr int kModDestTremolo = 4;
inline constexpr int kModDestPwm = 5;

// Arpeggiator mode indices.
inline constexpr int kArpUp = 0;
inline constexpr int kArpDown = 1;
inline constexpr int kArpUpDown = 2;
inline constexpr int kArpRandom = 3;

// Actual (un-normalised) parameter values. Defaults here are the single
// source of truth for the init patch; the processor mirrors them into its
// JUCE parameters and sanitiseSoundParams() clamps every field to range.
struct SoundParams
{
    int osc1Wave = kWaveSaw;
    float osc1Oct = 0.0f;
    float osc1Detune = 0.0f;
    float osc1Pw = 0.5f;
    float osc1Level = 0.85f;

    int osc2Wave = kWaveSaw;
    float osc2Semi = 0.0f;
    float osc2Fine = 6.0f;
    float osc2Pw = 0.5f;
    float osc2Level = 0.60f;
    bool osc2Sync = false;  // OSC 2 phase resets when OSC 1 wraps (J8X pattern)
    float crossMod = 0.0f;  // 0..1 exponential FM from OSC 2 into OSC 1

    float subLevel = 0.25f;
    float noiseLevel = 0.0f;

    float cutoffHz = 2800.0f;
    float resonanceQ = 0.9f;
    float drive = 0.15f;
    float keyTrack = 0.4f;
    float filterEnvAmt = 0.35f;
    int filterSlope = 1; // 0 = 12 dB/oct, 1 = 24 dB/oct
    float pwEnvAmt = 0.0f; // filter envelope -> pulse width, -1..+1

    float ampAttack = 0.004f;
    float ampDecay = 0.35f;
    float ampSustain = 0.75f;
    float ampRelease = 0.45f;

    float filAttack = 0.008f;
    float filDecay = 0.4f;
    float filSustain = 0.3f;
    float filRelease = 0.6f;

    float lfoRateHz = 3.5f;
    int lfoWave = 0; // 0 sine, 1 triangle, 2 saw, 3 square
    float lfoAmt = 0.0f;
    int lfoDest = kLfoDestFilter;
    float modAmt = 0.5f;
    int modDest = kModDestNone;
    float aftertouchAmt = 0.5f;

    float glideSec = 0.0f;
    float velSens = 0.7f;
    float bendRangeSt = 2.0f;
    float transposeSt = 0.0f;
    float tuneCents = 0.0f;

    int unison = 1; // 1, 2 or 3 voices
    float unisonDetuneCents = 12.0f;
    float spread = 0.5f;

    float volume = 0.8f; // linear gain 0..1.25
    float chorus = 0.0f;
    float reverb = 0.18f;
    float reverbTimeSec = 1.8f; // RT60
    float width = 1.0f; // stereo width scaling, 0 = mono, 2 = wide

    bool arpOn = false;
    float arpRateHz = 8.0f;
    int arpRange = 2; // octaves, 1..4
    int arpMode = kArpUp;
};

} // namespace welle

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
    double getTailLengthSeconds() const override { return 18.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgramIndex; }
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    int getFactoryPresetCount() const noexcept;
    int getFactoryPresetIndex() const noexcept { return currentProgramIndex; }
    void setFactoryPreset(int index);
    const juce::String getFactoryPresetName(int index) const;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // GUI mini-keyboard entry points: bounded lock-free SPSC queue, the
    // audio thread never touches MidiKeyboardState under a lock.
    void queueKeyboardNoteOn(int note, float velocity) noexcept;
    void queueKeyboardNoteOff(int note) noexcept;

    void copyOscilloscope(std::array<float, welle::kScopeSize>& dest) const noexcept;
    uint32_t getVoiceMask() const noexcept { return voiceMask.load(std::memory_order_relaxed); }
    void getOutputPeaks(float& peakL, float& peakR) const noexcept
    {
        peakL = peakLBlock.load(std::memory_order_relaxed);
        peakR = peakRBlock.load(std::memory_order_relaxed);
    }

private:
    static constexpr int maxVoices = welle::kNumVoices;
    using LinearDelay = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>;
    using TptFilter = juce::dsp::StateVariableTPTFilter<double>;

    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };

    struct Env
    {
        EnvStage stage = EnvStage::Idle;
        double level = 0.0;
        void reset() noexcept { stage = EnvStage::Idle; level = 0.0; }
        void noteOn() noexcept { stage = EnvStage::Attack; }
        void noteOff() noexcept { if (stage != EnvStage::Idle) stage = EnvStage::Release; }
        double process(double dt, double aSec, double dSec, double sLevel, double rSec) noexcept;
        bool isIdle() const noexcept { return stage == EnvStage::Idle; }
        bool isRelease() const noexcept { return stage == EnvStage::Release; }
    };

    struct Voice
    {
        bool active = false;
        bool held = false;
        bool sustained = false;
        int note = -1;
        double velocity = 1.0;
        uint64_t age = 0;

        double glideSemi = 60.0; // log-domain pitch state (note + transpose)
        double phase1 = 0.0;
        double phase1a = 0.0;
        double phase1b = 0.0;
        double phase2 = 0.0;
        double phaseSub = 0.0;

        int osc1Wave = welle::kWaveSaw;
        int osc1PrevWave = welle::kWaveSaw;
        double osc1Blend = 1.0; // 0..1 crossfade progress after a waveform switch
        int osc2Wave = welle::kWaveSaw;
        int osc2PrevWave = welle::kWaveSaw;
        double osc2Blend = 1.0;

        double hpState = 0.0; // 5 Hz AC-coupling state before the drive saturator
        TptFilter stage1;
        TptFilter stage2;
        uint32_t noiseSeed = 0x9e3779b9u;
        double prevOsc2 = 0.0; // previous OSC 2 sample (cross-mod / sync ordering)
        double syncSlavePhase = -1.0; // fractional hard-sync slave phase owed to the next substep (<0 = none)
        double pressureTarget = 0.0;
        double pressureSmooth = 0.0;

        // 63-tap FIR half-band decimator (2x voice core -> host rate).
        // Coefficients are computed once in prepareToPlay; history is zeroed
        // on reset. Plain ring buffer + convolution: no allocation or JUCE
        // FIR dependency in the audio path.
        struct HalfbandDecimator
        {
            static constexpr int kTaps = 63;
            std::array<double, kTaps> coeffs {};
            std::array<double, kTaps> history {};
            int writeIndex = 0;

            void reset() noexcept
            {
                history.fill(0.0);
                writeIndex = 0;
            }

            double push(double x) noexcept
            {
                history[static_cast<size_t>(writeIndex)] = x;
                writeIndex = (writeIndex + 1) % kTaps;
                double sum = 0.0;
                for (int k = 0; k < kTaps; ++k)
                {
                    int idx = writeIndex - 1 - k;
                    idx %= kTaps;
                    if (idx < 0)
                        idx += kTaps;
                    sum += coeffs[static_cast<size_t>(k)] * history[static_cast<size_t>(idx)];
                }
                return sum;
            }
        };
        HalfbandDecimator decimator;

        Env ampEnv;
        Env filEnv;

        void hardReset() noexcept
        {
            active = held = sustained = false;
            note = -1;
            velocity = 1.0;
            phase1 = phase1a = phase1b = phase2 = phaseSub = 0.0;
            osc1Wave = osc1PrevWave = welle::kWaveSaw;
            osc2Wave = osc2PrevWave = welle::kWaveSaw;
            osc1Blend = osc2Blend = 1.0;
            hpState = 0.0;
            stage1.reset();
            stage2.reset();
            prevOsc2 = 0.0;
            syncSlavePhase = -1.0;
            pressureTarget = 0.0;
            pressureSmooth = 0.0;
            decimator.reset();
            ampEnv.reset();
            filEnv.reset();
        }
    };

    enum Param
    {
        osc1Wave, osc1Oct, osc1Detune, osc1Pw, osc1Level,
        osc2Wave, osc2Semi, osc2Fine, osc2Pw, osc2Level,
        subLevel, noiseLevel,
        cutoff, resonance, drive, keyTrack, filterEnvAmt,
        ampAttack, ampDecay, ampSustain, ampRelease,
        filAttack, filDecay, filSustain, filRelease,
        lfoRate, lfoWave, lfoAmt, lfoDest, modAmt,
        glide, velSens, bendRange, transpose, tune,
        unison, unisonDetune, spread,
        volume, chorus, reverb, reverbTime,
        filterSlope, osc2Sync, crossMod, pwEnvAmt, modDest, aftertouchAmt, width,
        arpOn, arpRate, arpRange, arpMode,
        paramCount
    };

    std::array<juce::AudioParameterFloat*, paramCount> fltParams {};
    std::array<juce::AudioParameterChoice*, paramCount> chcParams {};

    struct KeyboardEvent
    {
        int note = 0;
        float velocity = 0.0f;
        bool isNoteOn = false;
    };
    static constexpr uint32_t keyboardQueueSize = 256;
    static constexpr uint32_t keyboardQueueMask = keyboardQueueSize - 1;
    static_assert(std::atomic<uint32_t>::is_always_lock_free,
                  "The GUI keyboard queue requires lock-free 32-bit atomics");
    std::array<KeyboardEvent, keyboardQueueSize> keyboardQueue {};
    std::atomic<uint32_t> keyboardWrite { 0 };
    std::atomic<uint32_t> keyboardRead { 0 };
    std::atomic<bool> keyboardOverflow { false };

    std::array<Voice, maxVoices> voices {};
    uint64_t noteAge = 0;
    double pitchBend = 0.0;   // target, -1..+1
    double modWheel = 0.0;    // target, 0..1
    double pressure = 0.0;    // channel-pressure target, 0..1
    double bendSmooth = 0.0;  // smoothed controller states (zipper suppression)
    double wheelSmooth = 0.0;
    double pressureSmooth = 0.0;
    double controllerCoeff = 0.0;
    // Active-voice-count power normalisation (documented gain staging, not
    // a limiter: the gain depends only on how many voices are sounding,
    // never on signal level). Smoothed over ~3 ms so adding a voice to a
    // sustained chord does not step the level.
    double voiceSumGain = 1.0;
    double voiceGainCoeff = 0.01;
    bool sustainDown = false;
    double lfoPhase = 0.0;

    // Arpeggiator state (sorted held-note stack, J8X pattern).
    static constexpr int maxArpHeld = 16;
    std::array<int, maxArpHeld> arpHeld {};
    std::array<double, maxArpHeld> arpVelocities {};
    int arpHeldSize = 0;
    int arpCurrentNote = -1;
    double arpPhase = 0.0;
    int arpStep = 0;
    int arpDir = 1;
    bool arpEnabled = false;
    uint32_t arpSeed = 0x51a7c3d9u;

    LinearDelay chorusDelay;
    int chorusMaxSamples = 0;
    double chorusPhase = 0.0;
    double chorusDampL = 0.0;
    double chorusDampR = 0.0;
    // In-loop DC-blocker states (DSP_RULES rule 1/3 order: read tap, HP the
    // circulating signal, damp, soft-clip the feedback product, write).
    double chorusLoopHpL = 0.0;
    double chorusLoopHpR = 0.0;

    // Stereo eight-comb reverb network plus two series allpass diffusers
    // per channel (Freeverb topology). Feedback writes follow DSP_RULES
    // rule 2: only the feedback product is soft-clipped, input is summed dry.
    static constexpr int kNumReverbCombs = 8;
    std::array<std::array<LinearDelay, kNumReverbCombs>, 2> reverbLines;
    std::array<std::array<int, kNumReverbCombs>, 2> reverbLineLengths {};
    std::array<std::array<double, kNumReverbCombs>, 2> reverbDampState {};
    std::array<std::array<double, kNumReverbCombs>, 2> reverbLoopHpState {};
    std::array<std::array<LinearDelay, 2>, 2> reverbAllpassLines;
    std::array<std::array<int, 2>, 2> reverbAllpassLengths {};

    double dcStateL = 0.0;
    double dcStateR = 0.0;
    double dcCoeff = 0.0;  // 10 Hz one-pole HP coefficient for the master DC blockers
    double acCoeff = 0.0;  // 5 Hz (host rate) per-voice AC coupling
    double acCoeffOs = 0.0; // 5 Hz at the 2x voice-core rate
    double loopHpCoeff = 0.0; // 15 Hz in-loop DC blockers (chorus + combs)

    // Oscilloscope ring written by the audio thread, read by the editor.
    mutable std::array<std::atomic<float>, welle::kScopeSize> scopeRing {};
    mutable std::atomic<uint32_t> scopeWriteIndex { 0 };
    uint32_t scopeDecim = 0;
    mutable std::atomic<uint32_t> voiceMask { 0 };
    mutable std::atomic<float> peakLBlock { 0.0f };
    mutable std::atomic<float> peakRBlock { 0.0f };

    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smCutoff { 2800.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smReso { 0.9 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smMaster { 0.8 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smChorus { 0.0 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smReverb { 0.18 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smReverbTime { 1.8 };
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear> smWidth { 1.0 };

    bool dspPrepared = false;
    double currentSampleRate = 44100.0;
    double dt = 1.0 / 44100.0;
    // Fixed noise seeds for the TPDF output dither (never reseeded).
    uint32_t fpdL = 0x783ad71bu;
    uint32_t fpdR = 0xb67026d3u;

    std::atomic<bool> pendingDspReset { false };
    int currentProgramIndex = 0;

    bool popKeyboardEvent(KeyboardEvent& event) noexcept;

    static double sanitizeValue(double x, double lo, double hi, double fallback) noexcept;
    static int sanitizeChoice(int x, int maxIndex) noexcept;
    static welle::SoundParams sanitizeSoundParams(const welle::SoundParams& in) noexcept;
    welle::SoundParams readSoundParams() const noexcept;
    void applySoundParams(const welle::SoundParams& p);

    struct FactoryPreset
    {
        const char* name;
        welle::SoundParams params;
    };
    static const std::array<FactoryPreset, 12>& getFactoryPresets();

    void resetEngineState() noexcept;
    struct VoiceMod
    {
        double lfoOut = 0.0;
        double lfoDepth = 0.0;  // LFO amount incl. wheel share when modDest is None
        double wheelDepth = 0.0; // wheel share routed to modDest (0 when None)
        double bendSemi = 0.0;  // smoothed pitch bend in semitones
    };

    void handleMidi(const juce::MidiMessage& msg, const welle::SoundParams& p) noexcept;
    void triggerNoteOn(int note, double velocity, const welle::SoundParams& p) noexcept;
    void triggerNoteOff(int note) noexcept;
    void allNotesOff() noexcept;
    void arpNoteOn(int note, double velocity) noexcept;
    void arpNoteOff(int note) noexcept;
    void runArpeggiator(const welle::SoundParams& p) noexcept;
    void syncArpMode(const welle::SoundParams& p) noexcept;
    void renderVoice(Voice& v, const welle::SoundParams& p, const VoiceMod& mod,
                     double cutoffSm, double resoSm, double& outL, double& outR) noexcept;
    void renderSample(const welle::SoundParams& p, double& outL, double& outR) noexcept;

    float readFlt(Param p) const noexcept;
    int readChc(Param p) const noexcept;

    template <typename T>
    void processBlockInternal(juce::AudioBuffer<T>& buffer, juce::MidiBuffer& midiMessages);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
