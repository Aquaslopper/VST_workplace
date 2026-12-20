#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>

namespace
{
constexpr double invSqrt2 = 0.7071067811865475244;
constexpr double twoPi = 6.2831853071795864769;

std::unique_ptr<juce::AudioParameterFloat> makeFloat(const char* id, const char* name,
                                                      float lo, float hi, float initial,
                                                      const char* unit = "",
                                                      float centre = 0.0f,
                                                      float interval = 0.0f)
{
    juce::NormalisableRange<float> range(lo, hi, interval);
    if (centre > lo && centre < hi)
        range.setSkewForCentre(centre);
    auto attrs = juce::AudioParameterFloatAttributes().withLabel(unit);
    if (juce::String(unit) == "%")
        attrs = attrs.withStringFromValueFunction([](float value, int)
        { return juce::String(juce::roundToInt(value * 100.0f)) + "%"; });
    else if (juce::String(unit) == "dB")
        attrs = attrs.withStringFromValueFunction([](float value, int)
        { return juce::String(value, 1) + " dB"; });
    else if (juce::String(unit) == "Hz")
        attrs = attrs.withStringFromValueFunction([](float value, int)
        { return value >= 1000.0f ? juce::String(value / 1000.0f, 2) + " kHz" : juce::String(value, 0) + " Hz"; });
    else if (juce::String(unit) == "st")
        attrs = attrs.withStringFromValueFunction([](float value, int)
        { return juce::String(value, 0) + " st"; });
    else if (juce::String(unit) == "ct")
        attrs = attrs.withStringFromValueFunction([](float value, int)
        { return juce::String(value, 0) + " ct"; });
    return std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
                                                        range, initial, attrs);
}

std::unique_ptr<juce::AudioParameterFloat> makeTime(const char* id, const char* name,
                                                     float lo, float hi, float initial)
{
    juce::NormalisableRange<float> range(lo, hi, 0.001f);
    if (lo > 0.0f)
        range.setSkewForCentre(std::sqrt(lo * hi) * 1.35f);
    else
        range.setSkewForCentre(0.2f);
    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID(id, 1), name, range, initial,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float seconds, int)
            {
                return seconds < 1.0f ? juce::String(juce::roundToInt(seconds * 1000.0f)) + " ms"
                                      : juce::String(seconds, 2) + " s";
            }));
}

float readRaw(const std::atomic<float>* value, float fallback) noexcept
{
    return value != nullptr ? value->load(std::memory_order_relaxed) : fallback;
}

