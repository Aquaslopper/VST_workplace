#include "PluginProcessor.h"
#include "Magitek6Editor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kButterworthQ = 0.7071067811865476;
constexpr double kSmoothSeconds = 0.02;

bool finiteValue(double x) noexcept
{
    // Bitwise check: /fp:fast makes std::isfinite unreliable (AGENTS.md SS7).
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double sanitize(double x, double limit = 100.0) noexcept
{
    return finiteValue(x) && x >= -limit && x <= limit ? x : 0.0;
}

double wrap01(double p) noexcept
{
    p -= std::floor(p);
    return p < 0.0 ? p + 1.0 : p;
}

uint32_t xorshift32(uint32_t& state) noexcept
{
    if (state == 0u) state = 0x9e3779b9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

double nextBipolar(uint32_t& state) noexcept
{
    return static_cast<double>(xorshift32(state)) * (2.0 / 4294967296.0) - 1.0;
}

double polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5) return 0.0;
    if (t < dt) { const double x = t / dt; return x + x - x * x - 1.0; }
    if (t > 1.0 - dt) { const double x = (t - 1.0) / dt; return x * x + x + x + 1.0; }
    return 0.0;
}

// Band-limited osc eval. Wave index: 0 sine, 1 triangle, 2 saw, 3 square/pulse, 4 noise.
double evalOsc(int wave, double phase, double step, double pulseWidth, uint32_t& noiseSeed) noexcept
{
    const double t = wrap01(phase);
    switch (wave)
    {
        case 0:
            return std::sin(kTwoPi * t);
        case 1:
            return t < 0.5 ? (4.0 * t - 1.0) : (3.0 - 4.0 * t);
        case 2:
            return 2.0 * t - 1.0 - polyBlep(t, step);
        case 3:
        {
            const double pw = juce::jlimit(0.05, 0.95, pulseWidth);
            double s = t < pw ? 1.0 : -1.0;
            s += polyBlep(t, step);
            s -= polyBlep(wrap01(t - pw + 1.0), step);
            return s;
        }
        default:
            return nextBipolar(noiseSeed) * 0.7;
    }
}

template <typename T>
T ditherOut(double x, uint32_t& seed) noexcept
{
    if (!finiteValue(x) || std::abs(x) < 1.0e-24) return T{};
    int exp = 0;
    std::frexp(x, &exp);
    const double n = (static_cast<double>(xorshift32(seed)) - 2147483648.0)
                   * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    // Hard SS7 guard after dither; not a limiter (peaks pass through to SS2.0).
    return static_cast<T>(juce::jlimit(-2.0, 2.0, x + std::ldexp(n, exp + 62)));
}
} // namespace

