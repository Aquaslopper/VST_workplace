#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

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

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    static constexpr int numModes = 16;
    static constexpr int maxChannels = 2;

    using Smoothed = juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear>;
    using SvfFilter = juce::dsp::StateVariableTPTFilter<double>;
    using BridgeDelay = juce::dsp::DelayLine<double, juce::dsp::DelayLineInterpolationTypes::Linear>;

    void resetDspState() noexcept;
    void updateParameterTargets() noexcept;
    void refreshModeCoefficients(double lfoCents) noexcept;

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& buffer) noexcept;

    // Resonator
    juce::AudioParameterChoice* bodyParam = nullptr;
    juce::AudioParameterFloat* pitchParam = nullptr;
    juce::AudioParameterFloat* structureParam = nullptr;
    juce::AudioParameterFloat* positionParam = nullptr;

    // Damping
    juce::AudioParameterFloat* decayParam = nullptr;
    juce::AudioParameterFloat* dampingParam = nullptr;
    juce::AudioParameterFloat* brightnessParam = nullptr;
    juce::AudioParameterFloat* lowCutParam = nullptr;

    // Exciter
    juce::AudioParameterFloat* driveParam = nullptr;
    juce::AudioParameterFloat* malletParam = nullptr;
    juce::AudioParameterFloat* sympathyParam = nullptr;
    juce::AudioParameterBool* strikeParam = nullptr;

    // Stereo
    juce::AudioParameterFloat* detuneParam = nullptr;
    juce::AudioParameterFloat* modRateParam = nullptr;
    juce::AudioParameterFloat* modDepthParam = nullptr;
    juce::AudioParameterFloat* widthParam = nullptr;

    // Output
    juce::AudioParameterFloat* dryParam = nullptr;
    juce::AudioParameterFloat* wetParam = nullptr;
    juce::AudioParameterFloat* outputParam = nullptr;

    // Continuous parameter smoothers (double recursive state, advanced once per sample)
    Smoothed pitchSmooth;
    Smoothed structureSmooth;
    Smoothed positionSmooth;
    Smoothed decaySmooth;
    Smoothed dampingSmooth;
    Smoothed brightnessSmooth;
    Smoothed lowCutSmooth;
    Smoothed driveGainSmooth;
    Smoothed malletSmooth;
    Smoothed sympathySmooth;
    Smoothed detuneSmooth;
    Smoothed modRateSmooth;
    Smoothed modDepthSmooth;
    Smoothed widthSmooth;
    Smoothed drySmooth;
    Smoothed wetSmooth;
    Smoothed outputGainSmooth;

    // Pre-allocated native JUCE DSP processors
    SvfFilter exciterLowCut;
    SvfFilter exciterHighCut;
    BridgeDelay bridgeDelay;

    // Per-channel recursive double state (modal phasors, DC blockers, bridge damping)
    std::array<std::array<double, numModes>, maxChannels> modeRe {};
    std::array<std::array<double, numModes>, maxChannels> modeIm {};
    std::array<std::array<double, numModes>, maxChannels> modeCos {};
    std::array<std::array<double, numModes>, maxChannels> modeSin {};
    std::array<std::array<double, numModes>, maxChannels> modeInGain {};
    std::array<std::array<double, numModes>, maxChannels> modeMalletGain {};
    std::array<std::array<bool, numModes>, maxChannels> modeActive {};

    std::array<double, maxChannels> inDcPrevX {};
    std::array<double, maxChannels> inDcPrevY {};
    std::array<double, maxChannels> bridgeDcPrevX {};
    std::array<double, maxChannels> bridgeDcPrevY {};
    std::array<double, maxChannels> bridgeLpState {};
    std::array<double, maxChannels> bridgeTapSamples { 604.0, 763.0 };

    // Transient detector & raised-cosine mallet state (block-boundary persistent)
    double envFast = 0.0;
    double envSlow = 0.0;
    double envFastCoeff = 0.0;
    double envSlowCoeff = 0.0;
    double dcCoeff = 0.9978;
    double bridgeLpCoeff = 0.30;
    double malletPhase = 0.0;
    double malletPhaseInc = 0.0;
    double malletAmp = 0.0;
    int malletRemaining = 0;
    int malletCooldown = 0;
    bool prevStrikeState = false;

    // Slow thermal drift LFO & control tick counter (survives block boundaries for Bar B1)
    double lfoPhase = 0.0;
    int controlTick = 0;
    int currentBody = 0;

    double currentSampleRate = 44100.0;
    bool prepared = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