double safeSample(double value) noexcept
{
    if (!(value >= -100.0 && value <= 100.0))
        return 0.0;
    return value;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "PrismState", createParameterLayout())
{
    cacheParameters();
}

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    using Group = juce::AudioProcessorParameterGroup;
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto oscillators = std::make_unique<Group>("osc", "OSCILLATORS", "|");
    oscillators->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("wave_a", 1), "A Wave", juce::StringArray { "Sine", "Triangle", "Saw", "Pulse" }, 2));
    oscillators->addChild(makeFloat("tune_a", "A Tune", -24.0f, 24.0f, 0.0f, "st", 0.0f, 1.0f));
    oscillators->addChild(makeFloat("level_a", "A Level", 0.0f, 1.0f, 0.72f, "%"));
    oscillators->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("wave_b", 1), "B Wave", juce::StringArray { "Sine", "Triangle", "Saw", "Pulse" }, 1));
    oscillators->addChild(makeFloat("tune_b", "B Tune", -24.0f, 24.0f, 7.0f, "st", 0.0f, 1.0f));
    oscillators->addChild(makeFloat("fine_b", "B Fine", -50.0f, 50.0f, -4.0f, "ct", 0.0f, 1.0f));
    oscillators->addChild(makeFloat("level_b", "B Level", 0.0f, 1.0f, 0.45f, "%"));
    oscillators->addChild(makeFloat("sub_level", "Sub Level", 0.0f, 1.0f, 0.12f, "%"));
    oscillators->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("sub_octaves", 1), "Sub Octaves", juce::StringArray { "1 Oct", "2 Oct", "3 Oct" }, 0));
    oscillators->addChild(makeFloat("pulse_width", "Pulse Width", 0.05f, 0.95f, 0.5f, "%"));
    oscillators->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("ring", 1), "Ring Mod", false));
    layout.add(std::move(oscillators));

    auto filter = std::make_unique<Group>("filter", "FILTER", "|");
    filter->addChild(makeFloat("cutoff", "Cutoff", 20.0f, 20000.0f, 1800.0f, "Hz", 1000.0f));
    filter->addChild(makeFloat("resonance", "Resonance", 0.0f, 1.0f, 0.12f, "%"));
    filter->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("filter_type", 1), "Filter Type",
        juce::StringArray { "12 dB LP", "24 dB LP", "Band Pass", "High Pass" }, 1));
    filter->addChild(makeFloat("filter_env", "Env Amount", -1.0f, 1.0f, 0.25f, "%"));
    filter->addChild(makeFloat("key_track", "Key Track", 0.0f, 1.0f, 0.45f, "%"));
    layout.add(std::move(filter));

    auto envelopes = std::make_unique<Group>("envelopes", "ENVELOPES", "|");
    auto amp = std::make_unique<Group>("amp_env", "AMP", "|");
    amp->addChild(makeTime("amp_attack", "Attack", 0.001f, 8.0f, 0.008f));
    amp->addChild(makeTime("amp_decay", "Decay", 0.001f, 8.0f, 0.28f));
    amp->addChild(makeFloat("amp_sustain", "Sustain", 0.0f, 1.0f, 0.72f, "%"));
    amp->addChild(makeTime("amp_release", "Release", 0.005f, 10.0f, 0.24f));
    envelopes->addChild(std::move(amp));
    auto filterEnv = std::make_unique<Group>("filter_env_adsr", "FILTER", "|");
    filterEnv->addChild(makeTime("filter_attack", "Attack", 0.001f, 8.0f, 0.015f));
    filterEnv->addChild(makeTime("filter_decay", "Decay", 0.001f, 8.0f, 0.45f));
    filterEnv->addChild(makeFloat("filter_sustain", "Sustain", 0.0f, 1.0f, 0.3f, "%"));
    filterEnv->addChild(makeTime("filter_release", "Release", 0.005f, 10.0f, 0.3f));
    envelopes->addChild(std::move(filterEnv));
    envelopes->addChild(makeFloat("velocity", "Velocity", 0.0f, 1.0f, 0.55f, "%"));
    layout.add(std::move(envelopes));

    auto motion = std::make_unique<Group>("motion", "MOTION", "|");
    motion->addChild(makeFloat("lfo_rate", "LFO Rate", 0.05f, 20.0f, 0.45f, "Hz", 1.0f));
    motion->addChild(makeFloat("lfo_amount", "LFO Amount", 0.0f, 1.0f, 0.0f, "%"));
    motion->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("lfo_target", 1), "LFO Target",
        juce::StringArray { "Pitch", "Filter", "Pulse" }, 0));
    motion->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("lfo_wave", 1), "LFO Shape",
        juce::StringArray { "Sine", "Triangle", "Square" }, 0));
    motion->addChild(makeTime("portamento", "Portamento", 0.0f, 2.0f, 0.0f));
    motion->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("voice_mode", 1), "Voice Mode", juce::StringArray { "Poly", "Unison" }, 0));
    layout.add(std::move(motion));

    auto space = std::make_unique<Group>("space", "SPACE & OUTPUT", "|");
    space->addChild(makeFloat("width", "Width", 0.0f, 1.0f, 0.7f, "%"));
    space->addChild(makeFloat("master", "Master", -24.0f, 6.0f, -12.0f, "dB", 0.0f, 0.1f));
    space->addChild(makeFloat("chorus", "Chorus", 0.0f, 1.0f, 0.12f, "%"));
    space->addChild(makeTime("delay_time", "Delay Time", 0.01f, 1.8f, 0.35f));
    space->addChild(makeFloat("delay_feedback", "Delay Feedback", 0.0f, 0.92f, 0.25f, "%"));
    space->addChild(makeFloat("delay_mix", "Delay Mix", 0.0f, 1.0f, 0.0f, "%"));
    space->addChild(makeFloat("bend_range", "Bend Range", 0.0f, 12.0f, 2.0f, "st", 0.0f, 0.1f));
    layout.add(std::move(space));
    return layout;
}