double PluginProcessor::Voice::processEnv(double stepDt, double attackSec, double decaySec,
                                          double sustainLevel, double releaseSec) noexcept
{
    switch (envStage)
    {
        case EnvStage::Idle:
            return 0.0;
        case EnvStage::Attack:
        {
            envLevel += stepDt / std::max(0.001, attackSec);
            if (envLevel >= 1.0) { envLevel = 1.0; envStage = EnvStage::Decay; }
            return envLevel;
        }
        case EnvStage::Decay:
        {
            const double k = 1.0 - std::exp(-4.60517 * stepDt / std::max(0.002, decaySec));
            envLevel += (sustainLevel - envLevel) * k;
            if (std::abs(envLevel - sustainLevel) < 1.0e-4) { envLevel = sustainLevel; envStage = EnvStage::Sustain; }
            return envLevel;
        }
        case EnvStage::Sustain:
            envLevel = sustainLevel;
            return envLevel;
        case EnvStage::Release:
        {
            const double k = 1.0 - std::exp(-4.60517 * stepDt / std::max(0.002, releaseSec));
            envLevel -= envLevel * k;
            if (envLevel < 1.0e-4) { envLevel = 0.0; envStage = EnvStage::Idle; }
            return envLevel;
        }
    }
    return 0.0;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto pctAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v)) + "%"; });
    auto hzAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float f, int)
        {
            return f >= 1000.0f ? juce::String(f / 1000.0f, 2) + " kHz" : juce::String(f, 0) + " Hz";
        });
    auto msAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 0) + " ms"; });
    auto timeAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int)
        {
            return v < 1.0f ? juce::String(v * 1000.0f, 0) + " ms" : juce::String(v, 2) + " s";
        });
    auto dbAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 1) + " dB"; });
    auto centAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 0) + " ct"; });
    auto stAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 1) + " st"; });
    auto qAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 2) + " Q"; });

    auto addF = [&](Group& g, Param p, const char* id, const char* name, float lo, float hi, float init,
                    juce::AudioParameterFloatAttributes attrs, float skew = 1.0f, float interval = 0.0f)
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(lo, hi, interval, skew), init, attrs);
        fltParams[p] = param.get();
        g.addChild(std::move(param));
    };
    auto addHzSkewed = [&](Group& g, Param p, const char* id, const char* name, float lo, float hi, float init)
    {
        juce::NormalisableRange<float> r(lo, hi, 0.0f);
        r.setSkewForCentre(std::sqrt(lo * hi)); // geometric centre [DEF]
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name, r, init, hzAttrs);
        fltParams[p] = param.get();
        g.addChild(std::move(param));
    };
    auto addC = [&](Group& g, Param p, const char* id, const char* name, const juce::StringArray& choices, int init)
    {
        auto param = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID(id, 1), name, choices, init);
        chcParams[p] = param.get();
        g.addChild(std::move(param));
    };
    auto addI = [&](Group& g, Param p, const char* id, const char* name, int lo, int hi, int init, const char* unit)
    {
        auto attrs = juce::AudioParameterIntAttributes().withLabel(unit);
        auto param = std::make_unique<juce::AudioParameterInt>(juce::ParameterID(id, 1), name, lo, hi, init, attrs);
        intParams[p] = param.get();
        g.addChild(std::move(param));
    };

    const juce::StringArray waveChoices { "Sine", "Triangle", "Saw", "Square", "Noise" };

    // Oscillator (the two S-DSP voice sources, as an oscillator pair)
    auto gOsc = std::make_unique<Group>("osc", "Oscillator", "|");
    addC(*gOsc, waveA, "wave_a", "Wave A", waveChoices, 2);
    addC(*gOsc, waveB, "wave_b", "Wave B", waveChoices, 1);
    addF(*gOsc, levelA, "level_a", "Level A", 0.0f, 100.0f, 80.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gOsc, levelB, "level_b", "Level B", 0.0f, 100.0f, 60.0f, pctAttrs, 1.0f, 0.1f);
    addI(*gOsc, oscBOct, "osc_b_oct", "B Octave", -2, 2, 0, "oct");
    addF(*gOsc, detune, "detune", "Detune", -100.0f, 100.0f, 8.0f, centAttrs, 1.0f, 1.0f);
    addF(*gOsc, pulseWidth, "pulse_width", "Pulse Width", 5.0f, 95.0f, 50.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gOsc, crush, "crush", "Crush", 0.0f, 100.0f, 0.0f, pctAttrs, 1.0f, 0.1f);
    addParameterGroup(std::move(gOsc));

    // Filter
    auto gFlt = std::make_unique<Group>("filter", "Filter", "|");
    addHzSkewed(*gFlt, cutoff, "cutoff", "Cutoff", 20.0f, 18000.0f, 6000.0f);
    addF(*gFlt, resonance, "resonance", "Resonance", 0.71f, 8.0f, 0.71f, qAttrs, 1.0f, 0.01f);
    addF(*gFlt, envAmt, "env_amt", "Env Amt", 0.0f, 100.0f, 35.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gFlt, keyFollow, "key_follow", "Key Follow", 0.0f, 100.0f, 40.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gFlt, drive, "drive", "Drive", 0.0f, 100.0f, 0.0f, pctAttrs, 1.0f, 0.1f);
    addParameterGroup(std::move(gFlt));

    // Envelope
    auto gEnv = std::make_unique<Group>("env", "Envelope", "|");
    addF(*gEnv, attack, "attack", "Attack", 0.001f, 3.0f, 0.004f, timeAttrs, 0.35f);
    addF(*gEnv, decay, "decay", "Decay", 0.001f, 5.0f, 0.18f, timeAttrs, 0.35f);
    addF(*gEnv, sustain, "sustain", "Sustain", 0.0f, 100.0f, 70.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gEnv, release, "release", "Release", 0.001f, 8.0f, 0.35f, timeAttrs, 0.35f);
    addParameterGroup(std::move(gEnv));

    // LFO
    auto gLfo = std::make_unique<Group>("lfo", "LFO", "|");
    addC(*gLfo, lfoWave, "lfo_wave", "LFO Wave", { "Sine", "Triangle", "Square", "Random" }, 0);
    addF(*gLfo, lfoRate, "lfo_rate", "LFO Rate", 0.05f, 25.0f, 4.5f, hzAttrs, 0.4f, 0.01f);
    addF(*gLfo, lfoPitch, "lfo_pitch", "LFO Pitch", 0.0f, 100.0f, 0.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gLfo, lfoFilter, "lfo_filter", "LFO Filter", 0.0f, 100.0f, 0.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gLfo, lfoAmp, "lfo_amp", "LFO Amp", 0.0f, 100.0f, 0.0f, pctAttrs, 1.0f, 0.1f);
    addParameterGroup(std::move(gLfo));

    // SPC echo unit
    auto gEcho = std::make_unique<Group>("echo", "SPC Echo", "|");
    addF(*gEcho, echoTime, "echo_time", "Echo Time", 16.0f, 240.0f, 144.0f, msAttrs, 1.0f, 0.1f);
    addF(*gEcho, echoFeedback, "echo_feedback", "Echo Fb", 0.0f, 90.0f, 40.0f, pctAttrs, 1.0f, 0.1f);
    addF(*gEcho, echoLevel, "echo_level", "Echo Level", 0.0f, 100.0f, 30.0f, pctAttrs, 1.0f, 0.1f);
    addHzSkewed(*gEcho, echoTone, "echo_tone", "Echo Tone", 300.0f, 14000.0f, 4500.0f);
    addParameterGroup(std::move(gEcho));

    // Master
    auto gMaster = std::make_unique<Group>("master", "Master", "|");
    addF(*gMaster, volume, "volume", "Volume", -24.0f, 6.0f, -6.0f, dbAttrs, 1.0f, 0.1f);
    addF(*gMaster, tune, "tune", "Tune", -100.0f, 100.0f, 0.0f, centAttrs, 1.0f, 1.0f);
    addF(*gMaster, glide, "glide", "Glide", 0.0f, 500.0f, 0.0f, msAttrs, 1.0f, 1.0f);
    addF(*gMaster, bendRange, "bend_range", "Bend Range", 0.0f, 12.0f, 2.0f, stAttrs, 1.0f, 0.1f);
    addI(*gMaster, polyphony, "polyphony", "Voices", 1, 8, 8, "");
    addC(*gMaster, voiceMode, "voice_mode", "Mode", { "Poly", "Mono" }, 0);
    addF(*gMaster, spread, "spread", "Spread", 0.0f, 100.0f, 25.0f, pctAttrs, 1.0f, 0.1f);
    addParameterGroup(std::move(gMaster));

    reset();
}

