#pragma once

#include "Prophet5DSP.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <vector>

namespace prophet5::ParamIDs
{
    inline constexpr const char* oscAFreqSemi   = "osc_a_freq";
    inline constexpr const char* oscASaw        = "osc_a_saw";
    inline constexpr const char* oscAPulse      = "osc_a_pulse";
    inline constexpr const char* oscAPW         = "osc_a_pw";
    inline constexpr const char* oscASync       = "osc_a_sync";

    inline constexpr const char* oscBFreqSemi   = "osc_b_freq";
    inline constexpr const char* oscBFineCents  = "osc_b_fine";
    inline constexpr const char* oscBSaw        = "osc_b_saw";
    inline constexpr const char* oscBTri        = "osc_b_tri";
    inline constexpr const char* oscBPulse      = "osc_b_pulse";
    inline constexpr const char* oscBPW         = "osc_b_pw";
    inline constexpr const char* oscBLoFreq     = "osc_b_lo_freq";
    inline constexpr const char* oscBKeyTrack   = "osc_b_key_track";

    inline constexpr const char* mixOscA        = "mix_osc_a";
    inline constexpr const char* mixOscB        = "mix_osc_b";
    inline constexpr const char* mixNoise       = "mix_noise";
    inline constexpr const char* glide          = "glide";

    inline constexpr const char* polyFilEnv     = "polymod_fil_env";
    inline constexpr const char* polyOscB       = "polymod_osc_b";
    inline constexpr const char* polyDestFreqA  = "polymod_dest_freq_a";
    inline constexpr const char* polyDestPWA    = "polymod_dest_pw_a";
    inline constexpr const char* polyDestFilter = "polymod_dest_filter";

    inline constexpr const char* lfoFreq        = "lfo_freq";
    inline constexpr const char* lfoWave        = "lfo_wave";
    inline constexpr const char* lfoAmt         = "lfo_amt";
    inline constexpr const char* lfoDestFreqA   = "lfo_dest_freq_a";
    inline constexpr const char* lfoDestFreqB   = "lfo_dest_freq_b";
    inline constexpr const char* lfoDestPWA     = "lfo_dest_pw_a";
    inline constexpr const char* lfoDestPWB     = "lfo_dest_pw_b";
    inline constexpr const char* lfoDestFilter  = "lfo_dest_filter";

    inline constexpr const char* cutoff         = "vcf_cutoff";
    inline constexpr const char* resonance      = "vcf_resonance";
    inline constexpr const char* filterEnvAmt   = "vcf_env_amt";
    inline constexpr const char* filterKeyTrack = "vcf_key_track";
    inline constexpr const char* filAttack      = "vcf_attack";
    inline constexpr const char* filDecay       = "vcf_decay";
    inline constexpr const char* filSustain     = "vcf_sustain";
    inline constexpr const char* filRelease     = "vcf_release";

    inline constexpr const char* ampAttack      = "vca_attack";
    inline constexpr const char* ampDecay       = "vca_decay";
    inline constexpr const char* ampSustain     = "vca_sustain";
    inline constexpr const char* ampRelease     = "vca_release";
    inline constexpr const char* velocitySens   = "vel_sens";

