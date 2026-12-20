#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

class GrainCurrentProcessor final : public juce::AudioProcessor
{
public:
    static constexpr int table = 0, index = 1, motion = 2, shift = 3, tune = 4, level = 5, attack = 6, decay = 7, sustain = 8, release = 9, grainCount = 10;
    static constexpr int curve = 0, rate = 1, target = 2, first = 3, second = 4, third = 5, clock = 6, run = 7, modCount = 8;
    static constexpr int mode = 0, cutoff = 1, resonance = 2, filterCount = 3;
    static constexpr int oscA = 0, oscB = grainCount, modA = 2 * grainCount, modB = modA + modCount,
                   filterA = modB + modCount, filterB = filterA + filterCount,
                   drive = filterB + filterCount, route = drive + 1, shapeMode = route + 1, width = shapeMode + 1, output = width + 1,
                   envAttack = output + 1, envDecay = envAttack + 1, envSustain = envDecay + 1,
                   envRelease = envSustain + 1, envAmount = envRelease + 1, polyphony = envAmount + 1, crossDepth = polyphony + 1, wheelDepth = crossDepth + 1,
                   count = wheelDepth + 1;
    static constexpr int maxVoices = 16, defaultVoices = 6;
    GrainCurrentProcessor();
    juce::RangedAudioParameter& parameter(int i) { return *parameters[static_cast<size_t>(i)]; }
    void audition(int note, float velocity);
    int getActiveVoices() const { return activeVoiceMeter.load(std::memory_order_relaxed); }
    float getPeak() const { return peak.load(std::memory_order_relaxed); }
    const juce::String getName() const override { return "Grain Current"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    bool supportsDoublePrecisionProcessing() const override { return true; }
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override { render(b, m); }
    void processBlock(juce::AudioBuffer<double>& b, juce::MidiBuffer& m) override { render(b, m); }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

private:
    struct GrainBank
    {
        static constexpr int cycles = 24, length = 256, bands = 6, types = 4, shifts = 9;
        using Cycle = std::array<float, length + 1>;
        std::array<std::array<std::array<std::array<Cycle, cycles>, bands>, shifts>, types> data {};
        GrainBank();
        double read(int type, double position, double phase, double shift, double hz, double sampleRate) const noexcept;
    } bank;
    using Values = std::array<double, count>;
    struct Voice
    {
        std::array<juce::ADSR, 3> env;
        std::array<juce::dsp::StateVariableTPTFilter<double>, 2> filters;
        std::array<juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>, 2> comb;
        std::array<int, 2> combWritten {};
        std::array<double, 2> filterHz {}, filterPhase {};
        std::array<double, 2> phase {}, scan {}, lfo {};
        int note = -1, channel = 0;
        bool held = false, preview = false;
        double frequency = 0, velocity = 0;
        uint64_t age = 0;
    };
    std::array<Voice, maxVoices> voices;
    std::array<juce::RangedAudioParameter*, count> parameters {};
    std::array<juce::AudioParameterFloat*, count> floats {};
    std::array<juce::AudioParameterChoice*, count> choices {};
    std::array<juce::SmoothedValue<double>, count> smooth;
    std::array<juce::SmoothedValue<double>, 16> bend, wheel;
    std::array<bool, 16> sustainPedal {};
    juce::AbstractFifo auditionFifo {256};
    std::array<std::array<uint8_t, 3>, 256> auditionEvents {};
    std::atomic<bool> auditionPanic { false };
    std::atomic<float> peak { 0 };
    std::atomic<int> activeVoiceMeter { 0 };
    int voiceLimit = defaultVoices;
    int activeVoices = 0;
    Voice* chooseVoice(bool allowIdle);
    void retireVoice(Voice&);
    double sampleRate = 44100;
    uint64_t age = 0;
    int controlTick = 0;
    Values values {};
    void midi(const uint8_t*, int, bool preview = false);
    void updateVoice(Voice&);
    double value(size_t i) const;
    template <typename Float> void render(juce::AudioBuffer<Float>&, const juce::MidiBuffer&);
};
