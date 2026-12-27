#pragma once

#include "DispersionPianoDSP.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <string_view>
#include <unordered_map>

namespace DispersionParamIDs
{
inline constexpr const char* hardness        = "hardness";
inline constexpr const char* mass            = "mass";
inline constexpr const char* scrape          = "scrape";
inline constexpr const char* pulsePhase      = "pulsePhase";
inline constexpr const char* strikePos       = "strikePos";

inline constexpr const char* stiffness       = "stiffness";
inline constexpr const char* dispersionOrder = "dispersionOrder";
inline constexpr const char* decay           = "decay";
inline constexpr const char* damping         = "damping";
inline constexpr const char* keytrackDamp    = "keytrackDamp";

inline constexpr const char* drive           = "drive";
inline constexpr const char* asymmetry       = "asymmetry";
inline constexpr const char* curve           = "curve";
inline constexpr const char* velDrive        = "velDrive";

inline constexpr const char* wear            = "wear";
inline constexpr const char* pitchDrift      = "pitchDrift";
inline constexpr const char* dampDrift       = "dampDrift";
inline constexpr const char* chaosRate       = "chaosRate";
inline constexpr const char* chaosSpread     = "chaosSpread";

inline constexpr const char* velHardness     = "velHardness";
inline constexpr const char* unisonDetune    = "unisonDetune";
inline constexpr const char* transpose       = "transpose";
inline constexpr const char* gain            = "gain";
} // namespace DispersionParamIDs

class PluginProcessor final : public juce::AudioProcessor,
                            private juce::Timer
{
public:
    static constexpr int kNumPresets = 6;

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

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Message-thread UI helpers (lock-free bridge to audio thread)
    void enqueueUiMidiEvent(const dispersion::MidiEvent& ev) noexcept { uiMidiQueue.push(ev); }
    int readScopeSamples(float* dest, int maxCount) noexcept { return scopeBuffer.popBatch(dest, maxCount); }
    int getActiveVoiceCount() const noexcept { return engine != nullptr ? engine->getActiveVoiceCount() : 0; }
    bool isSustainPedalDown() const noexcept { return engine != nullptr && engine->isSustainPedalDown(); }
    float getOutputPeakLevel() const noexcept { return outputPeakAtomic.load(std::memory_order_relaxed); }

    // Parameter accessors for custom editor
    juce::RangedAudioParameter* getParamByID(const char* id) const noexcept;
    void resetAllParametersToDefault();
    void applyPreset(int presetIndex);
    static juce::String getPresetName(int presetIndex);
    int getLastAppliedPreset() const noexcept { return lastPresetIndex; }

    // Direct typed parameter pointers (owned by AudioProcessor)
    juce::AudioParameterFloat* hardnessParam        = nullptr;
    juce::AudioParameterFloat* massParam            = nullptr;
    juce::AudioParameterFloat* scrapeParam          = nullptr;
    juce::AudioParameterFloat* pulsePhaseParam      = nullptr;
    juce::AudioParameterFloat* strikePosParam       = nullptr;

    juce::AudioParameterFloat* stiffnessParam       = nullptr;
    juce::AudioParameterInt*   dispersionOrderParam = nullptr;
    juce::AudioParameterFloat* decayParam           = nullptr;
    juce::AudioParameterFloat* dampingParam         = nullptr;
    juce::AudioParameterFloat* keytrackDampParam    = nullptr;

    juce::AudioParameterFloat* driveParam           = nullptr;
    juce::AudioParameterFloat* asymmetryParam       = nullptr;
    juce::AudioParameterFloat* curveParam           = nullptr;
    juce::AudioParameterFloat* velDriveParam        = nullptr;

    juce::AudioParameterFloat* wearParam            = nullptr;
    juce::AudioParameterFloat* pitchDriftParam      = nullptr;
    juce::AudioParameterFloat* dampDriftParam       = nullptr;
    juce::AudioParameterFloat* chaosRateParam       = nullptr;
    juce::AudioParameterFloat* chaosSpreadParam     = nullptr;

    juce::AudioParameterFloat* velHardnessParam     = nullptr;
    juce::AudioParameterFloat* unisonDetuneParam    = nullptr;
    juce::AudioParameterInt*   transposeParam       = nullptr;
    juce::AudioParameterFloat* gainParam            = nullptr;

private:
    dispersion::Params readParamsSnapshot() const noexcept;
    void handleMidiMessage(const juce::MidiMessage& msg, const dispersion::Params& p) noexcept;
    void drainUiMidiQueue(const dispersion::Params& p) noexcept;

    template <typename Sample>
    void processAudio(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midiMessages);

    // Stiffness rebuild plumbing: the timer (message thread) watches the
    // Stiffness parameter; a worker thread runs the non-RT coefficient
    // redesign and publishes it through the engine triple buffer.
    void timerCallback() override;
    void rebuildWorkerLoop();
    void requestStiffnessRebuild(float stiffness);

    std::unique_ptr<dispersion::DispersionEngine> engine;
    dispersion::LockFreeMidiQueue uiMidiQueue;
    dispersion::LockFreeScopeBuffer scopeBuffer;
    std::atomic<float> outputPeakAtomic { 0.0f };
    std::atomic<bool> snapNextBlock { true };

    struct TransparentStringHash
    {
        using is_transparent = void;
        std::size_t operator()(std::string_view sv) const noexcept
        {
            return std::hash<std::string_view>{}(sv);
        }
    };
    std::unordered_map<std::string, juce::RangedAudioParameter*, TransparentStringHash, std::equal_to<>> paramMap;

    int scopeDecimCounter = 0;
    int scopeDecimFactor = 8;
    int lastPresetIndex = 0;

    std::thread rebuildThread;
    std::mutex rebuildMutex;
    std::condition_variable rebuildCv;
    bool rebuildQuit = false;
    bool rebuildPending = false;
    float pendingStiffness = 0.0f;
    float lastSentStiffness = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginProcessor)
};