    inline constexpr const char* unison         = "unison";
    inline constexpr const char* unisonDetune   = "unison_detune";
    inline constexpr const char* vintageDrift   = "vintage_drift";
    inline constexpr const char* masterTune     = "master_tune";
    inline constexpr const char* masterVolume   = "master_volume";
} // namespace prophet5::ParamIDs

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override;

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

    // The custom editor has a 12-pad bank, separate from the host's single
    // Default program. Keep the old currentProgram state property for saved
    // projects while exposing that bank only through these editor-facing methods.
    int getFactoryPresetCount() const noexcept;
    int getFactoryPresetIndex() const noexcept;
    void setFactoryPreset(int index);
    const juce::String getFactoryPresetName(int index) const;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    const prophet5::Prophet5Engine& getEngine() const noexcept { return engine; }
    juce::MidiKeyboardState& getKeyboardState() noexcept { return keyboardState; }

    // Lock-free UI-keyboard -> audio thread note queue and host MIDI note mask.
    void pushUiNote(int midiNote, bool isNoteOn, float velocity) noexcept;
    uint64_t getActiveNoteMaskLo() const noexcept { return activeNoteMaskLo.load(std::memory_order_relaxed); }
    uint64_t getActiveNoteMaskHi() const noexcept { return activeNoteMaskHi.load(std::memory_order_relaxed); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    prophet5::SynthParams readSynthParams() const noexcept;

    template <typename SampleType>
    void processBlockInternal(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);

    void setHostNoteBit(int midiNote, bool down) noexcept;

    struct UiNoteEvent
    {
        uint8_t note = 0;
        uint8_t velocity = 0;
        uint8_t isNoteOn = 0;
    };

    struct FactoryPreset
    {
        const char* name;
        prophet5::SynthParams params;
    };
    static const std::array<FactoryPreset, 12>& getFactoryPresets();
    void applyParamsToAPVTS(const prophet5::SynthParams& p);

    juce::AudioProcessorValueTreeState apvts;
    prophet5::Prophet5Engine engine;
    juce::MidiKeyboardState keyboardState;
    std::atomic<int> currentProgramIndex { 11 }; // Matches APVTS defaults ("Init Raw Saw")
    std::atomic<uint32_t> presetEpoch { 0 };     // Odd while writing a preset/state; guards torn reads
    prophet5::SynthParams lastParams {}; // Audio-thread-only snapshot avoiding torn preset loads
    uint32_t fpdL = 0x783AD71Bu, fpdR = 0xB67026D3u;

    static constexpr int kUiNoteFifoSize = 64;
    juce::AbstractFifo uiNoteFifo { kUiNoteFifoSize };
    std::array<UiNoteEvent, kUiNoteFifoSize> uiNoteRing {};
    std::atomic<uint64_t> activeNoteMaskLo { 0 };
    std::atomic<uint64_t> activeNoteMaskHi { 0 };

    // Cached atomic parameter pointers for zero-lookup audio-thread access
    struct RawParams
    {
        std::atomic<float>* oscAFreqSemi = nullptr;
        std::atomic<float>* oscASaw = nullptr;
        std::atomic<float>* oscAPulse = nullptr;
        std::atomic<float>* oscAPW = nullptr;
        std::atomic<float>* oscASync = nullptr;

        std::atomic<float>* oscBFreqSemi = nullptr;
        std::atomic<float>* oscBFineCents = nullptr;
        std::atomic<float>* oscBSaw = nullptr;
        std::atomic<float>* oscBTri = nullptr;
        std::atomic<float>* oscBPulse = nullptr;
        std::atomic<float>* oscBPW = nullptr;
        std::atomic<float>* oscBLoFreq = nullptr;
        std::atomic<float>* oscBKeyTrack = nullptr;

        std::atomic<float>* mixOscA = nullptr;
        std::atomic<float>* mixOscB = nullptr;
        std::atomic<float>* mixNoise = nullptr;
        std::atomic<float>* glide = nullptr;

        std::atomic<float>* polyFilEnv = nullptr;
        std::atomic<float>* polyOscB = nullptr;
        std::atomic<float>* polyDestFreqA = nullptr;
        std::atomic<float>* polyDestPWA = nullptr;
        std::atomic<float>* polyDestFilter = nullptr;

        std::atomic<float>* lfoFreq = nullptr;
        std::atomic<float>* lfoWave = nullptr;
        std::atomic<float>* lfoAmt = nullptr;
        std::atomic<float>* lfoDestFreqA = nullptr;
        std::atomic<float>* lfoDestFreqB = nullptr;
        std::atomic<float>* lfoDestPWA = nullptr;
        std::atomic<float>* lfoDestPWB = nullptr;
        std::atomic<float>* lfoDestFilter = nullptr;

        std::atomic<float>* cutoff = nullptr;
        std::atomic<float>* resonance = nullptr;
        std::atomic<float>* filterEnvAmt = nullptr;
        std::atomic<float>* filterKeyTrack = nullptr;
        std::atomic<float>* filAttack = nullptr;
        std::atomic<float>* filDecay = nullptr;
        std::atomic<float>* filSustain = nullptr;
        std::atomic<float>* filRelease = nullptr;

        std::atomic<float>* ampAttack = nullptr;
        std::atomic<float>* ampDecay = nullptr;
        std::atomic<float>* ampSustain = nullptr;
        std::atomic<float>* ampRelease = nullptr;
        std::atomic<float>* velocitySens = nullptr;

        std::atomic<float>* unison = nullptr;
        std::atomic<float>* unisonDetune = nullptr;
        std::atomic<float>* vintageDrift = nullptr;
        std::atomic<float>* masterTune = nullptr;
        std::atomic<float>* masterVolume = nullptr;
    } raw;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
