#pragma once

// The harness compiles this plugin with a stub juce_audio_processors header and
// only defines JucePlugin_Name, so the JucePlugin_WantsMidiInput fallback is
// not available there. In real builds CMake supplies CRIMSONDEMON_WANTS_MIDI_INPUT;
// CRIMSONDEMON_IS_MIDI_INSTRUMENT is this plugin's own declaration.
#ifndef CRIMSONDEMON_IS_MIDI_INSTRUMENT
#define CRIMSONDEMON_IS_MIDI_INSTRUMENT 1
#endif

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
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

    // Lock-free readouts for the editor. Written on the audio thread only.
    static constexpr int scopeCapacity = 256;
    uint32_t getActiveVoiceMask() const noexcept { return activeVoiceMask.load(std::memory_order_relaxed); }
    // The raw write cursor, already wrapped into the ring (in [0, scopeCapacity)).
    int getScopeHead() const noexcept
    {
        return scopeHead.load(std::memory_order_relaxed) & (scopeCapacity - 1);
    }
    float getScopeSample(int index) const noexcept
    {
        return scopeBuffer[static_cast<size_t>(index)].load(std::memory_order_relaxed);
    }

private:
    static constexpr int maxVoices = 8;
    static constexpr double kSmoothTime = 0.020;   // 20 ms parameter ramp [DESIGN]
    static constexpr double kWaveFadeTime = 0.010; // 10 ms waveform crossfade [DESIGN]

    struct Smoother
    {
        double cur = 0.0;
        void reset(double value) { cur = value; }
        double next(double target, double coef) noexcept
        {
            cur += (target - cur) * coef;
            return cur;
        }
    };

    struct Voice
    {
        enum class Stage { idle, attack, decay, sustain, release };

        bool active = false;
        int note = 60;
        uint64_t noteAge = 0;
        double velocity = 1.0;
        double noteFreq = 261.63;
        double freq = 261.63;
        double keyFreq = -1.0;
        double keyTrk = 0.0;
        double keyFactor = 1.0;
        double phase1 = 0.0;
        double phase2 = 0.0;
        double noise1 = 0.0;
        double noise2 = 0.0;
        uint32_t rng1 = 0x1234567u;
        uint32_t rng2 = 0x7654321u;
        int wave1 = 0;
        int wave2 = 0;
        int wave1Prev = 0;
        int wave2Prev = 0;
        double wave1Fade = 1.0;
        double wave2Fade = 1.0;
        double panL = 0.7071;
        double panR = 0.7071;
        bool sustained = false;
        Stage stage = Stage::idle;
        double env = 0.0;
        double releaseStart = 0.0;
        double releaseDb = 0.0;
        juce::dsp::StateVariableTPTFilter<double> filter;

        void reset();
    };

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages);

    void handleMidi(const juce::MidiMessage& message);
    void startVoice(int noteNumber, float velocity);
    void releaseVoice(int noteNumber);
    void resetVoices();
    void resetSmoothersFromParams();
    void drainMidi(const juce::MidiBuffer& midiMessages);

    static double waveSample(int wave, double phase, double dt, double& noiseState,
                             uint32_t& rng, double noiseCoef) noexcept;

    // Parameters
    juce::AudioParameterChoice* osc1WaveParam = nullptr;
    juce::AudioParameterChoice* osc2WaveParam = nullptr;
    juce::AudioParameterFloat* osc1SemiParam = nullptr;
    juce::AudioParameterFloat* osc1LevelParam = nullptr;
    juce::AudioParameterFloat* osc2SemiParam = nullptr;
    juce::AudioParameterFloat* osc2FineParam = nullptr;
    juce::AudioParameterFloat* osc2LevelParam = nullptr;
    juce::AudioParameterFloat* detonateParam = nullptr;
    juce::AudioParameterFloat* cutoffParam = nullptr;
    juce::AudioParameterFloat* resoParam = nullptr;
    juce::AudioParameterFloat* keyTrkParam = nullptr;
    juce::AudioParameterFloat* fltEnvParam = nullptr;
    juce::AudioParameterFloat* choRateParam = nullptr;
    juce::AudioParameterFloat* choDepthParam = nullptr;
    juce::AudioParameterFloat* choMixParam = nullptr;
    juce::AudioParameterFloat* attackParam = nullptr;
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* sustainParam = nullptr;
    juce::AudioParameterFloat* releaseParam = nullptr;
    juce::AudioParameterFloat* glideParam = nullptr;
    juce::AudioParameterFloat* volumeParam = nullptr;

    // Smoothers (audio-thread state, double)
    Smoother osc1RatioS;
    Smoother osc2RatioS;
    Smoother osc1LevelS;
    Smoother osc2LevelS;
    Smoother detonateS;
    Smoother cutoffS;
    Smoother resoS;
    Smoother keyTrkS;
    Smoother fltEnvS;
    Smoother choRateS;
    Smoother choDepthS;
    Smoother choMixS;
    Smoother attackS;
    Smoother decayS;
    Smoother sustainS;
    Smoother releaseS;
    Smoother glideS;
    Smoother volumeS;

    std::array<Voice, maxVoices> voices {};
    uint64_t voiceCounter = 0;
    bool sustainPedal = false;
    double pitchBendSemis = 0.0;
    double lastFreq = 0.0;
    double currentSampleRate = 44100.0;
    bool dspPrepared = false;

    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> chorusL;
    juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear> chorusR;
    double chorusPhase = 0.0;

    std::array<std::atomic<float>, scopeCapacity> scopeBuffer {};
    std::atomic<int> scopeHead { 0 };
    std::atomic<uint32_t> activeVoiceMask { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