void PluginProcessor::cacheParameters() noexcept
{
    raw.waveA = apvts.getRawParameterValue("wave_a");
    raw.tuneA = apvts.getRawParameterValue("tune_a");
    raw.levelA = apvts.getRawParameterValue("level_a");
    raw.waveB = apvts.getRawParameterValue("wave_b");
    raw.tuneB = apvts.getRawParameterValue("tune_b");
    raw.fineB = apvts.getRawParameterValue("fine_b");
    raw.levelB = apvts.getRawParameterValue("level_b");
    raw.subLevel = apvts.getRawParameterValue("sub_level");
    raw.subOctaves = apvts.getRawParameterValue("sub_octaves");
    raw.pulseWidth = apvts.getRawParameterValue("pulse_width");
    raw.ring = apvts.getRawParameterValue("ring");
    raw.cutoff = apvts.getRawParameterValue("cutoff");
    raw.resonance = apvts.getRawParameterValue("resonance");
    raw.filterType = apvts.getRawParameterValue("filter_type");
    raw.filterEnvAmount = apvts.getRawParameterValue("filter_env");
    raw.keyTrack = apvts.getRawParameterValue("key_track");
    raw.ampAttack = apvts.getRawParameterValue("amp_attack");
    raw.ampDecay = apvts.getRawParameterValue("amp_decay");
    raw.ampSustain = apvts.getRawParameterValue("amp_sustain");
    raw.ampRelease = apvts.getRawParameterValue("amp_release");
    raw.filterAttack = apvts.getRawParameterValue("filter_attack");
    raw.filterDecay = apvts.getRawParameterValue("filter_decay");
    raw.filterSustain = apvts.getRawParameterValue("filter_sustain");
    raw.filterRelease = apvts.getRawParameterValue("filter_release");
    raw.velocity = apvts.getRawParameterValue("velocity");
    raw.lfoRate = apvts.getRawParameterValue("lfo_rate");
    raw.lfoAmount = apvts.getRawParameterValue("lfo_amount");
    raw.lfoTarget = apvts.getRawParameterValue("lfo_target");
    raw.lfoWave = apvts.getRawParameterValue("lfo_wave");
    raw.portamento = apvts.getRawParameterValue("portamento");
    raw.voiceMode = apvts.getRawParameterValue("voice_mode");
    raw.width = apvts.getRawParameterValue("width");
    raw.master = apvts.getRawParameterValue("master");
    raw.chorus = apvts.getRawParameterValue("chorus");
    raw.delayMix = apvts.getRawParameterValue("delay_mix");
    raw.delayTime = apvts.getRawParameterValue("delay_time");
    raw.delayFeedback = apvts.getRawParameterValue("delay_feedback");
    raw.bendRange = apvts.getRawParameterValue("bend_range");
}