double PluginProcessor::readFlt(Param p) const noexcept
{
    const auto* pr = fltParams[p];
    if (pr == nullptr) return 0.0;
    const double v = pr->get();
    const auto& r = pr->getNormalisableRange();
    return finiteValue(v) ? juce::jlimit<double>(r.start, r.end, v) : static_cast<double>(r.start);
}

int PluginProcessor::readChc(Param p) const noexcept
{
    const auto* pr = chcParams[p];
    return pr != nullptr ? juce::jlimit(0, pr->choices.size() - 1, pr->getIndex()) : 0;
}

int PluginProcessor::readInt(Param p) const noexcept
{
    const auto* pr = intParams[p];
    if (pr == nullptr) return 0;
    const auto& r = pr->getNormalisableRange();
    return juce::jlimit(static_cast<int>(r.start), static_cast<int>(r.end), pr->get());
}

bool PluginProcessor::enqueueKeyboardNote(int note, float velocity, bool isNoteOn) noexcept
{
    if (note < 0 || note > 127) return false;
    const uint32_t write = keyboardWrite.load(std::memory_order_relaxed);
    const uint32_t read = keyboardRead.load(std::memory_order_acquire);
    if (write - read >= keyboardQueueSize)
    {
        keyboardOverflowPanic.store(true, std::memory_order_release);
        return false;
    }

    const float safeVelocity = finiteValue(static_cast<double>(velocity))
        ? juce::jlimit(0.0f, 1.0f, velocity) : 0.0f;
    keyboardQueue[write & (keyboardQueueSize - 1)] = {
        static_cast<uint8_t>(note), safeVelocity, isNoteOn
    };
    keyboardWrite.store(write + 1, std::memory_order_release);
    return true;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double sr = finiteValue(sampleRate) && sampleRate > 0.0
        ? juce::jlimit(8000.0, 384000.0, sampleRate) : 44100.0;
    const auto maxBlock = static_cast<juce::uint32>(std::max(1, samplesPerBlock));
    currentSampleRate = sr;
    dt = 1.0 / sr;

    const juce::dsp::ProcessSpec monoSpec { sr, maxBlock, 1 };
    const juce::dsp::ProcessSpec stereoSpec { sr, maxBlock, 2 };

    for (auto& v : voices)
    {
        v.vcfStage1.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        v.vcfStage1.prepare(monoSpec);
        v.vcfStage1.setResonance(kButterworthQ);
        v.vcfStage2.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        v.vcfStage2.setResonance(kButterworthQ);
        v.vcfStage2.prepare(monoSpec);
    }

    echoMaxSamples = std::max(16, static_cast<int>(std::ceil(0.25 * sr)) + 4);
    echoDelay.setMaximumDelayInSamples(echoMaxSamples);
    echoDelay.prepare(stereoSpec);

    dspPrepared = true;
    reset();
}

