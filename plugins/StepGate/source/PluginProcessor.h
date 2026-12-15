#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    void prepareToPlay(double, int) override;
    void releaseResources() override { reset(); }
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return maxDelaySeconds; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

private:
    static constexpr size_t steps = 16;
    static constexpr double maxDelaySeconds = 10.0;
    std::array<juce::AudioParameterBool*, steps> enabled {};
    std::array<juce::AudioParameterFloat*, steps> cutoff {};
    juce::AudioParameterFloat* delay = nullptr;
    juce::AudioParameterChoice* delayTact = nullptr;
    juce::AudioParameterChoice* rate = nullptr;
    juce::AudioParameterFloat *attack = nullptr, *release = nullptr, *intensity = nullptr;
    juce::AudioParameterBool* invert = nullptr;
    std::atomic<int> runningStep { -1 };
    double currentSampleRate = 44100.0, dt = 1.0 / 44100.0;
    double attackSpeed = 0.0, releaseSpeed = 0.0, depth = 0.0;
    std::array<double, 2> gate {}, pole {}, low {};
    std::array<double, 2> latchedTarget {}, latchedPole {}, prevFiltered {}, prevDiff {};
    std::array<int, 2> gateWait {}, poleWait {};
    int maxZeroCrossWait = 1102;
    juce::AudioBuffer<double> delayBuffer;
    double delaySmoothCoef = 0.001, delayAmount = 0.0, currentDelaySamples = 1.0;
    int delaySize = 0, delayWrite = 0;
    bool delayInitialized = false;
    uint32_t fpdL = 0x783ad71bu, fpdR = 0xb67026d3u;
    template <typename T> void render(juce::AudioBuffer<T>&);
    template <typename T>
    T processChannel(T input, size_t ch, double targetGate, double targetPole,
                     double atk, double rel, double dep, int maxWait, uint32_t& seed,
                     double* dlyBuf, int i0, int i1, double frac, double wet, double fb) noexcept;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
