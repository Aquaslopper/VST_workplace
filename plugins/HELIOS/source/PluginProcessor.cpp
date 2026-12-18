#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
constexpr double pi = 3.14159265358979323846;
constexpr double twoPi = 6.28318530717958647692;

bool finiteNumber(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double wrapPhase(double p) noexcept
{
    p -= std::floor(p);
    return p < 0.0 ? p + 1.0 : p;
}

double polyBlep(double phase, double step) noexcept
{
    if (step <= 0.0 || step >= 0.5) return 0.0;
    if (phase < step)
    {
        const double x = phase / step;
        return x + x - x * x - 1.0;
    }
    if (phase > 1.0 - step)
    {
        const double x = (phase - 1.0) / step;
        return x * x + x + x + 1.0;
    }
    return 0.0;
}

double saw(double phase, double step) noexcept
{
    return 2.0 * phase - 1.0 - polyBlep(phase, step);
}

double pulse(double phase, double step, double width) noexcept
{
    const double pw = juce::jlimit(0.05, 0.95, width);
    double y = phase < pw ? 1.0 : -1.0;
    y += polyBlep(phase, step);
    y -= polyBlep(wrapPhase(phase - pw + 1.0), step);
    return y;
}

double oscillator(int wave, double phase, double step, double width) noexcept
{
    switch (wave)
    {
        case 0: return saw(phase, step);
        case 1: return pulse(phase, step, width);
        default: return phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase;
    }
}

uint32_t xorshift32(uint32_t& state) noexcept
{
    if (state == 0) state = 0x9e3779b9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

double randomBipolar(uint32_t& state) noexcept
{
    return static_cast<double>(xorshift32(state)) * (2.0 / 4294967296.0) - 1.0;
}

template <typename T>
T dither(double value, uint32_t& state) noexcept
{
    if (!finiteNumber(value)) return T{};
    int exponent = 0;
    std::frexp(value, &exponent);
    const double noise = (static_cast<double>(xorshift32(state)) - 2147483648.0)
        * (sizeof(T) == sizeof(float) ? 5.5e-36 : 1.1e-44);
    const double out = value + std::ldexp(noise, exponent + 62);
    return static_cast<T>(juce::jlimit(-2.0, 2.0, finiteNumber(out) ? out : 0.0));
}

juce::AudioParameterFloatAttributes percentText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(juce::roundToInt(value * 100.0f)) + "%"; });
}

juce::AudioParameterFloatAttributes timeText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int)
        {
            return value < 1.0f ? juce::String(value * 1000.0f, 0) + " ms"
                                : juce::String(value, 2) + " s";
        });
}

juce::AudioParameterFloatAttributes frequencyText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int)
        {
            return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " kHz"
                                    : juce::String(value, 0) + " Hz";
        });
}

juce::AudioParameterFloatAttributes centsText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 0) + " ct"; });
}

juce::AudioParameterFloatAttributes semitoneText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 1) + " st"; });
}

juce::AudioParameterFloatAttributes octaveText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 1) + " oct"; });
}

juce::AudioParameterFloatAttributes qText()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 2); });
}
} // namespace

void PluginProcessor::Envelope::reset() noexcept
{
    stage = EnvStage::idle;
    level = releaseStart = 0.0;
}

void PluginProcessor::Envelope::noteOn() noexcept
{
    stage = EnvStage::attack;
}

void PluginProcessor::Envelope::noteOff() noexcept
{
    if (stage != EnvStage::idle && stage != EnvStage::release)
    {
        releaseStart = level;
        stage = EnvStage::release;
    }
}

double PluginProcessor::Envelope::process(double dt, double attack, double decay,
                                           double sustain, double release) noexcept
{
    attack = juce::jmax(0.001, attack);
    decay = juce::jmax(0.002, decay);
    release = juce::jmax(0.002, release);
    switch (stage)
    {
        case EnvStage::idle:
            level = 0.0;
            break;
        case EnvStage::attack:
            level += dt / attack;
            if (level >= 1.0) { level = 1.0; stage = EnvStage::decay; }
            break;
        case EnvStage::decay:
        {
            const double coefficient = 1.0 - std::exp(-4.605170186 * dt / decay);
            level += (sustain - level) * coefficient;
            if (std::abs(level - sustain) < 1.0e-5) { level = sustain; stage = EnvStage::sustain; }
            break;
        }
        case EnvStage::sustain:
            level = sustain;
            break;
        case EnvStage::release:
        {
            const double coefficient = 1.0 - std::exp(-4.605170186 * dt / release);
            level -= level * coefficient;
            if (level < 1.0e-5) { level = 0.0; stage = EnvStage::idle; }
            break;
        }
    }
    return level;
}