PluginProcessor::BlockParameters PluginProcessor::readParameters() const noexcept
{
    BlockParameters p;
    p.oscillator.waveA = juce::jlimit(0, 3, juce::roundToInt(readRaw(raw.waveA, 2.0f)));
    p.oscillator.tuneA = readRaw(raw.tuneA, 0.0f);
    p.oscillator.levelA = readRaw(raw.levelA, 0.72f);
    p.oscillator.waveB = juce::jlimit(0, 3, juce::roundToInt(readRaw(raw.waveB, 1.0f)));
    p.oscillator.tuneB = readRaw(raw.tuneB, 7.0f);
    p.oscillator.fineB = readRaw(raw.fineB, -4.0f);
    p.oscillator.levelB = readRaw(raw.levelB, 0.45f);
    p.oscillator.subLevel = readRaw(raw.subLevel, 0.12f);
    p.oscillator.subOctaves = juce::jlimit(1, 3, juce::roundToInt(readRaw(raw.subOctaves, 0.0f)) + 1);
    p.oscillator.pulseWidth = readRaw(raw.pulseWidth, 0.5f);
    p.oscillator.ring = readRaw(raw.ring, 0.0f) >= 0.5f;
    p.cutoff = readRaw(raw.cutoff, 1800.0f);
    p.resonance = readRaw(raw.resonance, 0.12f);
    p.filterType = juce::jlimit(0, 3, juce::roundToInt(readRaw(raw.filterType, 1.0f)));
    p.filterEnvAmount = readRaw(raw.filterEnvAmount, 0.25f);
    p.keyTrack = readRaw(raw.keyTrack, 0.45f);
    p.oscillator.ampAttack = readRaw(raw.ampAttack, 0.008f);
    p.oscillator.ampDecay = readRaw(raw.ampDecay, 0.28f);
    p.oscillator.ampSustain = readRaw(raw.ampSustain, 0.72f);
    p.oscillator.ampRelease = readRaw(raw.ampRelease, 0.24f);
    p.oscillator.filterAttack = readRaw(raw.filterAttack, 0.015f);
    p.oscillator.filterDecay = readRaw(raw.filterDecay, 0.45f);
    p.oscillator.filterSustain = readRaw(raw.filterSustain, 0.3f);
    p.oscillator.filterRelease = readRaw(raw.filterRelease, 0.3f);
    p.velocitySensitivity = readRaw(raw.velocity, 0.55f);
    p.lfoRate = readRaw(raw.lfoRate, 0.45f);
    p.lfoAmount = readRaw(raw.lfoAmount, 0.0f);
    p.lfoTarget = juce::jlimit(0, 2, juce::roundToInt(readRaw(raw.lfoTarget, 0.0f)));
    p.lfoWave = juce::jlimit(0, 2, juce::roundToInt(readRaw(raw.lfoWave, 0.0f)));
    p.portamento = readRaw(raw.portamento, 0.001f);
    p.unison = readRaw(raw.voiceMode, 0.0f) >= 0.5f;
    p.width = readRaw(raw.width, 0.7f);
    p.master = juce::Decibels::decibelsToGain(readRaw(raw.master, -12.0f));
    p.chorus = readRaw(raw.chorus, 0.12f);
    p.delayMix = readRaw(raw.delayMix, 0.0f);
    p.delayTime = readRaw(raw.delayTime, 0.35f);
    p.delayFeedback = readRaw(raw.delayFeedback, 0.25f);
    p.bendRange = readRaw(raw.bendRange, 2.0f);
    return p;
}

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    sampleRate = juce::jlimit(8000.0, 384000.0, newSampleRate);
    preparedBlockSize = juce::jmax(512, samplesPerBlock);
    const auto maxBlock = static_cast<juce::uint32>(preparedBlockSize);
    const juce::dsp::ProcessSpec spec { sampleRate, maxBlock, 2 };
    for (auto& voice : voices)
    {
        voice.first.prepare(spec);
        voice.second.prepare(spec);
        voice.first.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        voice.second.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        voice.first.reset();
        voice.second.reset();
    }

    chorusFloat.prepare(spec);
    chorusDouble.prepare(spec);
    chorusFloat.setRate(0.22f);
    chorusFloat.setDepth(0.22f);
    chorusFloat.setCentreDelay(13.0f);
    chorusFloat.setFeedback(0.04f);
    chorusFloat.setMix(0.0f);
    chorusDouble.setRate(0.22);
    chorusDouble.setDepth(0.22);
    chorusDouble.setCentreDelay(13.0);
    chorusDouble.setFeedback(0.04);
    chorusDouble.setMix(0.0);

    delayMaximumSamples = juce::jmax(4, juce::roundToInt(sampleRate * 1.8));
    delayLine.setMaximumDelayInSamples(delayMaximumSamples);
    delayLine.prepare(spec);
    delayLine.reset();

    const auto p = readParameters();
    smCutoff.reset(sampleRate, 0.025);
    smResonance.reset(sampleRate, 0.025);
    smMaster.reset(sampleRate, 0.025);
    smWidth.reset(sampleRate, 0.025);
    smLevelA.reset(sampleRate, 0.025);
    smLevelB.reset(sampleRate, 0.025);
    smSubLevel.reset(sampleRate, 0.025);
    smDelayMix.reset(sampleRate, 0.025);
    smCutoff.setCurrentAndTargetValue(p.cutoff);
    smResonance.setCurrentAndTargetValue(p.resonance);
    smMaster.setCurrentAndTargetValue(p.master);
    smWidth.setCurrentAndTargetValue(p.width);
    smLevelA.setCurrentAndTargetValue(p.oscillator.levelA);
    smLevelB.setCurrentAndTargetValue(p.oscillator.levelB);
    smSubLevel.setCurrentAndTargetValue(p.oscillator.subLevel);
    smDelayMix.setCurrentAndTargetValue(p.delayMix);
    currentFilterType = -1;
    reset();
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    for (auto& voice : voices)
    {
        voice.oscillator.reset();
        voice.first.reset();
        voice.second.reset();
    }
    delayLine.reset();
    chorusFloat.reset();
    chorusDouble.reset();
    lfoPhase = 0.0;
    pitchBendSemitones = 0.0;
    noteAge = 0;
    sustainPedal = false;
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