void PluginProcessor::reset()
{
    keyboardRead.store(keyboardWrite.load(std::memory_order_acquire), std::memory_order_release);
    keyboardOverflowPanic.store(false, std::memory_order_release);
    for (auto& v : voices)
    {
        v.hardReset();
        const auto idx = static_cast<uint32_t>(&v - &voices[0]);
        v.noiseSeed = 0x9e3779b9u + idx * 0x45d9f3bu;
        v.clearFilters();
    }
    noteAge = 0;
    pitchBend = 0.0;
    modWheel = 0.0;
    modLevel = 0.0;
    sustainDown = false;
    monoStackSize = 0;
    echoDelay.reset();
    echoDcPrevX = { 0.0, 0.0 };
    echoDcPrevY = { 0.0, 0.0 };
    echoDampState = { 0.0, 0.0 };
    peakLevel.store(0.0f, std::memory_order_relaxed);

    auto initSmoother = [this](auto& smoother, double value)
    {
        smoother.reset(currentSampleRate, kSmoothSeconds);
        smoother.setCurrentAndTargetValue(value);
    };
    initSmoother(smCutoff, readFlt(cutoff));
    initSmoother(smReso, readFlt(resonance));
    initSmoother(smMasterGain, juce::Decibels::decibelsToGain(readFlt(volume)));
    initSmoother(smEchoTime, readFlt(echoTime));
    initSmoother(smEchoFeedback, readFlt(echoFeedback) / 100.0);
    initSmoother(smEchoLevel, readFlt(echoLevel) / 100.0);
    initSmoother(smEchoTone, readFlt(echoTone));
    echoDelaySmoothedSamples = readFlt(echoTime) * 0.001 * currentSampleRate;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void PluginProcessor::triggerNoteOn(int note, double velocity) noexcept
{
    const double noteVelocity = finiteValue(velocity) ? juce::jlimit(0.0, 1.0, velocity) : 0.0;
    const double targetHz = 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0);
    const int voiceLimit = juce::jlimit(1, maxVoices, readInt(polyphony));
    const bool mono = readChc(voiceMode) == 1;

    if (mono)
    {
        bool found = false;
        for (int i = 0; i < monoStackSize; ++i)
            if (monoStack[static_cast<size_t>(i)] == note) { found = true; break; }
        if (!found && monoStackSize < maxHeld)
            monoStack[static_cast<size_t>(monoStackSize++)] = note;

        auto& v = voices[0];
        const bool wasActive = v.active && v.envStage != EnvStage::Idle && v.envStage != EnvStage::Release;
        v.active = true;
        v.held = true;
        v.sustained = false;
        v.note = note;
        v.velocity = noteVelocity;
        v.age = ++noteAge;
        v.targetFreqHz = targetHz;
        if (!wasActive)
        {
            v.phaseA = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
            v.phaseB = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
            v.lfoPhase = 0.0;
            v.lfoHold = 0.0;
            v.clearFilters();
            v.envLevel = 0.0;
            v.noteOn();
            v.stealGain = 1.0;
            v.freqHz = targetHz;
        }
        return;
    }

    int chosen = -1;
    for (int i = 0; i < voiceLimit; ++i)
    {
        const auto& cand = voices[static_cast<size_t>(i)];
        if (cand.active && cand.note == note) { chosen = i; break; }
    }
    if (chosen < 0)
    {
        for (int i = 0; i < voiceLimit; ++i)
        {
            const auto& cand = voices[static_cast<size_t>(i)];
            if (!cand.active || cand.envStage == EnvStage::Idle) { chosen = i; break; }
        }
    }
    if (chosen < 0)
    {
        uint64_t oldest = std::numeric_limits<uint64_t>::max();
        for (int i = 0; i < voiceLimit; ++i)
        {
            const auto& cand = voices[static_cast<size_t>(i)];
            if (cand.age < oldest) { oldest = cand.age; chosen = i; }
        }
    }
    if (chosen < 0) return;

    auto& v = voices[static_cast<size_t>(chosen)];
    const bool fresh = !v.active || v.envStage == EnvStage::Idle;
    const bool stealing = v.active && v.envStage != EnvStage::Idle && v.note != note;
    if (fresh)
    {
        v.phaseA = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
        v.phaseB = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
        v.lfoPhase = 0.0;
        v.lfoHold = 0.0;
        v.clearFilters();
        v.envLevel = 0.0;
    }
    v.active = true;
    v.held = true;
    v.sustained = false;
    v.note = note;
    v.velocity = noteVelocity;
    v.age = ++noteAge;
    v.targetFreqHz = targetHz;
    if (fresh)
        v.freqHz = targetHz;
    v.stealGain = stealing ? 0.75 : 1.0;
    v.noteOn();
}