void PluginProcessor::Voice::reset() noexcept
{
    active = false;
    hasPlayed = false;
    note = -1;
    age = noteToken = 0;
    frequency = targetFrequency = 440.0;
    phase1 = phase2 = lfoPhase = driftPhase = driftCents = lfoValue = lfoDelay = lastSample = 0.0;
    filter1 = filter2 = filter3 = filter4 = 0.0;
    filterEnv.reset();
    ampEnv.reset();
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;
    const auto pct = percentText();
    const auto ms = timeText();
    const auto hz = frequencyText();
    const auto cents = centsText();
    const auto semitones = semitoneText();
    const auto octaves = octaveText();
    const auto q = qText();

    auto addFloat = [this](Group& group, Param p, const char* id, const char* name,
                           float low, float high, float initial,
                           juce::AudioParameterFloatAttributes attrs, float skew = 1.0f)
    {
        juce::NormalisableRange<float> range(low, high, 0.0f, skew);
        auto parameter = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, range, initial, attrs);
        floatParams[static_cast<size_t>(p)] = parameter.get();
        group.addChild(std::move(parameter));
    };
    auto addLogFloat = [this](Group& group, Param p, const char* id, const char* name,
                              float low, float high, float initial, juce::AudioParameterFloatAttributes attrs)
    {
        juce::NormalisableRange<float> range(low, high);
        range.setSkewForCentre(std::sqrt(low * high));
        auto parameter = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, range, initial, attrs);
        floatParams[static_cast<size_t>(p)] = parameter.get();
        group.addChild(std::move(parameter));
    };
    auto addChoice = [this](Group& group, Param p, const char* id, const char* name,
                            const juce::StringArray& choices, int initial)
    {
        auto parameter = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(id, 1), name, choices, initial);
        choiceParams[static_cast<size_t>(p)] = parameter.get();
        group.addChild(std::move(parameter));
    };
    auto addBool = [this](Group& group, Param p, const char* id, const char* name, bool initial)
    {
        auto parameter = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(id, 1), name, initial);
        boolParams[static_cast<size_t>(p)] = parameter.get();
        group.addChild(std::move(parameter));
    };
    auto addEnvelope = [&](const char* groupId, const char* title, Param a, Param d, Param s, Param r,
                           const char* prefix, float attack, float decay, float sustain, float release)
    {
        auto group = std::make_unique<Group>(groupId, title, "|");
        const juce::String p(prefix);
        addFloat(*group, a, (p + "_attack").toRawUTF8(), "Attack", 0.001f, 10.0f, attack, ms, 0.38f);
        addFloat(*group, d, (p + "_decay").toRawUTF8(), "Decay", 0.002f, 10.0f, decay, ms, 0.38f);
        addFloat(*group, s, (p + "_sustain").toRawUTF8(), "Sustain", 0.0f, 1.0f, sustain, pct);
        addFloat(*group, r, (p + "_release").toRawUTF8(), "Release", 0.002f, 10.0f, release, ms, 0.38f);
        addParameterGroup(std::move(group));
    };

    auto osc1 = std::make_unique<Group>("oscillator1", "VCO 1", "|");
    addChoice(*osc1, osc1Wave, "osc1_wave", "Wave", { "Saw", "Pulse", "Triangle" }, 0);
    addChoice(*osc1, osc1Octave, "osc1_octave", "Octave", { "-2", "-1", "0", "+1", "+2" }, 2);
    addFloat(*osc1, osc1Coarse, "osc1_coarse", "Tune", -12.0f, 12.0f, 0.0f, semitones, 0.7f);
    addFloat(*osc1, osc1Fine, "osc1_fine", "Fine", -100.0f, 100.0f, 0.0f, cents);
    addFloat(*osc1, osc1Level, "osc1_level", "Level", 0.0f, 1.0f, 0.75f, pct);
    addFloat(*osc1, pulseWidth, "pulse_width", "Pulse Width", 0.05f, 0.95f, 0.5f, pct);
    addParameterGroup(std::move(osc1));

    auto osc2 = std::make_unique<Group>("oscillator2", "VCO 2", "|");
    addChoice(*osc2, osc2Wave, "osc2_wave", "Wave", { "Saw", "Pulse", "Triangle" }, 0);
    addChoice(*osc2, osc2Octave, "osc2_octave", "Octave", { "-2", "-1", "0", "+1", "+2" }, 2);
    addFloat(*osc2, osc2Coarse, "osc2_coarse", "Tune", -12.0f, 12.0f, 0.0f, semitones, 0.7f);
    addFloat(*osc2, osc2Fine, "osc2_fine", "Fine", -100.0f, 100.0f, 6.0f, cents);
    addFloat(*osc2, osc2Level, "osc2_level", "Level", 0.0f, 1.0f, 0.7f, pct);
    addBool(*osc2, osc2Sync, "osc2_sync", "Hard Sync", false);
    addParameterGroup(std::move(osc2));

    auto filter = std::make_unique<Group>("filter", "Ladder Filter", "|");
    addLogFloat(*filter, filterCutoff, "filter_cutoff", "Cutoff", 20.0f, 20000.0f, 1200.0f, hz);
    addFloat(*filter, filterResonance, "filter_resonance", "Resonance", 0.0f, 1.0f, 0.28f, pct);
    addFloat(*filter, filterEnvAmount, "filter_env_amount", "Env Amount", -4.0f, 4.0f, 1.0f, octaves);
    addFloat(*filter, filterKeyTrack, "filter_key_track", "Key Track", 0.0f, 1.0f, 0.5f, pct);
    addParameterGroup(std::move(filter));

    addEnvelope("amp_envelope", "VCA Envelope", ampAttack, ampDecay, ampSustain, ampRelease,
                "amp", 0.008f, 0.25f, 0.78f, 0.25f);
    addEnvelope("filter_envelope", "Filter Envelope", filterAttack, filterDecay,
                filterSustain, filterRelease, "filter_env", 0.01f, 0.3f, 0.0f, 0.25f);

    auto lfo = std::make_unique<Group>("lfo", "LFO Routing", "|");
    addChoice(*lfo, lfoWave, "lfo_wave", "Wave", { "Triangle", "Square", "Saw", "S&H" }, 0);
    addLogFloat(*lfo, lfoRate, "lfo_rate", "Rate", 0.05f, 20.0f, 4.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float value, int) { return juce::String(value, 2) + " Hz"; }));
    addFloat(*lfo, lfoDelay, "lfo_delay", "Delay", 0.0f, 5.0f, 0.0f, ms, 0.5f);
    addFloat(*lfo, lfoVco1, "lfo_vco1", "VCO 1", -12.0f, 12.0f, 0.0f, semitones, 0.7f);
    addFloat(*lfo, lfoVco2, "lfo_vco2", "VCO 2", -12.0f, 12.0f, 0.0f, semitones, 0.7f);
    addFloat(*lfo, lfoFilter, "lfo_filter", "Filter", -4.0f, 4.0f, 0.0f, octaves);
    addFloat(*lfo, lfoPulse, "lfo_pulse", "Pulse", -1.0f, 1.0f, 0.0f, pct);
    addParameterGroup(std::move(lfo));

    auto polyMod = std::make_unique<Group>("poly_mod", "Poly Mod Env", "|");
    addFloat(*polyMod, polyVco1, "polymod_vco1", "VCO 1", -24.0f, 24.0f, 0.0f, semitones, 0.7f);
    addFloat(*polyMod, polyVco2, "polymod_vco2", "VCO 2", -24.0f, 24.0f, 0.0f, semitones, 0.7f);
    addFloat(*polyMod, polyPulse, "polymod_pulse", "Pulse", -1.0f, 1.0f, 0.0f, pct);
    addParameterGroup(std::move(polyMod));

    auto fm = std::make_unique<Group>("linear_fm", "VCO 2 Linear FM", "|");
    addChoice(*fm, vco2FmSource, "vco2_fm_source", "FM Source", { "Off", "LFO", "Keyboard" }, 0);
    addFloat(*fm, vco2FmAmount, "vco2_fm_amount", "FM Amount", 0.0f, 2000.0f, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float value, int) { return juce::String(value, 0) + " Hz"; }), 0.6f);
    addParameterGroup(std::move(fm));

    auto voice = std::make_unique<Group>("voice", "Voice & Master", "|");
    addChoice(*voice, voiceMode, "voice_mode", "Mode", { "Poly", "Mono", "Unison" }, 0);
    addFloat(*voice, glideTime, "glide_time", "Glide", 0.0f, 2.0f, 0.0f, ms, 0.4f);
    addFloat(*voice, unisonDetune, "unison_detune", "Unison Detune", 0.0f, 30.0f, 8.0f, cents);
    addFloat(*voice, masterVolume, "master_volume", "Master", -24.0f, 6.0f, 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float value, int) { return juce::String(value, 1) + " dB"; }), 1.0f);
    addParameterGroup(std::move(voice));

    reset();
}

