#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <cstdint>
#include <vector>

// Roland RE-201 style model: a tape echo (one record head, three playback heads
// at 1x / 2x / 3x the repeat delay, selected by a 12-position Mode switch) with a
// parallel three-spring style reverb fed from the input.
//
// Parameter IDs and the state XML tag are saved in DAW projects: keep them stable.
class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }

    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 3.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    static constexpr int kMaxChannels = 2;

    // Biquad (transposed direct form II). Coefficients are set off the audio path.
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;

        double process(double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }

        void reset() noexcept { z1 = 0.0; z2 = 0.0; }
        void setLowShelf(double sampleRate, double frequency, double gainDb) noexcept;
        void setHighShelf(double sampleRate, double frequency, double gainDb) noexcept;
        void setBandpass(double sampleRate, double frequency, double q) noexcept;
    };

    struct ChannelState
    {
        std::vector<double> tape;                  // single tape loop shared by the three heads
        int writeIndex = 0;                        // record head position
        double preBassLP = 0.0;                    // transistor preamp state
        double preTrebleLP = 0.0;
        double feedbackLP = 0.0;                   // tape high-frequency loss on each repeat
        Biquad bassShelf;                          // wet echo tone (not dry, not reverb)
        Biquad trebleShelf;
        std::array<std::vector<double>, 3> allpassBuf;   // spring input dispersion
        std::array<int, 3> allpassIndex {};
        std::array<std::vector<double>, 4> fdnBuf;       // spring feedback delay network
        std::array<int, 4> fdnIndex {};
        std::array<double, 4> fdnDamp {};
        std::array<Biquad, 4> springBoing;               // resonant "boing" in each loop
        std::uint32_t dither = 1u;                       // xorshift32 denormal/dither guard
    };

    // Per-block parameter targets. Smoothed towards inside the sample loop.
    struct Targets
    {
        std::array<double, 3> head {};   // per-head gain (0 when the Mode switch disables it)
        double echo = 0.0;               // Echo Volume
        double reverb = 0.0;             // Reverb Volume, zero when the Mode has no reverb
        double delaySamples = 0.0;       // Repeat Rate as the base (head 1) delay
        double intensity = 0.0;          // feedback amount
        double bass = 0.0;               // dB
        double treble = 0.0;             // dB
    };

    Targets readTargets() const;
    void updateTone(const Targets& targets);
    double readTap(const ChannelState& channel, double delaySamples) const noexcept;
    double processSample(ChannelState& channel, double input, double base) noexcept;
    double processSpring(ChannelState& channel, double input) noexcept;

    template <typename FloatType>
    void processBlockImpl(juce::AudioBuffer<FloatType>& buffer);

    juce::AudioParameterChoice* modeParam = nullptr;
    juce::AudioParameterFloat* repeatParam = nullptr;
    juce::AudioParameterFloat* intensityParam = nullptr;
    juce::AudioParameterFloat* echoParam = nullptr;
    juce::AudioParameterFloat* reverbParam = nullptr;
    juce::AudioParameterFloat* bassParam = nullptr;
    juce::AudioParameterFloat* trebleParam = nullptr;

    std::array<ChannelState, kMaxChannels> channels;

    double sampleRate = 44100.0;
    double overallscale = 1.0;
    int tapeLength = 0;
    std::array<int, 3> allpassLength {};
    std::array<int, 4> fdnLength {};
    std::array<double, 4> springGain {};

    double preBassCoef = 0.0;
    double preTrebleCoef = 0.0;
    double dampCoef = 0.0;
    double feedbackCoef = 0.0;
    double gainCoef = 0.0;
    double headCoef = 0.0;
    double ballisticCoef = 0.0;

    double wowInc1 = 0.0, wowInc2 = 0.0, flutterInc = 0.0;
    double wowPhase1 = 0.0, wowPhase2 = 0.0, flutterPhase = 0.0;

    double lastBass = 1.0e9;
    double lastTreble = 1.0e9;

    double delaySmooth = 0.0;
    std::array<double, 3> headGain {};
    double intensitySmooth = 0.0;
    double echoSmooth = 0.0;
    double reverbSmooth = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