void PluginProcessor::setFilterTypes(int type) noexcept
{
    if (type == currentFilterType)
        return;
    currentFilterType = type;
    auto juceType = juce::dsp::StateVariableTPTFilterType::lowpass;
    if (type == 2) juceType = juce::dsp::StateVariableTPTFilterType::bandpass;
    if (type == 3) juceType = juce::dsp::StateVariableTPTFilterType::highpass;
    for (auto& voice : voices)
    {
        voice.first.setType(juceType);
        voice.second.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    }
}

double PluginProcessor::nextLfoValue(int wave) noexcept
{
    double value = 0.0;
    switch (wave)
    {
        case 1: value = 1.0 - 4.0 * std::abs(lfoPhase - 0.5); break;
        case 2: value = lfoPhase < 0.5 ? 1.0 : -1.0; break;
        default: value = std::sin(twoPi * lfoPhase); break;
    }
    return value;
}

void PluginProcessor::noteOn(int note, float velocity, const BlockParameters& p) noexcept
{
    note = juce::jlimit(0, 127, note);
    const auto safeVelocity = juce::jlimit(0.0, 1.0, static_cast<double>(velocity));
    const int count = p.unison ? numVoices : 1;
    for (int n = 0; n < count; ++n)
    {
        int index = -1;
        if (p.unison)
            index = n;
        else
        {
            for (int i = 0; i < numVoices; ++i)
                if (!voices[static_cast<size_t>(i)].oscillator.active) { index = i; break; }
            if (index < 0)
            {
                index = 0;
                for (int i = 1; i < numVoices; ++i)
                    if (voices[static_cast<size_t>(i)].oscillator.age < voices[static_cast<size_t>(index)].oscillator.age)
                        index = i;
            }
        }

        auto& voice = voices[static_cast<size_t>(index)];
        const bool glide = p.portamento > 0.002 && voice.oscillator.active;
        const double spread = p.unison ? (static_cast<double>(n) - 3.5) * 0.075 : 0.0;
        const double hz = Prism::midiToHz(static_cast<double>(note) + spread);
        voice.oscillator.start(note, safeVelocity, hz, glide);
        voice.oscillator.age = ++noteAge;
        voice.first.reset();
        voice.second.reset();
    }
}

void PluginProcessor::noteOff(int note) noexcept
{
    note = juce::jlimit(0, 127, note);
    for (auto& voice : voices)
    {
        auto& v = voice.oscillator;
        if (v.active && v.note == note && v.keyDown)
        {
            if (sustainPedal)
                v.sustained = true;
            else
                v.release();
        }
    }
}

void PluginProcessor::releaseSustained() noexcept
{
    for (auto& voice : voices)
        if (voice.oscillator.active && voice.oscillator.sustained)
            voice.oscillator.release();
}