void PluginProcessor::triggerNoteOff(int note) noexcept
{
    if (readChc(voiceMode) == 1)
    {
        for (int i = 0; i < monoStackSize; ++i)
        {
            if (monoStack[static_cast<size_t>(i)] == note)
            {
                for (int j = i; j < monoStackSize - 1; ++j)
                    monoStack[static_cast<size_t>(j)] = monoStack[static_cast<size_t>(j + 1)];
                --monoStackSize;
                break;
            }
        }
        auto& v = voices[0];
        if (!v.active) return;
        if (monoStackSize > 0)
        {
            const int prev = monoStack[static_cast<size_t>(monoStackSize - 1)];
            v.note = prev;
            v.targetFreqHz = 440.0 * std::pow(2.0, (static_cast<double>(prev) - 69.0) / 12.0);
        }
        else
        {
            v.held = false;
            if (sustainDown) v.sustained = true;
            else v.noteOff();
        }
        return;
    }

    for (auto& v : voices)
    {
        if (v.active && v.note == note && v.held)
        {
            v.held = false;
            if (sustainDown) v.sustained = true;
            else v.noteOff();
        }
    }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& msg) noexcept
{
    if (msg.isNoteOn())
        triggerNoteOn(msg.getNoteNumber(), msg.getFloatVelocity());
    else if (msg.isNoteOff())
        triggerNoteOff(msg.getNoteNumber());
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        sustainDown = false;
        monoStackSize = 0;
        for (auto& v : voices)
        {
            v.held = v.sustained = false;
            v.noteOff();
        }
    }
    else if (msg.isPitchWheel())
        pitchBend = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0;
    else if (msg.isController())
    {
        const int cc = msg.getControllerNumber();
        const double val = static_cast<double>(msg.getControllerValue()) / 127.0;
        if (cc == 1)
            modWheel = val;
        else if (cc == 64)
        {
            sustainDown = val >= 0.5;
            if (!sustainDown)
                for (auto& v : voices)
                    if (v.active && v.sustained) { v.sustained = false; v.noteOff(); }
        }
    }
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* outBus = getBus(false, 0);
    const int samples = audio.getNumSamples();
    if (!dspPrepared || !outBus || !outBus->isEnabled() || audio.getNumChannels() == 0 || samples <= 0)
    {
        audio.clear();
        return;
    }
    auto* outL = audio.getWritePointer(0);
    auto* outR = audio.getNumChannels() > 1 ? audio.getWritePointer(1) : nullptr;
    audio.clear();

    // Block snapshot of controls (raw values via cached parameter objects).
    const int waveAValue = readChc(waveA);
    const int waveBValue = readChc(waveB);
    const double lvlA = readFlt(levelA) / 100.0;
    const double lvlB = readFlt(levelB) / 100.0;
    const double octBMul = std::pow(2.0, static_cast<double>(readInt(oscBOct)));
    const double detuneMul = std::pow(2.0, readFlt(detune) / 1200.0);
    const double pw = juce::jlimit(0.05, 0.95, readFlt(pulseWidth) / 100.0);
    const double crushAmt = readFlt(crush) / 100.0;
    const double envAmtNorm = readFlt(envAmt) / 100.0;
    const double keyFollowAmt = readFlt(keyFollow) / 100.0;
    const double driveAmt = readFlt(drive) / 100.0;
    const double driveGain = 1.0 + 9.0 * driveAmt;
    const double driveNorm = std::tanh(driveGain);
    const double aSec = readFlt(attack), dSec = readFlt(decay);
    const double sLvl = readFlt(sustain) / 100.0;
    const double rSec = readFlt(release);
    const int lfoWaveValue = readChc(lfoWave);
    const double lfoRateValue = readFlt(lfoRate);
    const double lfoPitchAmt = readFlt(lfoPitch) / 100.0;
    const double lfoFiltAmt = readFlt(lfoFilter) / 100.0;
    const double lfoAmpAmt = readFlt(lfoAmp) / 100.0;
    const double tuneMul = std::pow(2.0, readFlt(tune) / 1200.0);
    const double bendSemis = readFlt(bendRange);
    const double glideSec = readFlt(glide) / 1000.0;
    const double glideCoef = glideSec < 0.001
        ? 1.0 : (1.0 - std::exp(-1.0 / (glideSec * currentSampleRate)));
    const double spreadAmt = readFlt(spread) / 100.0;
    const double modCoef = 1.0 - std::exp(-1.0 / (0.1 * currentSampleRate));

    double bendMul = std::pow(2.0, pitchBend * bendSemis / 12.0);

    smCutoff.setTargetValue(readFlt(cutoff));
    smReso.setTargetValue(readFlt(resonance));
    smMasterGain.setTargetValue(juce::Decibels::decibelsToGain(readFlt(volume)));
    smEchoTime.setTargetValue(readFlt(echoTime));
    smEchoFeedback.setTargetValue(readFlt(echoFeedback) / 100.0);
    smEchoLevel.setTargetValue(readFlt(echoLevel) / 100.0);
    smEchoTone.setTargetValue(readFlt(echoTone));

    // Deterministic per-slot pan offsets, like the S-DSP per-voice VOL L/R.
    static constexpr std::array<double, maxVoices> slotPan
        { -0.75, -0.45, -0.15, 0.15, 0.45, 0.75, -0.30, 0.30 };
    constexpr double voiceNorm = 0.35355339059327376220; // 1/sqrt(8)
    const double maxSafeCutoff = 0.45 * currentSampleRate;
    const double dcCoef = std::exp(-kTwoPi * 15.0 / currentSampleRate);

    // Drain the GUI keyboard's bounded SPSC queue (no locks, no allocation).
    uint32_t keyboardReadIndex = keyboardRead.load(std::memory_order_relaxed);
    const uint32_t keyboardWriteIndex = keyboardWrite.load(std::memory_order_acquire);
    if (keyboardOverflowPanic.exchange(false, std::memory_order_acq_rel))
    {
        keyboardReadIndex = keyboardWriteIndex;
        keyboardRead.store(keyboardReadIndex, std::memory_order_release);
        handleMidi(juce::MidiMessage::allNotesOff(1));
    }
    else
    {
        while (keyboardReadIndex != keyboardWriteIndex)
        {
            const auto event = keyboardQueue[keyboardReadIndex & (keyboardQueueSize - 1)];
            const auto message = event.isNoteOn
                ? juce::MidiMessage::noteOn(1, static_cast<int>(event.note), event.velocity)
                : juce::MidiMessage::noteOff(1, static_cast<int>(event.note));
            handleMidi(message);
            ++keyboardReadIndex;
        }
        keyboardRead.store(keyboardReadIndex, std::memory_order_release);
    }

    auto midiIt = midi.cbegin();
    const auto midiEnd = midi.cend();
    double blockPeak = 0.0;

    for (int n = 0; n < samples; ++n)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
        {
            const auto message = (*midiIt).getMessage();
            handleMidi(message);
            if (message.isPitchWheel())
                bendMul = std::pow(2.0, pitchBend * bendSemis / 12.0);
            ++midiIt;
        }

        const double curCutoff = smCutoff.getNextValue();
        const double curReso = smReso.getNextValue();
        const double curMasterGain = smMasterGain.getNextValue();
        const double curEchoTimeMs = smEchoTime.getNextValue();
        const double curEchoFb = juce::jlimit(0.0, 0.9, smEchoFeedback.getNextValue());
        const double curEchoLevel = smEchoLevel.getNextValue();
        const double curEchoTone = smEchoTone.getNextValue();
        const double resoGainComp = 1.0 / (1.0 + 0.5 * (curReso - kButterworthQ));

        modLevel += (modWheel - modLevel) * modCoef;
        const double lfoPitchScale = 1.0 + modLevel; // CC1 deepens vibrato

        double sumL = 0.0, sumR = 0.0;

        for (int vi = 0; vi < maxVoices; ++vi)
        {
            auto& v = voices[static_cast<size_t>(vi)];
            if (!v.active) continue;

            const double env = v.processEnv(dt, aSec, dSec, sLvl, rSec);
            if (v.envStage == EnvStage::Idle)
            {
                v.active = false;
                continue;
            }
            v.stealGain += (1.0 - v.stealGain) * 0.02;
            v.freqHz += (v.targetFreqHz - v.freqHz) * glideCoef;

            // Per-voice retriggered LFO with fade-free random hold.
            const double lfoStep = lfoRateValue * dt;
            const bool lfoWrapped = v.lfoPhase + lfoStep >= 1.0;
            v.lfoPhase = wrap01(v.lfoPhase + lfoStep);
            if (lfoWrapped && lfoWaveValue == 3)
                v.lfoHold = nextBipolar(v.noiseSeed);
            double lfo = 0.0;
            switch (lfoWaveValue)
            {
                case 0: lfo = std::sin(kTwoPi * v.lfoPhase); break;
                case 1: lfo = v.lfoPhase < 0.5 ? (4.0 * v.lfoPhase - 1.0) : (3.0 - 4.0 * v.lfoPhase); break;
                case 2: lfo = v.lfoPhase < 0.5 ? 1.0 : -1.0; break;
                default: lfo = v.lfoHold; break;
            }

            const double pitchMul = tuneMul * bendMul
                * std::pow(2.0, lfo * lfoPitchAmt * lfoPitchScale * 100.0 / 1200.0);
            const double baseFreq = juce::jlimit(12.0, maxSafeCutoff, v.freqHz * pitchMul);

            const double stepA = baseFreq * dt;
            v.phaseA = wrap01(v.phaseA + stepA);
            const double oscA = evalOsc(waveAValue, v.phaseA, stepA, pw, v.noiseSeed);

            const double freqB = juce::jlimit(12.0, maxSafeCutoff, baseFreq * octBMul * detuneMul);
            const double stepB = freqB * dt;
            v.phaseB = wrap01(v.phaseB + stepB);
            const double oscB = evalOsc(waveBValue, v.phaseB, stepB, pw, v.noiseSeed);

            double mix = (oscA * lvlA + oscB * lvlB) * 0.5;

            if (crushAmt > 0.001)
            {
                // BRR-flavoured crunch: quantise to few levels + sample hold.
                // Exact bypass at 0 % (branch above), magnitude never grows.
                const int holdPeriod = 1 + juce::roundToInt(crushAmt * 11.0);
                const int bits = juce::jmax(2, 16 - juce::roundToInt(crushAmt * 13.0));
                const double levels = std::ldexp(1.0, bits - 1);
                if (v.crushCounter <= 0)
                {
                    v.crushHeld = std::round(sanitize(mix, 2.0) * levels) / levels;
                    v.crushCounter = holdPeriod;
                }
                --v.crushCounter;
                mix = v.crushHeld;
            }

            const double keyMul = std::pow(baseFreq / 261.63, keyFollowAmt);
            double fc = curCutoff * keyMul
                      * std::pow(2.0, env * envAmtNorm * 4.0)
                      * std::pow(2.0, lfo * lfoFiltAmt * 2.0);
            fc = juce::jlimit(20.0, maxSafeCutoff, fc);

            v.vcfStage1.setCutoffFrequency(fc);
            v.vcfStage1.setResonance(curReso);
            v.vcfStage2.setCutoffFrequency(fc);
            double y1 = v.vcfStage1.processSample(0, mix);
            if (!finiteValue(y1) || std::abs(y1) > 100.0)
            {
                v.vcfStage1.reset();
                y1 = 0.0;
            }
            double y2 = v.vcfStage2.processSample(0, y1);
            if (!finiteValue(y2) || std::abs(y2) > 100.0)
            {
                v.vcfStage2.reset();
                y2 = 0.0;
            }
            double sig = y2 * resoGainComp;
            if (!finiteValue(sig) || std::abs(sig) > 100.0)
            {
                v.vcfStage1.reset();
                v.vcfStage2.reset();
                sig = 0.0;
            }

            if (driveAmt > 0.001)
            {
                const double shaped = std::tanh(sig * driveGain) / driveNorm;
                sig = sig * (1.0 - driveAmt) + shaped * driveAmt;
            }

            const double trem = juce::jmax(0.0, 1.0 - lfoAmpAmt * 0.5 + lfo * lfoAmpAmt * 0.5);
            const double amp = env * v.velocity * voiceNorm * trem * v.stealGain;

            const double panVal = juce::jlimit(-1.0, 1.0, slotPan[static_cast<size_t>(vi)] * spreadAmt);
            const double panAngle = (panVal + 1.0) * (kTwoPi / 8.0) * 0.5;
            sumL += sig * amp * std::cos(panAngle);
            sumR += sig * amp * std::sin(panAngle);
        }

        // SPC echo: canonical feedback loop (DSP_RULES.md SS1-5). Linear
        // interpolation weights sum to 1; the soft-clipper bounds the
        // feedback product; DC blocker + tone lowpass live inside the loop.
        const double delaySamples = juce::jlimit(1.0, static_cast<double>(echoMaxSamples - 2),
                                                 curEchoTimeMs * 0.001 * currentSampleRate);
        const double dampCoef = 1.0 - std::exp(-kTwoPi * curEchoTone / currentSampleRate);
        const double feedL = juce::jlimit(-2.0, 2.0, sanitize(sumL, 8.0));
        const double feedR = juce::jlimit(-2.0, 2.0, sanitize(sumR, 8.0));
        double wetL = 0.0, wetR = 0.0;

        for (int ch = 0; ch < 2; ++ch)
        {
            const double tap = sanitize(echoDelay.popSample(ch, delaySamples, true), 2.0);
            double& prevX = echoDcPrevX[static_cast<size_t>(ch)];
            double& prevY = echoDcPrevY[static_cast<size_t>(ch)];
            const double dc = dcCoef * (prevY + tap - prevX);
            prevX = tap;
            prevY = sanitize(dc, 2.0);

            double& damp = echoDampState[static_cast<size_t>(ch)];
            damp += dampCoef * (prevY - damp);
            damp = sanitize(damp, 2.0);

            const double fbProduct = std::tanh(damp * curEchoFb);
            const double feed = ch == 0 ? feedL : feedR;
            const double writeVal = juce::jlimit(-2.0, 2.0, sanitize(feed + fbProduct, 100.0));
            echoDelay.pushSample(ch, writeVal);

            if (ch == 0) wetL = damp * curEchoLevel;
            else wetR = damp * curEchoLevel;
        }

        double yL = (sumL + wetL) * curMasterGain;
        double yR = (sumR + wetR) * curMasterGain;
        yL = finiteValue(yL) ? juce::jlimit(-2.0, 2.0, yL) : 0.0;
        yR = finiteValue(yR) ? juce::jlimit(-2.0, 2.0, yR) : 0.0;
        blockPeak = std::max(blockPeak, std::max(std::abs(yL), std::abs(yR)));

        if (outR != nullptr)
        {
            outL[n] = ditherOut<T>(yL, fpdL);
            outR[n] = ditherOut<T>(yR, fpdR);
        }
        else
        {
            outL[n] = ditherOut<T>(0.5 * (yL + yR), fpdL);
        }
    }

    while (midiIt != midiEnd)
    {
        handleMidi((*midiIt).getMessage());
        ++midiIt;
    }

    for (auto& v : voices)
    {
        v.vcfStage1.snapToZero();
        v.vcfStage2.snapToZero();
    }

    const double meterDecay = std::exp(-3.0 * static_cast<double>(samples) * dt);
    const float prevMeter = peakLevel.load(std::memory_order_relaxed);
    const float meter = static_cast<float>(std::max(blockPeak, prevMeter * meterDecay));
    peakLevel.store(juce::jlimit(0.0f, 1.0f, meter), std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    render(buffer, midi);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    render(buffer, midi);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("magitek6");
    for (auto* p : getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(pid->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0) return;
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("magitek6")) return;
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (!pid || !xml->hasAttribute(pid->paramID)) continue;
        const double val = xml->getDoubleAttribute(pid->paramID);
        if (finiteValue(val))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, val)));
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Magitek6Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
