#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <map>

class PluginProcessor : public juce::AudioProcessor
{
public:
    PluginProcessor();

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    bool supportsDoublePrecisionProcessing() const override { return true; }
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;

    // Parameter lookup shared by the editor and the headless tests.
    std::map<juce::String, juce::AudioProcessorParameter*> byId;
    juce::AudioProcessorParameter* param(const char* id) const;

private:
    class Editor;

    // Percussive/sustained envelope with a linear-to-exponential shape blend (F/R).
    struct Env
    {
        enum class Stage { Idle, Attack, Decay, Sustain, Release };
        Stage stage = Stage::Idle;
        float level = 0.0f;
        float sustain = 1.0f;
        float attackRate = 1.0f;
        float decayRate = 1.0f;
        float releaseRate = 1.0f;
        float attackCoef = -1.0f;
        float decayCoef = -1.0f;
        float releaseCoef = -1.0f;
        float shape = 0.0f;

        void setParams(float aMs, float dMs, float s, float rMs, float fr, float timeScale, double sr);
        void noteOn();
        void noteOff();
        float next();
        bool isIdle() const noexcept { return stage == Stage::Idle; }
    };

    struct Voice
    {
        bool active = false;
        int note = 0;
        float velocity = 0.0f;
        int age = 0;
        double p1 = 0.0, p2free = 0.0, p2sync = 0.0, psub = 0.0;
        Env amp, filt;
        float ic1 = 0.0f, ic2 = 0.0f;   // TPT SVF state
        float hpState = 0.0f, hpXPrev = 0.0f;
        float fbHold = 0.0f;
    };

    static constexpr int kVoices = 8;

    template <typename Float>
    void processBlockInternal(juce::AudioBuffer<Float>&, juce::MidiBuffer&);
    void handleMidi(const juce::MidiBuffer&);
    void noteOn(int note, float velocity);
    void noteOff(int note);

    std::array<Voice, kVoices> voices {};
    int voiceAgeCounter = 0;
    juce::uint32 noiseState = 0x13579BDFu;
    juce::uint32 fpdL = 0x23456789u, fpdR = 0x68B1C2D3u;
    double sampleRate = 44100.0;
    juce::int64 clockSamples = 0;
    juce::int64 lastNoteSample = 0;
    float modWheel = 0.0f;
    float lfo1Out = 0.0f, lfo2Out = 0.0f;
    double lfo1Phase = 0.0, lfo2Phase = 0.0;

    // Block-to-block (A/B) smoothed globals; indices are the S enum below.
    enum S : int
    {
        sCut, sHP, sQ, sAmpDb, sPan, sMix1, sMix2, sMix3, sMix4, sMix5, sMixFb,
        sFb, sDriveDb, sAmpMod, sVibrato, sPwm, sFm, sFmDepth, sEnv1Depth,
        sEnv2Amt, sEnv2Hp, sKeyF, sLfo1Rate, sLfo2Rate, sEnvA, sEnvD, sEnvR,
        sEnv2A, sEnv2D, sEnv2R, sNumSmoothers
    };
    struct Smooth
    {
        std::array<float, sNumSmoothers> cur {}, tgt {}, inc {};
        void snap(int i, float v) { cur[static_cast<size_t>(i)] = tgt[static_cast<size_t>(i)] = v; }
        void beginBlock(int n)
        {
            const float d = 1.0f / static_cast<float>(juce::jmax(1, n));
            for (int i = 0; i < sNumSmoothers; ++i)
                inc[static_cast<size_t>(i)] = (tgt[static_cast<size_t>(i)] - cur[static_cast<size_t>(i)]) * d;
        }
        float next(int i)
        {
            auto& c = cur[static_cast<size_t>(i)];
            const float v = c;
            c += inc[static_cast<size_t>(i)];
            return v;
        }
    } smooth;

    void refreshTargets();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