void PluginProcessor::handleMidi(const uint8_t* bytes, int numBytes, const BlockParameters& p) noexcept
{
    if (bytes == nullptr || numBytes < 1)
        return;
    const uint8_t status = bytes[0] & 0xF0u;
    if (status == 0x80u && numBytes >= 3)
        noteOff(bytes[1] & 0x7Fu);
    else if (status == 0x90u && numBytes >= 3)
    {
        if (bytes[2] == 0)
            noteOff(bytes[1] & 0x7Fu);
        else
            noteOn(bytes[1] & 0x7Fu, static_cast<float>(bytes[2]) / 127.0f, p);
    }
    else if (status == 0xE0u && numBytes >= 3)
    {
        const int wheel = static_cast<int>(bytes[1] & 0x7Fu)
                        | (static_cast<int>(bytes[2] & 0x7Fu) << 7);
        const double normalized = (static_cast<double>(wheel) - 8192.0) / 8192.0;
        pitchBendSemitones = normalized * p.bendRange;
    }
    else if (status == 0xB0u && numBytes >= 3)
    {
        const int controller = bytes[1] & 0x7Fu;
        const int value = bytes[2] & 0x7Fu;
        if (controller == 64)
        {
            const bool down = value >= 64;
            if (sustainPedal && !down)
                releaseSustained();
            sustainPedal = down;
        }
        else if (controller == 120 || controller == 123)
        {
            sustainPedal = false;
            for (auto& voice : voices)
                voice.oscillator.release();
        }
    }
}