double PluginProcessor::getFloat(Param p) const noexcept
{
    const auto* parameter = floatParams[static_cast<size_t>(p)];
    if (parameter == nullptr) return 0.0;
    const double value = parameter->get();
    const auto& range = parameter->getNormalisableRange();
    return finiteNumber(value) ? juce::jlimit<double>(range.start, range.end, value) : range.start;
}

int PluginProcessor::getChoice(Param p) const noexcept
{
    const auto* parameter = choiceParams[static_cast<size_t>(p)];
    return parameter != nullptr ? juce::jlimit(0, parameter->choices.size() - 1, parameter->getIndex()) : 0;
}

bool PluginProcessor::getBool(Param p) const noexcept
{
    const auto* parameter = boolParams[static_cast<size_t>(p)];
    return parameter != nullptr && parameter->get();
}

void PluginProcessor::prepareToPlay(double newSampleRate, int)
{
    sampleRate = finiteNumber(newSampleRate) && newSampleRate > 0.0 ? newSampleRate : 44100.0;
    sampleTime = 1.0 / sampleRate;
    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    for (size_t i = 0; i < voices.size(); ++i)
    {
        voices[i].reset();
        voices[i].randomState = 0x9e3779b9u + static_cast<uint32_t>(i) * 0x45d9f3bu;
    }
    heldNotes.fill({});
    ageCounter = 0;
    sustainDown = false;
    lfoRandomState = 0x6d2b79f5u;
    for (size_t i = 0; i < smoothedParams.size(); ++i)
        if (floatParams[i] != nullptr) smoothedParams[i] = getFloat(static_cast<Param>(i));
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

uint64_t PluginProcessor::addHeldNote(int note) noexcept
{
    HeldNote* slot = nullptr;
    for (auto& key : heldNotes)
        if (key.note < 0) { slot = &key; break; }
    if (slot == nullptr)
    {
        slot = &*std::min_element(heldNotes.begin(), heldNotes.end(),
            [](const HeldNote& a, const HeldNote& b) { return a.token < b.token; });
        releaseToken(slot->token);
    }
    slot->note = note;
    slot->down = true;
    slot->sustained = false;
    slot->token = ++ageCounter;
    return slot->token;
}

PluginProcessor::HeldNote* PluginProcessor::findHeldToken(uint64_t token) noexcept
{
    for (auto& key : heldNotes)
        if (key.note >= 0 && key.token == token) return &key;
    return nullptr;
}

uint64_t PluginProcessor::newestHeldToken() const noexcept
{
    uint64_t newest = 0;
    for (const auto& key : heldNotes)
        if (key.note >= 0 && (key.down || key.sustained)) newest = std::max(newest, key.token);
    return newest;
}

void PluginProcessor::releaseToken(uint64_t token) noexcept
{
    if (token == 0) return;
    for (auto& voice : voices)
        if (voice.active && voice.noteToken == token)
        {
            voice.ampEnv.noteOff();
            voice.filterEnv.noteOff();
        }
}

int PluginProcessor::allocateVoice() noexcept
{
    for (int i = 0; i < voiceCount; ++i)
        if (!voices[static_cast<size_t>(i)].active) return i;
    int quietest = 0;
    for (int i = 1; i < voiceCount; ++i)
    {
        const auto& candidate = voices[static_cast<size_t>(i)];
        const auto& current = voices[static_cast<size_t>(quietest)];
        if (candidate.ampEnv.level < current.ampEnv.level
            || (candidate.ampEnv.level == current.ampEnv.level && candidate.age < current.age))
            quietest = i;
    }
    return quietest;
}

void PluginProcessor::triggerVoice(Voice& voice, int note, uint64_t token, bool retrigger) noexcept
{
    const bool wasActive = voice.active;
    if (!wasActive)
    {
        voice.filter1 = voice.filter2 = voice.filter3 = voice.filter4 = 0.0;
        voice.phase1 = voice.phase2 = 0.0;
        if (!voice.hasPlayed)
            voice.frequency = juce::MidiMessage::getMidiNoteInHertz(note);
        voice.hasPlayed = true;
        voice.ampEnv.reset();
        voice.filterEnv.reset();
        voice.lfoPhase = voice.lfoDelay = 0.0;
        voice.driftPhase = randomBipolar(voice.randomState);
        voice.driftCents = randomBipolar(voice.randomState) * 2.0;
        voice.lfoValue = randomBipolar(voice.randomState);
    }
    voice.active = true;
    voice.note = note;
    voice.age = ++ageCounter;
    voice.noteToken = token;
    voice.targetFrequency = juce::MidiMessage::getMidiNoteInHertz(note);
    if (retrigger || !wasActive)
    {
        voice.ampEnv.noteOn();
        voice.filterEnv.noteOn();
    }
}

void PluginProcessor::retargetMono(bool retrigger) noexcept
{
    const uint64_t token = newestHeldToken();
    if (token == 0)
    {
        for (auto& voice : voices)
            if (voice.active && voice.noteToken != 0)
            {
                voice.ampEnv.noteOff();
                voice.filterEnv.noteOff();
                voice.noteToken = 0;
            }
        return;
    }
    const auto* held = [&]() -> const HeldNote*
    {
        for (const auto& key : heldNotes) if (key.token == token) return &key;
        return nullptr;
    }();
    if (held == nullptr) return;
    const int mode = getChoice(voiceMode);
    const int first = 0;
    const int last = mode == 2 ? voiceCount : 1;
    for (int i = first; i < last; ++i)
        triggerVoice(voices[static_cast<size_t>(i)], held->note, token, retrigger);
}

void PluginProcessor::noteOn(int note) noexcept
{
    const uint64_t token = addHeldNote(note);
    const int mode = getChoice(voiceMode);
    if (mode == 1 || mode == 2)
    {
        retargetMono(true);
        return;
    }
    const int index = allocateVoice();
    triggerVoice(voices[static_cast<size_t>(index)], note, token, true);
}

void PluginProcessor::noteOff(int note) noexcept
{
    HeldNote* oldest = nullptr;
    for (auto& key : heldNotes)
        if (key.note == note && key.down && (oldest == nullptr || key.token < oldest->token)) oldest = &key;
    if (oldest == nullptr) return;

    if (sustainDown)
    {
        oldest->down = false;
        oldest->sustained = true;
    }
    else
    {
        const uint64_t token = oldest->token;
        *oldest = {};
        if (getChoice(voiceMode) == 0) releaseToken(token);
    }

    if (getChoice(voiceMode) != 0)
        retargetMono(false);
}

void PluginProcessor::pedalUp() noexcept
{
    sustainDown = false;
    for (auto& key : heldNotes)
        if (key.note >= 0 && key.sustained)
        {
            const uint64_t token = key.token;
            key = {};
            if (getChoice(voiceMode) == 0) releaseToken(token);
        }
    if (getChoice(voiceMode) != 0) retargetMono(false);
}

void PluginProcessor::allNotesOff() noexcept
{
    heldNotes.fill({});
    sustainDown = false;
    for (auto& voice : voices)
        if (voice.active)
        {
            voice.noteToken = 0;
            voice.ampEnv.noteOff();
            voice.filterEnv.noteOff();
        }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& message) noexcept
{
    if (message.isNoteOn())
        noteOn(message.getNoteNumber());
    else if (message.isNoteOff())
        noteOff(message.getNoteNumber());
    else if (message.isController())
    {
        const int cc = message.getControllerNumber();
        if (cc == 64)
        {
            const bool down = message.getControllerValue() >= 64;
            if (sustainDown && !down) pedalUp();
            else sustainDown = down;
        }
        else if (cc == 120 || cc == 123)
            allNotesOff();
    }
}

template <typename Sample>
void PluginProcessor::render(juce::AudioBuffer<Sample>& audio, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* outputBus = getBus(false, 0);
    const int samples = audio.getNumSamples();
    if (outputBus == nullptr || !outputBus->isEnabled() || audio.getNumChannels() == 0 || samples <= 0)
    {
        audio.clear();
        return;
    }
    audio.clear();
    auto* left = audio.getWritePointer(0);
    auto* right = audio.getNumChannels() > 1 ? audio.getWritePointer(1) : nullptr;

    const int wave1 = getChoice(osc1Wave);
    const int wave2 = getChoice(osc2Wave);
    const double octave1 = std::pow(2.0, getChoice(osc1Octave) - 2);
    const double octave2 = std::pow(2.0, getChoice(osc2Octave) - 2);
    const bool sync = getBool(osc2Sync);
    const int lfoShape = getChoice(lfoWave);
    const int fmSource = getChoice(vco2FmSource);
    const int mode = getChoice(voiceMode);
    std::array<double, paramCount> parameterTargets {};
    for (size_t p = 0; p < parameterTargets.size(); ++p)
        if (floatParams[p] != nullptr) parameterTargets[p] = getFloat(static_cast<Param>(p));
    const double controlSmoothing = 1.0 - std::exp(-1.0 / (0.012 * sampleRate));
    const double voiceGain = 1.0 / std::sqrt(static_cast<double>(voiceCount));

    juce::MidiBuffer::Iterator midiIterator(midi);
    juce::MidiMessage midiMessage;
    int midiPosition = 0;
    bool hasMidi = midiIterator.getNextEvent(midiMessage, midiPosition);

    for (int i = 0; i < samples; ++i)
    {
        while (hasMidi && midiPosition <= i)
        {
            handleMidi(midiMessage);
            hasMidi = midiIterator.getNextEvent(midiMessage, midiPosition);
        }

        for (size_t p = 0; p < smoothedParams.size(); ++p)
            if (floatParams[p] != nullptr)
                smoothedParams[p] += (parameterTargets[p] - smoothedParams[p]) * controlSmoothing;

        const double coarse1 = smoothedParams[osc1Coarse], coarse2 = smoothedParams[osc2Coarse];
        const double fine1 = smoothedParams[osc1Fine], fine2 = smoothedParams[osc2Fine];
        const double level1 = smoothedParams[osc1Level], level2 = smoothedParams[osc2Level];
        const double pwBase = smoothedParams[pulseWidth];
        const double filterEnvDepth = smoothedParams[filterEnvAmount];
        const double keyTrack = smoothedParams[filterKeyTrack];
        const double ampA = smoothedParams[ampAttack], ampD = smoothedParams[ampDecay];
        const double ampS = smoothedParams[ampSustain], ampR = smoothedParams[ampRelease];
        const double filterA = smoothedParams[filterAttack], filterD = smoothedParams[filterDecay];
        const double filterS = smoothedParams[filterSustain], filterR = smoothedParams[filterRelease];
        const double lfoHz = smoothedParams[lfoRate];
        const double lfoDelayTime = smoothedParams[lfoDelay];
        const double lfoPitch1 = smoothedParams[lfoVco1], lfoPitch2 = smoothedParams[lfoVco2];
        const double lfoFilterDepth = smoothedParams[lfoFilter], lfoPulseDepth = smoothedParams[lfoPulse];
        const double envPitch1 = smoothedParams[polyVco1], envPitch2 = smoothedParams[polyVco2];
        const double envPulseDepth = smoothedParams[polyPulse];
        const double fmAmount = smoothedParams[vco2FmAmount];
        const double glide = smoothedParams[glideTime];
        const double unisonCents = smoothedParams[unisonDetune];
        const double cutoffBase = smoothedParams[filterCutoff];
        const double resonanceControl = smoothedParams[filterResonance];
        const double masterGain = std::pow(10.0, smoothedParams[masterVolume] / 20.0);
        const double glideCoefficient = glide <= 0.001 ? 1.0 : 1.0 - std::exp(-sampleTime * 5.0 / glide);
        const double lfoStep = lfoHz * sampleTime;
        double monoSum = 0.0;

        for (int voiceIndex = 0; voiceIndex < voiceCount; ++voiceIndex)
        {
            auto& voice = voices[static_cast<size_t>(voiceIndex)];
            if (!voice.active) continue;

            const double amp = voice.ampEnv.process(sampleTime, ampA, ampD, ampS, ampR);
            const double filterEnv = voice.filterEnv.process(sampleTime, filterA, filterD, filterS, filterR);
            if (voice.ampEnv.stage == EnvStage::idle && voice.filterEnv.stage == EnvStage::idle)
            {
                voice.active = false;
                voice.note = -1;
                voice.lastSample = 0.0;
                continue;
            }

            voice.frequency += (voice.targetFrequency - voice.frequency) * glideCoefficient;
            voice.lfoDelay += sampleTime;
            const double rawLfo = [&]() noexcept
            {
                const double phase = voice.lfoPhase;
                double value = 0.0;
                switch (lfoShape)
                {
                    case 0: value = phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase; break;
                    case 1: value = phase < 0.5 ? 1.0 : -1.0; break;
                    case 2: value = 2.0 * phase - 1.0; break;
                    default: value = voice.lfoValue; break;
                }
                voice.lfoPhase += lfoStep;
                if (voice.lfoPhase >= 1.0)
                {
                    voice.lfoPhase -= std::floor(voice.lfoPhase);
                    if (lfoShape == 3) voice.lfoValue = randomBipolar(voice.randomState);
                }
                return value;
            }();
            const double lfoFade = lfoDelayTime <= 0.0 ? 1.0
                : juce::jlimit(0.0, 1.0, (voice.lfoDelay - lfoDelayTime) / 0.15);
            const double lfo = rawLfo * lfoFade;

            voice.driftPhase = wrapPhase(voice.driftPhase + 0.07 * sampleTime);
            const double analogDrift = voice.driftCents + 0.35 * std::sin(twoPi * voice.driftPhase);
            const double unisonSpread = mode == 2
                ? (static_cast<double>(voiceIndex) - 2.5) * unisonCents : 0.0;
            const double noteFrequency = voice.frequency * std::pow(2.0, (analogDrift + unisonSpread) / 1200.0);
            const double base1 = noteFrequency * octave1 * std::pow(2.0, (coarse1 + fine1 / 100.0) / 12.0);
            const double base2 = noteFrequency * octave2 * std::pow(2.0, (coarse2 + fine2 / 100.0) / 12.0);
            const double keyMod = juce::jlimit(-1.0, 1.0,
                std::log2(juce::jmax(1.0, voice.frequency) / 261.6255653006) / 4.0);
            const double pitch1 = lfo * lfoPitch1 + filterEnv * envPitch1;
            const double pitch2 = lfo * lfoPitch2 + filterEnv * envPitch2;
            double frequency1 = base1 * std::pow(2.0, pitch1 / 12.0);
            double frequency2 = base2 * std::pow(2.0, pitch2 / 12.0);
            if (fmSource == 1) frequency2 += fmAmount * lfo;
            else if (fmSource == 2) frequency2 += fmAmount * keyMod;
            const double maxOscFrequency = juce::jmax(1.0, sampleRate * 0.44);
            const double minOscFrequency = juce::jmin(5.0, maxOscFrequency);
            frequency1 = juce::jlimit(minOscFrequency, maxOscFrequency, frequency1);
            frequency2 = juce::jlimit(minOscFrequency, maxOscFrequency, frequency2);
            const double step1 = frequency1 * sampleTime;
            const double step2 = frequency2 * sampleTime;
            const double pw = juce::jlimit(0.05, 0.95,
                pwBase + 0.45 * (lfo * lfoPulseDepth + filterEnv * envPulseDepth));

            const double phaseAdvance1 = voice.phase1 + step1;
            const bool wrapped1 = phaseAdvance1 >= 1.0;
            voice.phase1 = wrapPhase(phaseAdvance1);
            const double osc1 = oscillator(wave1, voice.phase1, step1, pw);

            double syncCorrection = 0.0;
            if (sync && wrapped1)
            {
                const double oldPhase2 = voice.phase2;
                const double phaseBeforeSync = wrapPhase(oldPhase2 + step2);
                const double before = oscillator(wave2, phaseBeforeSync, step2, pw);
                const double resetPhase = step1 > 0.0
                    ? juce::jlimit(0.0, 1.0, (phaseAdvance1 - 1.0) / step1) : 0.0;
                const double afterPhase = step2 * (1.0 - resetPhase);
                voice.phase2 = wrapPhase(afterPhase);
                const double afterAtEdge = oscillator(wave2, 0.0, step2, pw);
                syncCorrection = (afterAtEdge - before) * polyBlep(afterPhase, step2);
            }
            else
                voice.phase2 = wrapPhase(voice.phase2 + step2);
            const double osc2 = oscillator(wave2, voice.phase2, step2, pw) + syncCorrection;

            const double input = (osc1 * level1 + osc2 * level2) * 0.25;
            const double keyOctaves = std::log2(juce::jmax(1.0, voice.frequency) / 261.6255653006);
            const double cutoffOctaves = filterEnv * filterEnvDepth
                + keyOctaves * keyTrack + lfo * lfoFilterDepth;
            const double maxCutoff = juce::jmax(1.0, sampleRate * 0.45);
            const double cutoff = juce::jlimit(juce::jmin(20.0, maxCutoff), maxCutoff,
                cutoffBase * std::pow(2.0, juce::jlimit(-12.0, 12.0, cutoffOctaves)));
            const double g = 1.0 - std::exp(-twoPi * cutoff / sampleRate);
            const double resonance = juce::jlimit(0.0, 3.92, resonanceControl * 3.92);
            const double feedback = std::tanh(voice.filter4 * 1.15);
            double stageInput = std::tanh(input * 1.35 - resonance * feedback);
            auto ladderStage = [g](double in, double& state) noexcept
            {
                const double out = state + g * (in - state);
                state = std::abs(out) < 1.0e-24 ? 0.0 : out;
                return std::tanh(out * 1.1);
            };
            stageInput = ladderStage(stageInput, voice.filter1);
            stageInput = ladderStage(stageInput, voice.filter2);
            stageInput = ladderStage(stageInput, voice.filter3);
            double filtered = ladderStage(stageInput, voice.filter4);
            if (!finiteNumber(filtered) || std::abs(filtered) > 100.0)
            {
                voice.filter1 = voice.filter2 = voice.filter3 = voice.filter4 = 0.0;
                filtered = 0.0;
            }
            const double output = filtered * amp * voiceGain;
            voice.lastSample = finiteNumber(output) && std::abs(output) <= 100.0 ? output : 0.0;
            monoSum += voice.lastSample;
        }

        double output = monoSum * masterGain;
        output /= std::sqrt(1.0 + output * output * 0.25);
        if (!finiteNumber(output)) output = 0.0;
        output = juce::jlimit(-2.0, 2.0, output);
        left[i] = dither<Sample>(output, ditherLeft);
        if (right != nullptr) right[i] = dither<Sample>(output, ditherRight);
    }

    while (hasMidi)
    {
        handleMidi(midiMessage);
        hasMidi = midiIterator.getNextEvent(midiMessage, midiPosition);
    }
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
    juce::XmlElement xml("HELIOS");
    for (auto* parameter : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml.setAttribute(withId->paramID, static_cast<double>(parameter->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("HELIOS")) return;
    for (auto* parameter : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr || !xml->hasAttribute(withId->paramID)) continue;
        const double value = xml->getDoubleAttribute(withId->paramID);
        if (finiteNumber(value))
            parameter->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    static const std::vector<BasePluginEditor::SwitchSpec> switches {
        { "osc2_sync", BasePluginEditor::Type::Toggle }
    };
    return new BasePluginEditor(*this, {}, switches);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
