#pragma once

#include <juce_dsp/juce_dsp.h>
#include "BandlimitedWaveforms.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace r6
{
constexpr int oscillatorCount = 6;
constexpr int voiceCount = 16;
constexpr int routeCount = 8;
constexpr int lfoCount = 2;
constexpr int macroCount = 4;
constexpr int maxUnison = 8;

struct ModRoute { int source = 0, destination = 0; float amount = 0.0f; };
struct LfoSettings { float rate = 1.0f, delay = 0.0f; int shape = 0; bool sync = false; };

struct OscillatorSettings
{
    float level = 1.0f, pan = 0.0f, cutoff = 8000.0f, resonance = 0.0f;
    float octave = 0.0f, semitone = 0.0f, fine = 0.0f;
    float driveDb = 0.0f, keyTrack = 0.8f, mixerLevel = 0.8f;
    int waveform = 0; // sine, saw, pulse, square, triangle, noise
    int filterMode = 1; // 0 = 12 dB/oct, 1 = 24 dB/oct
    bool filterBypass = false, mute = false, solo = false;
};
struct Settings
{
    std::array<OscillatorSettings, oscillatorCount> oscillators;
    float masterDb = 0.0f;
    int polyphony = 4;
    int transpose = 0, pitchBendRange = 12;
    float glide = 0.0f; // seconds
    int glideMode = 0;  // 0 = overlapping notes, 1 = always
    int voiceMode = 0;  // 0 = polyphonic, 1 = monophonic legato, 2 = polyphonic Unison
    int unison = 1;
    float detune = 12.0f, spread = 0.5f;
    juce::ADSR::Parameters envelope { 0.01f, 0.1f, 1.0f, 0.2f };
    std::array<juce::ADSR::Parameters, 3> auxiliaryEnvelopes {};
    std::array<int, 4> envelopeModes {}; // ADSR, AD, AHDSR
    std::array<float, 4> envelopeHold {};
    std::array<LfoSettings, lfoCount> lfos {};
    std::array<float, macroCount> macros {};
    std::array<ModRoute, routeCount> routes {};
    int activeRoutes = 4;
    double bpm = 120.0;

    Settings() noexcept
    {
        static constexpr int waveformDefaults[] { 1, 2, 4, 1, 5, 0 };
        for (int i = 0; i < oscillatorCount; ++i)
        {
            oscillators[static_cast<size_t>(i)].waveform = waveformDefaults[i];
            oscillators[static_cast<size_t>(i)].mute = i != 0;
        }
    }
};

// JUCE ADSR provides the base envelope; the wrapper adds AD and AHDSR modes.
class Envelope
{
public:
    void setSampleRate(double rate) noexcept { sampleRate = rate; adsr.setSampleRate(rate); }
    void setParameters(const juce::ADSR::Parameters& next) { parameters = next; apply(); }
    const juce::ADSR::Parameters& getParameters() const noexcept { return parameters; }
    void setModeAndHold(int nextMode, float seconds)
    {
        nextMode = juce::jlimit(0, 2, nextMode);
        if (nextMode == mode && seconds == hold) return;
        mode = nextMode; hold = seconds; apply();
    }
    void reset() noexcept { adsr.reset(); reachedPeak = false; holdRemaining = 0; }
    void noteOn() noexcept { reachedPeak = false; holdRemaining = 0; adsr.noteOn(); }
    void noteOff() noexcept
    {
        if (mode != 1) { holdRemaining = 0; adsr.noteOff(); }
    }
    bool isActive() const noexcept { return adsr.isActive(); }
    float getNextSample() noexcept
    {
        // Holding does not advance JUCE's decay stage, so decay starts at the
        // peak after the hold and release begins at the current envelope level.
        if (holdRemaining > 0) { --holdRemaining; return 1.0f; }
        const auto result = adsr.getNextSample();
        if (!reachedPeak && result >= 0.99999f)
        {
            reachedPeak = true;
            if (mode == 2) holdRemaining = static_cast<int>(sampleRate * juce::jlimit(0.0f, 10.0f, hold));
        }
        if (mode == 1 && reachedPeak && result <= 0.0f) adsr.reset();
        return result;
    }
private:
    void apply()
    {
        auto effective = parameters;
        if (mode == 1) effective.sustain = 0.0f;
        adsr.setParameters(effective);
    }
    juce::ADSR adsr;
    juce::ADSR::Parameters parameters;
    double sampleRate = 44100.0;
    int mode = 0, holdRemaining = 0;
    float hold = 0.0f;
    bool reachedPeak = false;
};

template <typename Sample>
class Engine
{
    struct Oscillator
    {
        juce::dsp::Oscillator<Sample> source;
        std::array<juce::dsp::Oscillator<Sample>, maxUnison - 1> extraSources;
        juce::dsp::LadderFilter<Sample> filter;
        juce::dsp::Phase<Sample> syncPhase;
        bool syncWrapped = false;
        std::array<Sample, maxUnison> layerRatio {};
        std::array<Sample, maxUnison> phaseOffset {};
        juce::SmoothedValue<Sample> level, modulatedLevel, modulatedPitch, pan, waveformFade, mixerGain, drive, filterFade, cutoffFrequency, resonance, glideFrequency;
        int appliedMode = 1, requestedMode = 1;
        float lastPitchMod = 0.0f, lastCutoffMod = 0.0f, lastDriveMod = 0.0f;
        int layerCount = 1;
        float detune = 0.0f;
        Sample centreFrequency = Sample(0), waveBlend = Sample(1);
        bool changingMode = false;
        const BandlimitedWaveforms* tables = nullptr;
        juce::Random noise { juce::int64(12345) };
        bool audible = true, filterSleeping = true;
        int waveform = 0, previousWaveform = 0, band = 0, pendingBand = 0, bandDelay = 0;

        Oscillator()
        {
            source.initialise([this](Sample phase) { return renderSource(phase, 0); });
            for (int layer = 0; layer < maxUnison - 1; ++layer)
                extraSources[static_cast<size_t>(layer)].initialise(
                    [this, layer](Sample phase) { return renderSource(phase, layer + 1); });
        }
        static Sample initialUnisonPhaseOffset(int layer, int) noexcept
        {
            constexpr double goldenAngle = 2.39996322972865332;
            const auto phase = std::fmod(static_cast<double>(layer) * goldenAngle,
                                         juce::MathConstants<double>::twoPi)
                             - juce::MathConstants<double>::pi;
            return static_cast<Sample>(phase);
        }
        Sample renderSource(Sample phase, int layer) noexcept
        {
            phase += phaseOffset[static_cast<size_t>(layer)];
            if (phase > juce::MathConstants<Sample>::pi) phase -= juce::MathConstants<Sample>::twoPi;
            else if (phase < -juce::MathConstants<Sample>::pi) phase += juce::MathConstants<Sample>::twoPi;
            const auto next = renderWave(waveform, phase);
            if (waveBlend >= Sample(1)) return next;
            const auto previous = renderWave(previousWaveform, phase);
            return previous + (next - previous) * waveBlend;
        }
        void alignUnisonPhases() noexcept
        {
            phaseOffset.fill(Sample(0));
            const auto count = juce::jmax(2, layerCount);
            for (int layer = 1; layer < layerCount; ++layer)
                phaseOffset[static_cast<size_t>(layer)] = initialUnisonPhaseOffset(layer, count);
        }
        Sample renderWave(int kind, Sample phase) noexcept
        {
            if (kind == 0) return std::sin(phase);
            if (kind == 5) return Sample(noise.nextFloat() * 2.0f - 1.0f);
            return tables->sample(kind - 1, band, phase);
        }
        void setWaveform(int next) noexcept
        {
            next = juce::jlimit(0, 5, next);
            if (next == waveform) return;
            previousWaveform = waveform;
            waveform = next;
            waveformFade.setCurrentAndTargetValue(Sample(0));
            waveformFade.setTargetValue(Sample(1));
        }
        void advanceBand() noexcept
        {
            if (bandDelay > 0 && --bandDelay == 0) band = pendingBand;
        }
    };
    struct Lfo
    {
        juce::dsp::Oscillator<float> source;
        int shape = 0;
        int elapsed = 0;
        Lfo()
        {
            source.initialise([this](float phase)
            {
                switch (shape)
                {
                    case 1: return 2.0f / juce::MathConstants<float>::pi * std::asin(std::sin(phase));
                    case 2: return phase / juce::MathConstants<float>::pi;
                    case 3: return phase < 0.0f ? -1.0f : 1.0f;
                    default: return std::sin(phase);
                }
            });
        }
    };
    struct Voice
    {
        std::array<Oscillator, oscillatorCount> oscillators;
        Envelope envelope;
        std::array<Envelope, 3> auxiliaryEnvelopes;
        std::array<Lfo, lfoCount> lfos;
        float pressure = 0.0f;
        int modulationCounter = 0;
        juce::SmoothedValue<Sample> retirementFade, antiClickFade, velocityGain;
        bool retiring = false;
        int note = -1, channel = 0;
        float velocity = 0.0f;
        std::uint64_t age = 0;
    };
public:
    Engine()
    {
        // Initialised during processor construction, never on the audio thread.
        static const BandlimitedWaveforms tables;
        for (auto& voice : voices)
            for (auto& osc : voice.oscillators) osc.tables = &tables;
    }
    void prepare(double rate, const Settings& settings)
    {
        sampleRate = rate;
        ageCounter = 0;
        modWheel.fill(0.0f);
        channelPressure.fill(0.0f);
        pitchWheel.fill(0.0f);
        lastNote.fill(-1);
        for (auto& channel : keyAge) channel.fill(0);
        keyCounter = 0;
        settingsKnown = false;
        const juce::dsp::ProcessSpec spec { rate, 1, 1 };
        const juce::dsp::ProcessSpec filterSpec { rate, 1, 2 };
        for (int i = 0; i < maxUnison; ++i)
        {
            layerLeft[static_cast<size_t>(i)].reset(rate, 0.02);
            layerRight[static_cast<size_t>(i)].reset(rate, 0.02);
        }
        updateLayerGains(settings, true);
        master.reset(rate, 0.02);
        master.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(static_cast<Sample>(settings.masterDb)));
        const bool soloed = anySolo(settings);
        int voiceIndex = 0;
        for (auto& voice : voices)
        {
            voice.note = -1;
            voice.retiring = false;
            voice.retirementFade.reset(rate, 0.005);
            voice.retirementFade.setCurrentAndTargetValue(Sample(1));
            voice.antiClickFade.reset(rate, 0.005);
            voice.antiClickFade.setCurrentAndTargetValue(Sample(1));
            voice.velocityGain.reset(rate, 0.005);
            voice.velocityGain.setCurrentAndTargetValue(Sample(0));
            voice.envelope.setSampleRate(rate);
            voice.envelope.reset();
            voice.envelope.setParameters(settings.envelope);
            voice.envelope.setModeAndHold(settings.envelopeModes[0], settings.envelopeHold[0]);
            voice.pressure = 0;
            voice.modulationCounter = 0;
            for (int e = 0; e < 3; ++e)
            {
                auto& env = voice.auxiliaryEnvelopes[static_cast<size_t>(e)];
                env.setSampleRate(rate);
                env.reset();
                env.setParameters(settings.auxiliaryEnvelopes[static_cast<size_t>(e)]);
                env.setModeAndHold(settings.envelopeModes[static_cast<size_t>(e + 1)], settings.envelopeHold[static_cast<size_t>(e + 1)]);
            }
            for (int l = 0; l < lfoCount; ++l)
            {
                auto& lfo = voice.lfos[static_cast<size_t>(l)];
                lfo.source.prepare(spec);
                lfo.source.reset();
                lfo.source.setFrequency(lfoRate(settings.lfos[static_cast<size_t>(l)], settings.bpm), true);
                lfo.shape = settings.lfos[static_cast<size_t>(l)].shape;
                lfo.elapsed = 0;
            }
            for (int i = 0; i < oscillatorCount; ++i)
            {
                auto& osc = voice.oscillators[static_cast<size_t>(i)];
                const auto& s = settings.oscillators[static_cast<size_t>(i)];
                osc.source.prepare(spec);
                osc.source.reset();
                for (auto& extra : osc.extraSources) { extra.prepare(spec); extra.reset(); }
                osc.syncPhase.reset(); osc.syncWrapped = false;
                osc.layerRatio.fill(Sample(1));
                osc.phaseOffset.fill(Sample(0));
                osc.noise.setSeed(juce::int64(0x7266 + voiceIndex * oscillatorCount + i));
                osc.glideFrequency.reset(rate, 0.0);
                osc.glideFrequency.setCurrentAndTargetValue(Sample(0));
                osc.modulatedPitch.reset(rate, 0.002);
                osc.modulatedPitch.setCurrentAndTargetValue(Sample(0));
                osc.waveformFade.reset(rate, 0.02);
                osc.waveformFade.setCurrentAndTargetValue(Sample(1));
                osc.waveform = osc.previousWaveform = juce::jlimit(0, 5, s.waveform);
                osc.band = osc.pendingBand = osc.bandDelay = 0;
                osc.filter.prepare(filterSpec);
                osc.cutoffFrequency.reset(rate, 0.01);
                const auto initialCutoff = juce::jlimit(1.0, rate * 0.45, static_cast<double>(s.cutoff));
                osc.cutoffFrequency.setCurrentAndTargetValue(static_cast<Sample>(initialCutoff));
                osc.filter.setCutoffFrequencyHz(static_cast<Sample>(initialCutoff));
                osc.resonance.reset(rate, 0.01);
                const auto initialResonance = ladderResonance(s.resonance);
                osc.resonance.setCurrentAndTargetValue(initialResonance);
                osc.filter.setResonance(initialResonance);
                osc.filter.reset();
                osc.filterSleeping = true;
                osc.lastPitchMod = osc.lastCutoffMod = osc.lastDriveMod = 0.0f;
                osc.appliedMode = osc.requestedMode = effectiveFilterMode(s);
                osc.changingMode = false;
                if (osc.appliedMode != 2)
                    osc.filter.setMode(osc.appliedMode == 0 ? juce::dsp::LadderFilterMode::LPF12
                                                            : juce::dsp::LadderFilterMode::LPF24);
                osc.filterFade.reset(rate, 0.005);
                const auto filterWet = osc.appliedMode == 2 ? Sample(0) : Sample(1);
                osc.filterFade.setCurrentAndTargetValue(filterWet);
                osc.drive.reset(rate, 0.02);
                osc.drive.setCurrentAndTargetValue(driveGain(s.driveDb));
                osc.filter.setDrive(Sample(1));
                osc.mixerGain.reset(rate, 0.02);
                osc.mixerGain.setCurrentAndTargetValue(mixGain(s, soloed));
                osc.level.reset(rate, 0.02);
                osc.modulatedLevel.reset(rate, 0.002);
                osc.modulatedLevel.setCurrentAndTargetValue(Sample(0));
                osc.pan.reset(rate, 0.02);
                osc.level.setCurrentAndTargetValue(static_cast<Sample>(s.level));
                osc.pan.setCurrentAndTargetValue(static_cast<Sample>(s.pan));
            }
            ++voiceIndex;
        }
        update(settings);
    }

    void update(const Settings& settings) noexcept
    {
        master.setTargetValue(juce::Decibels::decibelsToGain(static_cast<Sample>(settings.masterDb)));
        if (!settingsKnown || settings.unison != previousSettings.unison || settings.spread != previousSettings.spread
            || settings.voiceMode != previousSettings.voiceMode)
            updateLayerGains(settings, false);
        const bool soloed = anySolo(settings);
        for (auto& voice : voices)
        {
            const auto& current = voice.envelope.getParameters();
            const auto& next = settings.envelope;
            // Reapplying unchanged JUCE ADSR parameters resets its release rate.
            if (!sameEnvelope(current, next)) voice.envelope.setParameters(next);
            voice.envelope.setModeAndHold(settings.envelopeModes[0], settings.envelopeHold[0]);
            for (int e = 0; e < 3; ++e)
            {
                auto& env = voice.auxiliaryEnvelopes[static_cast<size_t>(e)];
                const auto& requested = settings.auxiliaryEnvelopes[static_cast<size_t>(e)];
                if (!sameEnvelope(env.getParameters(), requested)) env.setParameters(requested);
                env.setModeAndHold(settings.envelopeModes[static_cast<size_t>(e + 1)], settings.envelopeHold[static_cast<size_t>(e + 1)]);
            }
            for (int l = 0; l < lfoCount; ++l)
            {
                auto& lfo = voice.lfos[static_cast<size_t>(l)];
                const auto& requested = settings.lfos[static_cast<size_t>(l)];
                lfo.shape = juce::jlimit(0, 3, requested.shape);
                lfo.source.setFrequency(lfoRate(requested, settings.bpm));
            }
            for (int i = 0; i < oscillatorCount; ++i)
            {
                auto& osc = voice.oscillators[static_cast<size_t>(i)];
                const auto& s = settings.oscillators[static_cast<size_t>(i)];
                const auto& old = previousSettings.oscillators[static_cast<size_t>(i)];
                if (!settingsKnown || s.waveform != old.waveform) osc.setWaveform(s.waveform);
                if (!settingsKnown || s.level != old.level)
                    osc.level.setTargetValue(static_cast<Sample>(s.level));
                osc.mixerGain.setTargetValue(mixGain(s, soloed));
                if (!settingsKnown || s.driveDb != old.driveDb)
                    osc.drive.setTargetValue(driveGain(s.driveDb + 24.0f * osc.lastDriveMod));
                if (!settingsKnown || s.filterMode != old.filterMode || s.filterBypass != old.filterBypass)
                {
                    osc.requestedMode = effectiveFilterMode(s);
                    if (osc.requestedMode != osc.appliedMode)
                    {
                        if (voice.note < 0 || osc.filterSleeping)
                        {
                            if (osc.requestedMode != 2)
                                osc.filter.setMode(osc.requestedMode == 0 ? juce::dsp::LadderFilterMode::LPF12
                                                                          : juce::dsp::LadderFilterMode::LPF24);
                            else
                                osc.filter.reset();
                            osc.appliedMode = osc.requestedMode;
                            osc.changingMode = false;
                            const auto filterWet = osc.appliedMode == 2 ? Sample(0) : Sample(1);
                            osc.filterFade.setCurrentAndTargetValue(filterWet);
                        }
                        else
                        {
                            osc.changingMode = true;
                            osc.filterFade.setTargetValue(Sample(0));
                        }
                    }
                    else if (osc.changingMode)
                    {
                        osc.changingMode = false;
                        const auto filterWet = osc.appliedMode == 2 ? Sample(0) : Sample(1);
                        osc.filterFade.setTargetValue(filterWet);
                    }
                }
                if (!settingsKnown || s.pan != old.pan)
                    osc.pan.setTargetValue(static_cast<Sample>(s.pan));
                if (!settingsKnown || s.cutoff != old.cutoff || s.keyTrack != old.keyTrack)
                    setCutoff(osc, voice.note >= 0 ? voice.note : 60, s, osc.lastCutoffMod);
                if (!settingsKnown || s.resonance != old.resonance)
                    osc.resonance.setTargetValue(ladderResonance(s.resonance));
                if (voice.note >= 0 && (!settingsKnown || s.octave != old.octave
                    || s.semitone != old.semitone || s.fine != old.fine
                    || settings.transpose != previousSettings.transpose || settings.pitchBendRange != previousSettings.pitchBendRange
                    || settings.unison != previousSettings.unison || settings.detune != previousSettings.detune
                    || settings.voiceMode != previousSettings.voiceMode))
                    setFrequency(osc, voice.note, voice.channel, s, settings, false, 0.0f);
            }
        }
        if (settingsKnown && settings.voiceMode != previousSettings.voiceMode && settings.voiceMode == 1)
        {
            for (int channel = 1; channel <= 16; ++channel)
            {
                Voice* newest = nullptr;
                for (auto& voice : voices)
                    if (voice.note >= 0 && voice.channel == channel && !voice.retiring
                        && (newest == nullptr || voice.age > newest->age)) newest = &voice;
                for (auto& voice : voices)
                    if (&voice != newest && voice.note >= 0 && voice.channel == channel && !voice.retiring)
                    {
                        voice.retiring = true;
                        voice.retirementFade.setTargetValue(Sample(0));
                    }
            }
        }
        polyphony = juce::jlimit(1, voiceCount, settings.polyphony);
        int playing = 0;
        for (const auto& voice : voices)
            if (voice.note >= 0 && !voice.retiring) ++playing;
        // Fade surplus voices briefly when lowering polyphony to avoid hard cuts.
        while (playing > polyphony)
        {
            Voice* oldest = nullptr;
            for (auto& voice : voices)
                if (voice.note >= 0 && !voice.retiring && (oldest == nullptr || voice.age < oldest->age))
                    oldest = &voice;
            oldest->retiring = true;
            oldest->retirementFade.setTargetValue(Sample(0));
            --playing;
        }
        previousSettings = settings;
        settingsKnown = true;
    }

    void noteOn(int channel, int note, float velocity, const Settings& settings) noexcept
    {
        if (channel < 1 || channel > 16 || note < 0 || note > 127) return;
        const auto ch = static_cast<size_t>(channel - 1);
        bool overlapping = false;
        for (const auto age : keyAge[ch]) if (age != 0) { overlapping = true; break; }
        const auto previousNote = lastNote[ch];
        keyAge[ch][static_cast<size_t>(note)] = ++keyCounter;
        keyVelocity[ch][static_cast<size_t>(note)] = velocity;
        lastNote[ch] = note;
        const bool glide = previousNote >= 0 && settings.glide > 0.0f && (settings.glideMode == 1 || overlapping);
        Voice* selected = nullptr;
        Voice* oldest = nullptr;
        if (settings.voiceMode == 1 && overlapping)
        {
            for (auto& voice : voices)
                if (voice.note >= 0 && voice.channel == channel && !voice.retiring
                    && (selected == nullptr || voice.age > selected->age)) selected = &voice;
            if (selected != nullptr)
            {
                selected->note = note;
                selected->velocity = velocity;
                selected->age = ++ageCounter;
                for (int i = 0; i < oscillatorCount; ++i)
                {
                    auto& osc = selected->oscillators[static_cast<size_t>(i)];
                    const auto& spec = settings.oscillators[static_cast<size_t>(i)];
                    const auto start = static_cast<double>(osc.glideFrequency.getCurrentValue());
                    setCutoff(osc, note, spec, osc.lastCutoffMod);
                    setFrequency(osc, note, channel, spec, settings, true, 0.0f);
                    if (glide) beginGlide(osc, start, settings.glide);
                }
                return;
            }
        }
        selected = nullptr;
        int playing = 0;
        for (auto& voice : voices)
        {
            if (voice.note < 0 || voice.retiring)
            {
                if (selected == nullptr || (selected->retiring && voice.note < 0)) selected = &voice;
            }
            else
            {
                ++playing;
                if (oldest == nullptr || voice.age < oldest->age) oldest = &voice;
            }
        }
        if (playing >= polyphony || selected == nullptr) selected = oldest;
        jassert(selected != nullptr);
        const bool reusingActiveVoice = selected->note >= 0;
        selected->retiring = false;
        if (reusingActiveVoice)
            selected->retirementFade.setTargetValue(Sample(1));
        else
            selected->retirementFade.setCurrentAndTargetValue(Sample(1));
        if (!reusingActiveVoice)
            selected->antiClickFade.setCurrentAndTargetValue(Sample(0));
        selected->antiClickFade.setTargetValue(Sample(1));
        if (settings.voiceMode == 1)
            for (auto& voice : voices)
                if (&voice != selected && voice.note >= 0 && voice.channel == channel && !voice.retiring)
                {
                    voice.retiring = true;
                    voice.retirementFade.setTargetValue(Sample(0));
                }
        selected->note = note;
        selected->channel = channel;
        if (reusingActiveVoice)
            selected->velocityGain.setTargetValue(static_cast<Sample>(velocity));
        else
            selected->velocityGain.setCurrentAndTargetValue(static_cast<Sample>(velocity));
        selected->velocity = velocity;
        selected->pressure = channelPressure[static_cast<size_t>(channel - 1)];
        selected->modulationCounter = 0;
        selected->age = ++ageCounter;
        if (!reusingActiveVoice)
        {
            selected->envelope.reset();
            for (auto& env : selected->auxiliaryEnvelopes) env.reset();
        }
        for (auto& env : selected->auxiliaryEnvelopes) env.noteOn();
        for (auto& lfo : selected->lfos)
        {
            if (!reusingActiveVoice) lfo.source.reset();
            lfo.elapsed = 0;
        }
        for (int i = 0; i < oscillatorCount; ++i)
        {
            auto& osc = selected->oscillators[static_cast<size_t>(i)];
            if (!reusingActiveVoice)
            {
                osc.source.reset();
                osc.modulatedLevel.setCurrentAndTargetValue(Sample(0));
                osc.modulatedPitch.setCurrentAndTargetValue(Sample(0));
                osc.lastPitchMod = osc.lastCutoffMod = osc.lastDriveMod = 0.0f;
            }
            // Leave oscillator phases and active filter state intact on steals.
            osc.syncPhase.reset(); osc.syncWrapped = false;
            osc.requestedMode = juce::jlimit(0, 2, osc.requestedMode);
            const auto& oscillatorSettings = settings.oscillators[static_cast<size_t>(i)];
            if (!reusingActiveVoice)
            {
                if (osc.requestedMode != 2)
                    osc.filter.setMode(osc.requestedMode == 0 ? juce::dsp::LadderFilterMode::LPF12
                                                              : juce::dsp::LadderFilterMode::LPF24);
                else
                    osc.filter.reset();
                osc.appliedMode = osc.requestedMode;
                osc.changingMode = false;
                osc.filterFade.setCurrentAndTargetValue(osc.appliedMode == 2 ? Sample(0) : Sample(1));
                osc.resonance.setCurrentAndTargetValue(ladderResonance(oscillatorSettings.resonance));
                osc.filter.setResonance(osc.resonance.getCurrentValue());
                osc.filter.reset();
                osc.filterSleeping = true;
            }
            else
                osc.resonance.setTargetValue(ladderResonance(oscillatorSettings.resonance));
            setCutoff(osc, note, oscillatorSettings, reusingActiveVoice ? osc.lastCutoffMod : 0.0f);
            osc.drive.setTargetValue(driveGain(oscillatorSettings.driveDb + 24.0f * osc.lastDriveMod));
            setFrequency(osc, note, channel, settings.oscillators[static_cast<size_t>(i)], settings, true, 0.0f);
            if (glide)
            {
                const auto start = frequencyFor(previousNote, channel, settings.oscillators[static_cast<size_t>(i)], settings, 0.0f);
                beginGlide(osc, start, settings.glide);
            }
            osc.alignUnisonPhases();
        }
        selected->envelope.noteOn();
    }

    void noteOff(int channel, int note) noexcept
    {
        if (channel < 1 || channel > 16 || note < 0 || note > 127) return;
        const auto ch = static_cast<size_t>(channel - 1);
        keyAge[ch][static_cast<size_t>(note)] = 0;
        int fallback = -1;
        std::uint64_t newest = 0;
        if (previousSettings.voiceMode == 1)
            for (int n = 0; n < 128; ++n)
                if (keyAge[ch][static_cast<size_t>(n)] > newest)
                {
                    newest = keyAge[ch][static_cast<size_t>(n)];
                    fallback = n;
                }
        for (auto& voice : voices)
            if (voice.channel == channel && voice.note == note && !voice.retiring)
            {
                if (fallback >= 0)
                {
                    voice.note = fallback;
                    voice.velocity = keyVelocity[ch][static_cast<size_t>(fallback)];
                    lastNote[ch] = fallback;
                    for (int i = 0; i < oscillatorCount; ++i)
                    {
                        auto& osc = voice.oscillators[static_cast<size_t>(i)];
                        const auto& spec = previousSettings.oscillators[static_cast<size_t>(i)];
                        const auto start = static_cast<double>(osc.glideFrequency.getCurrentValue());
                        setCutoff(osc, fallback, spec, osc.lastCutoffMod);
                        setFrequency(osc, fallback, channel, spec, previousSettings, true, 0.0f);
                        if (previousSettings.glide > 0.0f) beginGlide(osc, start, previousSettings.glide);
                    }
                }
                else
                {
                    voice.envelope.noteOff();
                    for (auto& env : voice.auxiliaryEnvelopes) env.noteOff();
                }
            }
    }
    void setPitchWheel(int channel, int value) noexcept
    {
        if (channel < 1 || channel > 16) return;
        pitchWheel[static_cast<size_t>(channel - 1)] = (juce::jlimit(0, 16383, value) - 8192) / 8192.0f;
        for (auto& voice : voices)
            if (voice.note >= 0 && voice.channel == channel)
                for (int i = 0; i < oscillatorCount; ++i)
                {
                    auto& osc = voice.oscillators[static_cast<size_t>(i)];
                    setFrequency(osc, voice.note, channel, previousSettings.oscillators[static_cast<size_t>(i)], previousSettings, false, 0.0f);
                }
    }
    void setModWheel(int channel, float value) noexcept
    {
        if (channel >= 1 && channel <= 16) modWheel[static_cast<size_t>(channel - 1)] = juce::jlimit(0.0f, 1.0f, value);
    }
    void setAftertouch(int channel, int note, float value) noexcept
    {
        if (channel < 1 || channel > 16) return;
        value = juce::jlimit(0.0f, 1.0f, value);
        if (note < 0) channelPressure[static_cast<size_t>(channel - 1)] = value;
        for (auto& voice : voices)
            if (voice.note >= 0 && voice.channel == channel && (note < 0 || voice.note == note)) voice.pressure = value;
    }
    void allNotesOff(int channel, bool immediate) noexcept
    {
        if (channel < 1 || channel > 16) return;
        keyAge[static_cast<size_t>(channel - 1)].fill(0);
        for (auto& voice : voices)
            if (voice.note >= 0 && voice.channel == channel)
            {
                if (immediate) { voice.envelope.reset(); voice.note = -1; }
                else
                {
                    voice.envelope.noteOff();
                    for (auto& env : voice.auxiliaryEnvelopes) env.noteOff();
                }
            }
    }
    void render(Sample* left, Sample* right, int start, int end) noexcept
    {
        for (int sample = start; sample < end; ++sample)
        {
            std::array<Sample, maxUnison> leftGain {}, rightGain {};
            for (int i = 0; i < maxUnison; ++i)
            {
                leftGain[static_cast<size_t>(i)] = layerLeft[static_cast<size_t>(i)].getNextValue();
                rightGain[static_cast<size_t>(i)] = layerRight[static_cast<size_t>(i)].getNextValue();
            }
            Sample l = 0, r = 0;
            for (auto& voice : voices)
            {
                if (voice.note < 0) continue;
                std::array<float, 4> envelopes { voice.envelope.getNextSample(), 0, 0, 0 };
                for (int e = 0; e < 3; ++e)
                    envelopes[static_cast<size_t>(e + 1)] = voice.auxiliaryEnvelopes[static_cast<size_t>(e)].getNextSample();
                std::array<float, lfoCount> lfoValues {};
                for (int l = 0; l < lfoCount; ++l)
                {
                    auto& lfo = voice.lfos[static_cast<size_t>(l)];
                    const auto value = lfo.source.processSample(0.0f);
                    const auto delay = previousSettings.lfos[static_cast<size_t>(l)].delay * static_cast<float>(sampleRate);
                    if (static_cast<float>(lfo.elapsed) >= delay) lfoValues[static_cast<size_t>(l)] = value;
                    if (lfo.elapsed < static_cast<int>(sampleRate * 60.0)) ++lfo.elapsed;
                }
                std::array<float, oscillatorCount> levels {}, cutoffs {}, drives {}, pitches {};
                for (int routeIndex = 0; routeIndex < juce::jlimit(0, routeCount, previousSettings.activeRoutes); ++routeIndex)
                {
                    const auto& route = previousSettings.routes[static_cast<size_t>(routeIndex)];
                    if (route.source == 0 || route.destination == 0 || route.amount == 0.0f) continue;
                    const auto value = modulationSource(route.source, voice, envelopes, lfoValues) * route.amount;
                    const int dest = route.destination;
                    if (dest >= 1 && dest <= 6) levels[static_cast<size_t>(dest - 1)] += value;
                    else if (dest >= 7 && dest <= 12) cutoffs[static_cast<size_t>(dest - 7)] += value;
                    else if (dest >= 13 && dest <= 18) drives[static_cast<size_t>(dest - 13)] += value;
                    else if (dest >= 19 && dest <= 24) pitches[static_cast<size_t>(dest - 19)] += value;
                    else if (dest == 25) for (auto& cutoff : cutoffs) cutoff += value;
                    else if (dest == 26) for (auto& drive : drives) drive += value;
                    else if (dest == 27) for (auto& pitch : pitches) pitch += value;
                }
                // Sync routes use the master's wrap from the preceding sample.
                std::array<bool, oscillatorCount> resetSync {};
                for (int routeIndex = 0; routeIndex < juce::jlimit(0, routeCount, previousSettings.activeRoutes); ++routeIndex)
                {
                    const auto& route = previousSettings.routes[static_cast<size_t>(routeIndex)];
                    if (route.source >= 14 && route.source <= 19 && route.destination >= 28 && route.destination <= 33 && route.amount != 0.0f)
                    {
                        const int master = route.source - 14, target = route.destination - 28;
                        if (master != target && voice.oscillators[static_cast<size_t>(master)].syncWrapped)
                            resetSync[static_cast<size_t>(target)] = true;
                    }
                }
                const bool updateModulation = (++voice.modulationCounter >= 32);
                if (updateModulation) voice.modulationCounter = 0;
                const auto env = static_cast<Sample>(envelopes[0]) * voice.velocityGain.getNextValue()
                               * voice.retirementFade.getNextValue()
                               * voice.antiClickFade.getNextValue();
                for (int index = 0; index < oscillatorCount; ++index)
                {
                    auto& osc = voice.oscillators[static_cast<size_t>(index)];
                    const auto& settings = previousSettings.oscillators[static_cast<size_t>(index)];
                    if (updateModulation)
                    {
                        const auto levelMod = static_cast<Sample>(juce::jlimit(-1.0f, 1.0f, levels[static_cast<size_t>(index)]));
                        if (levelMod != osc.modulatedLevel.getTargetValue())
                            osc.modulatedLevel.setTargetValue(levelMod);
                        const auto cutoffMod = juce::jlimit(-1.0f, 1.0f, cutoffs[static_cast<size_t>(index)]);
                        if (cutoffMod != osc.lastCutoffMod)
                        {
                            osc.lastCutoffMod = cutoffMod;
                            setCutoff(osc, voice.note, settings, cutoffMod);
                        }
                        const auto driveMod = juce::jlimit(-1.0f, 1.0f, drives[static_cast<size_t>(index)]);
                        if (driveMod != osc.lastDriveMod)
                        {
                            osc.lastDriveMod = driveMod;
                            osc.drive.setTargetValue(driveGain(settings.driveDb + 24.0f * driveMod));
                        }
                        const auto pitchMod = static_cast<Sample>(juce::jlimit(-1.0f, 1.0f, pitches[static_cast<size_t>(index)]));
                        if (pitchMod != static_cast<Sample>(osc.lastPitchMod))
                        {
                            osc.lastPitchMod = static_cast<float>(pitchMod);
                            osc.modulatedPitch.setTargetValue(pitchMod);
                        }
                    }
                    // Advance glide and pitch modulation at audio rate. The 2 ms
                    // pitch ramp keeps abrupt LFO/envelope targets from stepping phase.
                    osc.advanceBand();
                    const auto previousCentre = osc.glideFrequency.getCurrentValue();
                    const auto centre = osc.glideFrequency.isSmoothing()
                        ? osc.glideFrequency.getNextValue() : previousCentre;
                    const auto previousPitchMod = osc.modulatedPitch.getCurrentValue();
                    const auto pitchMod = osc.modulatedPitch.isSmoothing()
                        ? osc.modulatedPitch.getNextValue() : previousPitchMod;
                    const auto pitchRatio = pitchMod == Sample(0) ? Sample(1)
                        : static_cast<Sample>(std::exp2(static_cast<double>(pitchMod) * 2.0));
                    const auto modulatedCentre = centre * pitchRatio;
                    if (centre != previousCentre || pitchMod != previousPitchMod)
                        setLayerFrequencies(osc, modulatedCentre, true);
                    osc.audible = modulatedCentre < static_cast<Sample>(sampleRate * 0.45);
                    if (resetSync[static_cast<size_t>(index)])
                    {
                        osc.source.reset();
                        // The per-layer phase offsets remain in effect across sync resets.
                        for (auto& extra : osc.extraSources) extra.reset();
                        osc.syncPhase.reset();
                        setLayerFrequencies(osc, modulatedCentre, true);
                    }
                    const auto previousPhase = osc.syncPhase.phase;
                    const auto increment = juce::MathConstants<Sample>::twoPi
                                         * modulatedCentre * osc.layerRatio[0]
                                         / static_cast<Sample>(sampleRate);
                    osc.syncPhase.advance(increment);
                    osc.syncWrapped = osc.syncPhase.phase < previousPhase;
                    osc.waveBlend = osc.waveformFade.getNextValue();
                    std::array<Sample, 2> source {};
                    const auto first = osc.source.processSample(Sample(0));
                    source[0] = first * leftGain[0]; source[1] = first * rightGain[0];
                    for (int layer = 1; layer < maxUnison; ++layer)
                        if (leftGain[static_cast<size_t>(layer)] != Sample(0) || rightGain[static_cast<size_t>(layer)] != Sample(0))
                        {
                            const auto value = osc.extraSources[static_cast<size_t>(layer - 1)].processSample(Sample(0));
                            source[0] += value * leftGain[static_cast<size_t>(layer)];
                            source[1] += value * rightGain[static_cast<size_t>(layer)];
                        }
                    const auto level = juce::jmax(Sample(0), osc.level.getNextValue() + osc.modulatedLevel.getNextValue());
                    const auto pan = osc.pan.getNextValue();
                    const auto mixer = osc.mixerGain.getNextValue();
                    const auto drive = osc.drive.getNextValue();
                    const auto filterFade = osc.filterFade.getNextValue();
                    if (osc.changingMode && !osc.filterFade.isSmoothing())
                    {
                        if (osc.requestedMode != 2)
                            osc.filter.setMode(osc.requestedMode == 0 ? juce::dsp::LadderFilterMode::LPF12
                                                                      : juce::dsp::LadderFilterMode::LPF24);
                        else
                            osc.filter.reset();
                        osc.appliedMode = osc.requestedMode;
                        osc.changingMode = false;
                        osc.filterFade.setTargetValue(osc.appliedMode == 2 ? Sample(0) : Sample(1));
                    }
                    if (osc.cutoffFrequency.isSmoothing())
                        osc.filter.setCutoffFrequencyHz(osc.cutoffFrequency.getNextValue());
                    auto resonanceValue = osc.resonance.getCurrentValue();
                    if (osc.resonance.isSmoothing())
                    {
                        resonanceValue = osc.resonance.getNextValue();
                        osc.filter.setResonance(resonanceValue);
                    }
                    if ((level == Sample(0) && !osc.level.isSmoothing())
                        || (mixer == Sample(0) && !osc.mixerGain.isSmoothing()))
                    {
                        if (!osc.filterSleeping) osc.filter.reset();
                        osc.filterSleeping = true;
                        continue;
                    }
                    osc.filterSleeping = false;
                    const bool enabled = osc.audible || osc.waveform == 5
                        || (osc.previousWaveform == 5 && osc.waveformFade.isSmoothing());
                    std::array<Sample, 2> dry { enabled ? source[0] * level : Sample(0),
                                                enabled ? source[1] * level : Sample(0) };
                    if (drive > Sample(1))
                    {
                        const auto driveBlend = juce::jlimit(Sample(0), Sample(1), (drive - Sample(1)) * Sample(2));
                        // §7: gain compensation for the user-facing per-oscillator Drive control
                        const auto compensation = Sample(1) / std::tanh(drive);
                        for (auto& channel : dry)
                        {
                            const auto amplified = channel * drive;
                            // §7: saturation of the user-facing per-oscillator Drive control (bypassed at 0 dB), not on the master bus
                            const auto saturated = std::tanh(amplified) * compensation;
                            channel = amplified + (saturated - amplified) * driveBlend;
                        }
                    }
                    else
                    {
                        dry[0] *= drive;
                        dry[1] *= drive;
                    }
                    auto filtered = dry;
                    if (osc.appliedMode != 2)
                    {
                        Sample* channels[] { &filtered[0], &filtered[1] };
                        juce::dsp::AudioBlock<Sample> block(channels, 2, 1);
                        juce::dsp::ProcessContextReplacing<Sample> context(block);
                        osc.filter.process(context);
                        if (!finite(filtered[0]) || !finite(filtered[1]))
                        {
                            osc.filter.reset();
                            filtered = {};
                        }
                        filtered[0] = dry[0] + (filtered[0] - dry[0]) * filterFade;
                        filtered[1] = dry[1] + (filtered[1] - dry[1]) * filterFade;
                        // A small resonance-linked makeup offsets ladder bass loss
                        // without a discontinuity during automated resonance sweeps.
                        const auto resonanceAmount = juce::jlimit(Sample(0), Sample(1), resonanceValue / Sample(0.95));
                        const auto resonanceMakeup = Sample(1) + Sample(0.05) * resonanceAmount;
                        filtered[0] *= resonanceMakeup;
                        filtered[1] *= resonanceMakeup;
                    }
                    const auto gain = mixer * env;
                    // Constant-power pan, unity gain at the extremes.
                    const auto angle = (pan + Sample(1)) * Sample(juce::MathConstants<double>::pi * 0.25);
                    l += filtered[0] * gain * std::cos(angle);
                    r += filtered[1] * gain * std::sin(angle);
                }
                if (!voice.envelope.isActive()
                    || (voice.retiring && !voice.retirementFade.isSmoothing())) voice.note = -1;
            }
            const auto gain = master.getNextValue();
            if (right != nullptr)
            {
                left[sample] = sanitize(l * gain);
                right[sample] = sanitize(r * gain);
            }
            else left[sample] = sanitize((l + r) * Sample(0.5) * gain);
        }
    }
    void applyOutputSafetyGuard(Sample* left, Sample* right, int count) const noexcept
    {
        for (int i = 0; i < count; ++i)
        {
            // §7: mandatory final +/-2.0 (+6 dBFS) hearing and equipment safety guard
            left[i] = juce::jlimit(Sample(-2), Sample(2), sanitize(left[i]));
            if (right != nullptr)
                // §7: mandatory final +/-2.0 (+6 dBFS) hearing and equipment safety guard
                right[i] = juce::jlimit(Sample(-2), Sample(2), sanitize(right[i]));
        }
    }
private:
    static int effectiveFilterMode(const OscillatorSettings& settings) noexcept
    {
        return settings.filterBypass ? 2 : juce::jlimit(0, 1, settings.filterMode);
    }
    static int effectiveUnison(const Settings& settings) noexcept
    {
        const auto minimum = settings.voiceMode == 2 ? 2 : 1;
        return juce::jlimit(minimum, maxUnison, settings.unison);
    }
    void updateLayerGains(const Settings& settings, bool immediate) noexcept
    {
        const auto count = effectiveUnison(settings);
        const auto spread = juce::jlimit(0.0f, 1.0f, settings.spread);
        for (int i = 0; i < maxUnison; ++i)
        {
            Sample left = 0, right = 0;
            if (i < count)
            {
                const auto position = count == 1 ? 0.0 : 2.0 * i / (count - 1) - 1.0;
                const auto angle = juce::MathConstants<double>::pi * 0.25 * (1.0 + position * spread);
                left = static_cast<Sample>(std::sqrt(2.0) * std::cos(angle) / count);
                right = static_cast<Sample>(std::sqrt(2.0) * std::sin(angle) / count);
            }
            auto& lg = layerLeft[static_cast<size_t>(i)];
            auto& rg = layerRight[static_cast<size_t>(i)];
            if (immediate) { lg.setCurrentAndTargetValue(left); rg.setCurrentAndTargetValue(right); }
            else { lg.setTargetValue(left); rg.setTargetValue(right); }
        }
    }
    static bool sameEnvelope(const juce::ADSR::Parameters& a, const juce::ADSR::Parameters& b) noexcept
    {
        return a.attack == b.attack && a.decay == b.decay && a.sustain == b.sustain && a.release == b.release;
    }
    static float lfoRate(const LfoSettings& lfo, double bpm) noexcept
    {
        const auto base = lfo.sync ? juce::jlimit(20.0, 400.0, bpm) / 60.0 * lfo.rate : lfo.rate;
        return static_cast<float>(juce::jlimit(0.01, 40.0, base));
    }
    float modulationSource(int source, const Voice& voice, const std::array<float, 4>& envelopes,
                           const std::array<float, lfoCount>& lfos) const noexcept
    {
        if (source >= 1 && source <= 2) return lfos[static_cast<size_t>(source - 1)];
        if (source >= 3 && source <= 6) return envelopes[static_cast<size_t>(source - 3)];
        if (source == 7) return modWheel[static_cast<size_t>(voice.channel - 1)];
        if (source == 8) return voice.pressure;
        if (source == 9) return voice.velocity;
        if (source >= 10 && source <= 13) return previousSettings.macros[static_cast<size_t>(source - 10)];
        return 0.0f;
    }
    static bool anySolo(const Settings& settings) noexcept
    {
        for (const auto& osc : settings.oscillators) if (osc.solo) return true;
        return false;
    }
    static Sample mixGain(const OscillatorSettings& osc, bool soloed) noexcept
    {
        return osc.mute || (soloed && !osc.solo) ? Sample(0) : static_cast<Sample>(osc.mixerLevel);
    }
    static Sample driveGain(float driveDb) noexcept
    {
        return juce::Decibels::decibelsToGain(static_cast<Sample>(juce::jlimit(0.0f, 24.0f, driveDb)));
    }
    void setCutoff(Oscillator& osc, int note, const OscillatorSettings& settings, float modulation = 0.0f) noexcept
    {
        const auto tracking = std::exp2((note - 60) * static_cast<double>(settings.keyTrack) / 12.0);
        const auto sweep = std::exp2(4.0 * juce::jlimit(-1.0f, 1.0f, modulation));
        const auto cutoff = juce::jlimit(1.0, sampleRate * 0.45, settings.cutoff * tracking * sweep);
        osc.cutoffFrequency.setTargetValue(static_cast<Sample>(cutoff));
    }
    static bool finite(Sample value) noexcept
    {
        // Inspect the IEEE-754 exponent so this works with MSVC /fp:fast too.
        if constexpr (std::is_same_v<Sample, float>)
            return (std::bit_cast<std::uint32_t>(value) & 0x7f800000u) != 0x7f800000u;
        else
            return (std::bit_cast<std::uint64_t>(value) & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
    }
    static Sample sanitize(Sample value) noexcept
    {
        return finite(value) ? value : Sample(0);
    }
    static Sample ladderResonance(float normalized) noexcept
    {
        const auto shaped = std::pow(std::clamp(static_cast<double>(normalized), 0.0, 1.0), 0.75);
        return static_cast<Sample>(shaped * 0.95);
    }
    double frequencyFor(int note, int channel, const OscillatorSettings& s,
                        const Settings& global, float pitchMod) const noexcept
    {
        const auto bend = pitchWheel[static_cast<size_t>(channel - 1)] * global.pitchBendRange;
        const auto semitones = (note - 69) + global.transpose + bend + s.octave * 12.0f + s.semitone + s.fine / 100.0f + pitchMod * 24.0f;
        return 440.0 * std::exp2(static_cast<double>(semitones) / 12.0);
    }
    void setFrequency(Oscillator& osc, int note, int channel, const OscillatorSettings& s,
                      const Settings& global, bool force, float pitchMod) noexcept
    {
        const auto frequency = frequencyFor(note, channel, s, global, pitchMod);
        osc.audible = frequency < sampleRate * 0.45;
        const auto current = osc.glideFrequency.getCurrentValue();
        const auto previousLayerCount = osc.layerCount;
        osc.layerCount = effectiveUnison(global);
        if (osc.layerCount > previousLayerCount)
        {
            for (int layer = previousLayerCount; layer < osc.layerCount; ++layer)
                osc.phaseOffset[static_cast<size_t>(layer)] = Oscillator::initialUnisonPhaseOffset(layer, osc.layerCount);
        }
        osc.detune = global.detune;
        for (int i = 0; i < maxUnison; ++i)
        {
            const auto position = osc.layerCount == 1 ? 0.0 : 2.0 * i / (osc.layerCount - 1) - 1.0;
            osc.layerRatio[static_cast<size_t>(i)] = static_cast<Sample>(std::exp2(position * osc.detune / 1200.0));
        }
        osc.centreFrequency = static_cast<Sample>(juce::jmin(frequency, sampleRate * 0.45));
        const auto currentPitchRatio = std::exp2(static_cast<double>(osc.modulatedPitch.getCurrentValue()) * 2.0);
        const auto maximumFrequency = frequency * currentPitchRatio
                                    * std::exp2((osc.layerCount > 1 ? std::abs(global.detune) : 0.0) / 1200.0);
        osc.pendingBand = BandlimitedWaveforms::bandFor(sampleRate, maximumFrequency);
        if (force || current <= Sample(0))
        {
            osc.glideFrequency.setCurrentAndTargetValue(osc.centreFrequency);
            osc.band = osc.pendingBand;
            osc.bandDelay = 0;
            setLayerFrequencies(osc, osc.centreFrequency * static_cast<Sample>(currentPitchRatio), true);
        }
        else
        {
            osc.glideFrequency.reset(sampleRate, 0.05);
            osc.glideFrequency.setCurrentAndTargetValue(current);
            osc.glideFrequency.setTargetValue(osc.centreFrequency);
            osc.band = BandlimitedWaveforms::bandFor(sampleRate, juce::jmax(maximumFrequency, static_cast<double>(current)));
            osc.bandDelay = static_cast<int>(sampleRate * 0.05) + 1;
            setLayerFrequencies(osc, current * static_cast<Sample>(currentPitchRatio), true);
        }
    }
    void setLayerFrequencies(Oscillator& osc, Sample centre, bool force) noexcept
    {
        for (int i = 0; i < osc.layerCount; ++i)
        {
            const auto shifted = static_cast<double>(centre * osc.layerRatio[static_cast<size_t>(i)]);
            const auto frequency = static_cast<Sample>(juce::jmin(shifted, sampleRate * 0.45));
            if (i == 0) osc.source.setFrequency(frequency, force);
            else osc.extraSources[static_cast<size_t>(i - 1)].setFrequency(frequency, force);
        }
    }
    void beginGlide(Oscillator& osc, double start, float seconds) noexcept
    {
        const auto end = static_cast<double>(osc.centreFrequency);
        start = juce::jlimit(1.0, sampleRate * 0.45, start);
        osc.glideFrequency.reset(sampleRate, seconds);
        osc.glideFrequency.setCurrentAndTargetValue(static_cast<Sample>(start));
        osc.glideFrequency.setTargetValue(static_cast<Sample>(end));
        const auto pitchRatio = static_cast<Sample>(std::exp2(static_cast<double>(osc.modulatedPitch.getCurrentValue()) * 2.0));
        setLayerFrequencies(osc, static_cast<Sample>(start) * pitchRatio, true);
        osc.band = BandlimitedWaveforms::bandFor(sampleRate, juce::jmax(start, end) * std::exp2(std::abs(osc.detune) / 1200.0));
        osc.pendingBand = BandlimitedWaveforms::bandFor(sampleRate, end * std::exp2(std::abs(osc.detune) / 1200.0));
        osc.bandDelay = static_cast<int>(sampleRate * seconds) + 1;
    }
    std::array<Voice, voiceCount> voices;
    std::array<float, 16> modWheel {}, channelPressure {}, pitchWheel {};
    std::array<int, 16> lastNote {};
    std::array<std::array<std::uint64_t, 128>, 16> keyAge {};
    std::array<std::array<float, 128>, 16> keyVelocity {};
    std::uint64_t keyCounter = 0;
    juce::SmoothedValue<Sample> master;
    std::array<juce::SmoothedValue<Sample>, maxUnison> layerLeft, layerRight;
    Settings previousSettings;
    bool settingsKnown = false;
    int polyphony = 4;
    double sampleRate = 44100.0;
    std::uint64_t ageCounter = 0;
};
}