template <typename Sample>
void PluginProcessor::render(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi)
{
    const int totalSamples = buffer.getNumSamples();
    if (totalSamples <= 0)
        return;
    auto* outputBus = getBus(false, 0);
    if (outputBus == nullptr || !outputBus->isEnabled())
        return;

    auto output = getBusBuffer(buffer, false, 0);
    output.clear();
    const int channels = juce::jmin(2, output.getNumChannels());
    if (channels <= 0)
        return;

    auto p = readParameters();
    setFilterTypes(p.filterType);
    smCutoff.setTargetValue(p.cutoff);
    smResonance.setTargetValue(p.resonance);
    smMaster.setTargetValue(p.master);
    smWidth.setTargetValue(p.width);
    smLevelA.setTargetValue(p.oscillator.levelA);
    smLevelB.setTargetValue(p.oscillator.levelB);
    smSubLevel.setTargetValue(p.oscillator.subLevel);
    smDelayMix.setTargetValue(p.delayMix);
    chorusFloat.setMix(static_cast<float>(p.chorus));
    chorusDouble.setMix(p.chorus);

    auto midiIterator = midi.begin();
    const auto midiEnd = midi.end();
    juce::MidiMessageMetadata midiEvent;
    bool hasMidi = midiIterator != midiEnd;
    if (hasMidi)
        midiEvent = *midiIterator;

    for (int sampleIndex = 0; sampleIndex < totalSamples; ++sampleIndex)
    {
        while (hasMidi && midiEvent.samplePosition <= sampleIndex)
        {
            handleMidi(midiEvent.data, midiEvent.numBytes, p);
            ++midiIterator;
            hasMidi = midiIterator != midiEnd;
            if (hasMidi)
                midiEvent = *midiIterator;
        }

        const double lfo = nextLfoValue(p.lfoWave);
        const double lfoPitch = p.lfoTarget == 0 ? lfo * p.lfoAmount * 6.0 : 0.0;
        const double lfoFilter = p.lfoTarget == 1 ? lfo * p.lfoAmount * 2.5 : 0.0;
        const double lfoPulse = p.lfoTarget == 2 ? lfo * p.lfoAmount * 0.42 : 0.0;
        lfoPhase += p.lfoRate / sampleRate;
        if (lfoPhase >= 1.0) lfoPhase -= std::floor(lfoPhase);

        p.oscillator.levelA = smLevelA.getNextValue();
        p.oscillator.levelB = smLevelB.getNextValue();
        p.oscillator.subLevel = smSubLevel.getNextValue();
        const double cutoffBase = smCutoff.getNextValue();
        const double normalizedResonance = juce::jlimit(0.0, 1.0, smResonance.getNextValue());
        const double q = invSqrt2 * std::pow(8.0 / invSqrt2, normalizedResonance);
        const double masterGain = smMaster.getNextValue();
        const double width = smWidth.getNextValue();
        const double delayMix = smDelayMix.getNextValue();

        double left = 0.0;
        double right = 0.0;
        for (int i = 0; i < numVoices; ++i)
        {
            auto& voice = voices[static_cast<size_t>(i)];
            if (!voice.oscillator.active)
                continue;
            const auto rendered = Prism::renderVoice(voice.oscillator, p.oscillator,
                sampleRate, pitchBendSemitones, lfoPitch, lfoPulse, p.portamento);
            const double keyOffsetOctaves = (voice.oscillator.note - 60.0) / 12.0;
            const double filterOctaves = rendered.filterEnvelope * p.filterEnvAmount * 5.0
                                       + keyOffsetOctaves * p.keyTrack + lfoFilter;
            const double cutoff = juce::jlimit(20.0, sampleRate * 0.45,
                                               cutoffBase * std::exp2(juce::jlimit(-8.0, 8.0, filterOctaves)));
            voice.first.setCutoffFrequency(cutoff);
            voice.first.setResonance(q);
            voice.second.setCutoffFrequency(cutoff);
            voice.second.setResonance(q);
            double filtered = voice.first.processSample(0, safeSample(rendered.sample));
            if (p.filterType == 1)
                filtered = voice.second.processSample(0, filtered);
            filtered = safeSample(filtered);

            const double velocityGain = (1.0 - p.velocitySensitivity) + p.velocitySensitivity * voice.oscillator.velocity;
            const double unisonGain = p.unison ? 1.0 / std::sqrt(static_cast<double>(numVoices)) : 1.0;
            const double pan = (static_cast<double>(i) / static_cast<double>(numVoices - 1) * 2.0 - 1.0) * width;
            const double gainL = std::sqrt(0.5 * (1.0 - pan));
            const double gainR = std::sqrt(0.5 * (1.0 + pan));
            const double signal = filtered * velocityGain * unisonGain * masterGain;
            left += signal * gainL;
            right += signal * gainR;
        }

        left = juce::jlimit(-2.0, 2.0, safeSample(left));
        right = juce::jlimit(-2.0, 2.0, safeSample(right));

        const double delaySamples = juce::jlimit(1.0, static_cast<double>(delayMaximumSamples - 2),
                                                  p.delayTime * sampleRate);
        const double delayedL = delayLine.popSample(0, delaySamples, false);
        const double delayedR = delayLine.popSample(1, delaySamples, false);
        const double feedback = juce::jlimit(0.0, 0.92, p.delayFeedback);
        delayLine.pushSample(0, left + std::tanh(delayedR * feedback));
        delayLine.pushSample(1, right + std::tanh(delayedL * feedback));
        left += delayMix * delayedL;
        right += delayMix * delayedR;

        if (channels == 1)
            output.setSample(0, sampleIndex, static_cast<Sample>((left + right) * invSqrt2));
        else
        {
            output.setSample(0, sampleIndex, static_cast<Sample>(left));
            output.setSample(1, sampleIndex, static_cast<Sample>(right));
        }
    }

    // JUCE's native modulation effect; chunking also handles hosts that send
    // blocks larger than the prepared maximum.
    const int chunkSize = juce::jmax(1, preparedBlockSize);
    if (channels == 2)
    {
        for (int start = 0; start < totalSamples; start += chunkSize)
        {
            const int count = juce::jmin(chunkSize, totalSamples - start);
            auto block = juce::dsp::AudioBlock<Sample>(output).getSubBlock(static_cast<size_t>(start), static_cast<size_t>(count));
            if constexpr (std::is_same_v<Sample, float>)
                chorusFloat.process(juce::dsp::ProcessContextReplacing<float>(block));
            else
                chorusDouble.process(juce::dsp::ProcessContextReplacing<double>(block));
        }
    }

    for (int channel = 0; channel < channels; ++channel)
    {
        auto* data = output.getWritePointer(channel);
        for (int i = 0; i < totalSamples; ++i)
        {
            const double value = safeSample(static_cast<double>(data[i]));
            data[i] = static_cast<Sample>(juce::jlimit(-2.0, 2.0, value));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    render(buffer, midi);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    render(buffer, midi);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary(*xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml != nullptr && xml->hasTagName("PrismState"))
        apvts.replaceState(juce::ValueTree::fromXml(*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
