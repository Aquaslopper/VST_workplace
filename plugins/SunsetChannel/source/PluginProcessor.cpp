#include "PluginProcessor.h"
#include "SunsetChannelEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <memory>

namespace
{
juce::String percentText(float value) { return juce::String(value, 1) + " %"; }

juce::String msText(float value)
{
    if (value < 10.0f) return juce::String(value, 1) + " ms";
    return juce::String(juce::roundToInt(value)) + " ms";
}

juce::String hzText(float value)
{
    if (value >= 1000.0f) return juce::String(value / 1000.0f, 2) + " kHz";
    return juce::String(juce::roundToInt(value)) + " Hz";
}

template <typename T>
constexpr int ringMask(T capacity)
{
    return static_cast<int>(capacity) - 1;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto addFloat = [&](juce::AudioProcessorParameterGroup& group, Param index, const char* id, const char* name,
                        juce::NormalisableRange<float> range, float initial,
                        const std::function<juce::String(float, int)>& text)
    {
        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
                                                             std::move(range), initial,
                                                             juce::AudioParameterFloatAttributes().withStringFromValueFunction(text));
        params[index] = p.get();
        group.addChild(std::move(p));
    };

    auto tuner = std::make_unique<Group>("tuner", "TUNER", "|");
    {
        juce::StringArray stationChoices;
        for (const char* name : stationNames)
            stationChoices.add(name);
        auto choice = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("channel", 1), "Station", stationChoices, 0);
        params[channel] = choice.get();
        tuner->addChild(std::move(choice));

        auto ratio = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("fm_ratio", 1), "Mod Ratio",
            juce::StringArray { "1:2", "1:1", "2:1", "3:1", "7:1", "14:1" }, 5);
        params[fmRatio] = ratio.get();
        tuner->addChild(std::move(ratio));

        addFloat(*tuner, fmAmount, "fm_amount", "Tine Amount", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 45.0f,
                 [](float v, int) { return percentText(v); });
        auto decayRange = juce::NormalisableRange<float>(10.0f, 2000.0f, 1.0f);
        decayRange.setSkewForCentre(200.0f);
        addFloat(*tuner, fmDecay, "fm_decay", "Tine Decay", decayRange, 240.0f, [](float v, int) { return msText(v); });
    }
    addParameterGroup(std::move(tuner));

    auto filterGroup = std::make_unique<Group>("filter", "FILTER", "|");
    {
        auto cutoffRange = juce::NormalisableRange<float>(40.0f, 16000.0f, 1.0f);
        cutoffRange.setSkewForCentre(800.0f);
        addFloat(*filterGroup, cutoff, "cutoff", "Cutoff", cutoffRange, 12000.0f, [](float v, int) { return hzText(v); });
        auto resonanceRange = juce::NormalisableRange<float>(0.71f, 8.0f, 0.01f);
        resonanceRange.setSkewForCentre(1.5f);
        addFloat(*filterGroup, resonance, "resonance", "Resonance", resonanceRange, 0.71f,
                 [](float v, int) { return juce::String(v, 2); });
        addFloat(*filterGroup, envAmount, "env_amount", "Env Amount", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 25.0f,
                 [](float v, int) { return percentText(v); });
        addFloat(*filterGroup, detune, "detune", "Detune", juce::NormalisableRange<float>(0.0f, 50.0f, 0.1f), 0.0f,
                 [](float v, int) { return juce::String(v, 1) + " ct"; });
    }
    addParameterGroup(std::move(filterGroup));

    auto ampGroup = std::make_unique<Group>("amp", "AMPLIFIER", "|");
    {
        auto attackRange = juce::NormalisableRange<float>(0.5f, 5000.0f, 0.1f);
        attackRange.setSkewForCentre(60.0f);
        addFloat(*ampGroup, attack, "attack", "Attack", attackRange, 3.0f, [](float v, int) { return msText(v); });
        auto decayRange = juce::NormalisableRange<float>(5.0f, 5000.0f, 0.1f);
        decayRange.setSkewForCentre(300.0f);
        addFloat(*ampGroup, decay, "decay", "Decay", decayRange, 400.0f, [](float v, int) { return msText(v); });
        addFloat(*ampGroup, sustain, "sustain", "Sustain", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 70.0f,
                 [](float v, int) { return percentText(v); });
        auto releaseRange = juce::NormalisableRange<float>(5.0f, 8000.0f, 0.1f);
        releaseRange.setSkewForCentre(400.0f);
        addFloat(*ampGroup, release, "release", "Release", releaseRange, 600.0f, [](float v, int) { return msText(v); });
    }
    addParameterGroup(std::move(ampGroup));

    auto ambienceGroup = std::make_unique<Group>("ambience", "AMBIENCE", "|");
    {
        auto rateRange = juce::NormalisableRange<float>(0.05f, 10.0f, 0.01f);
        rateRange.setSkewForCentre(1.0f);
        addFloat(*ambienceGroup, chorusRate, "chorus_rate", "Chorus Rate", rateRange, 0.6f,
                 [](float v, int) { return juce::String(v, 2) + " Hz"; });
        addFloat(*ambienceGroup, chorusDepth, "chorus_depth", "Chorus Depth", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f),
                 35.0f, [](float v, int) { return percentText(v); });
        addFloat(*ambienceGroup, chorusMix, "chorus_mix", "Chorus Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 40.0f,
                 [](float v, int) { return percentText(v); });
        addFloat(*ambienceGroup, reverbMix, "reverb_mix", "Reverb Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 15.0f,
                 [](float v, int) { return percentText(v); });
        addFloat(*ambienceGroup, master, "master", "Master", juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), 0.0f,
                 [](float v, int) { return juce::String(v, 1) + " dB"; });
    }
    addParameterGroup(std::move(ambienceGroup));

    synth.addSound(new sunset::Sound());
    for (int i = 0; i < sunset::voiceCount; ++i)
    {
        auto voice = std::make_unique<sunset::Voice>(tables);
        voice->setSnapshot(&currentSnapshot);
        synth.addVoice(voice.release());
    }

    // Defensive defaults so a host that renders before prepareToPlay still
    // gets fully prepared voices and buffers (real prepareToPlay overrides).
    synth.setCurrentPlaybackSampleRate(44100.0);
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* sunsetVoice = dynamic_cast<sunset::Voice*>(synth.getVoice(i)))
            sunsetVoice->prepare(44100.0);
    const juce::dsp::ProcessSpec defaultSpec { 44100.0, 512u, 2u };
    masterChain.get<0>().prepare(defaultSpec);
    masterChain.get<1>().prepare(defaultSpec);
    masterChain.get<2>().prepare(defaultSpec);
    masterChain.get<2>().setRampDurationSeconds(0.05);
    masterChain.get<2>().setGainDecibels(0.0f);
    doubleBridge.setSize(2, 2048);
    doubleBridge.clear();

    masterChain.get<0>().setCentreDelay(25.0f);
    masterChain.get<0>().setFeedback(0.15f);
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    preparedMaxBlock = juce::jmax(1, samplesPerBlock);
    synth.setCurrentPlaybackSampleRate(sampleRate);
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* sunsetVoice = dynamic_cast<sunset::Voice*>(synth.getVoice(i)))
            sunsetVoice->prepare(sampleRate);

    const auto maxBlock = static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock));
    juce::dsp::ProcessSpec spec { sampleRate, maxBlock, 2 };
    masterChain.get<0>().prepare(spec);
    masterChain.get<0>().reset();
    masterChain.get<1>().prepare(spec);
    masterChain.get<1>().reset();
    masterChain.get<2>().prepare(spec);
    masterChain.get<2>().reset();
    masterChain.get<2>().setRampDurationSeconds(0.05);
    masterChain.get<2>().setGainDecibels(masterValue());

    reverbWet.reset(sampleRate, 0.08);
    reverbWet.setCurrentAndTargetValue(reverbMixValue() / 100.0f);

    chorusRateSmooth.reset(sampleRate, 0.05);
    chorusRateSmooth.setCurrentAndTargetValue(static_cast<const juce::AudioParameterFloat&>(*params[chorusRate]).get());
    chorusDepthSmooth.reset(sampleRate, 0.05);
    chorusDepthSmooth.setCurrentAndTargetValue(static_cast<const juce::AudioParameterFloat&>(*params[chorusDepth]).get() / 100.0f);
    chorusMixSmooth.reset(sampleRate, 0.05);
    chorusMixSmooth.setCurrentAndTargetValue(static_cast<const juce::AudioParameterFloat&>(*params[chorusMix]).get() / 100.0f);

    doubleBridge.setSize(2, juce::jmax(2048, samplesPerBlock));
    doubleBridge.clear();
    scratchMidi.ensureSize(4096);

    scopeWrite.store(0, std::memory_order_relaxed);
    scopeRead = 0;
    uiNoteWrite.store(0, std::memory_order_relaxed);
    uiNoteRead = 0;
    hostNoteWrite.store(0, std::memory_order_relaxed);
    hostNoteRead = 0;
}

void PluginProcessor::reset()
{
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* sunsetVoice = dynamic_cast<sunset::Voice*>(synth.getVoice(i)))
            sunsetVoice->resetState();
    masterChain.get<0>().reset();
    masterChain.get<1>().reset();
    masterChain.get<2>().reset();
    scopeWrite.store(0, std::memory_order_relaxed);
    scopeRead = 0;
    uiNoteWrite.store(0, std::memory_order_relaxed);
    uiNoteRead = 0;
    hostNoteWrite.store(0, std::memory_order_relaxed);
    hostNoteRead = 0;
    activeVoices.store(0, std::memory_order_relaxed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
           && layouts.getMainInputChannelSet().isDisabled();
}

float PluginProcessor::masterValue() const
{
    return static_cast<const juce::AudioParameterFloat&>(*params[master]).get();
}

float PluginProcessor::reverbMixValue() const
{
    return static_cast<const juce::AudioParameterFloat&>(*params[reverbMix]).get();
}

sunset::Snapshot PluginProcessor::snapshot() const noexcept
{
    sunset::Snapshot s;
    const auto choiceIndex = [](const juce::AudioProcessorParameter& p, int count)
    {
        return juce::jlimit(0, count - 1, juce::roundToInt(p.getValue() * float(count - 1)));
    };
    s.station = choiceIndex(*params[channel], stationCount);
    s.fmRatio = choiceIndex(*params[fmRatio], 6);
    const auto value = [this](Param index)
    {
        return static_cast<const juce::AudioParameterFloat&>(*params[index]).get();
    };
    s.fmAmount = value(fmAmount) / 100.0f;
    s.fmDecayMs = value(fmDecay);
    s.cutoffHz = value(cutoff);
    s.resonance = value(resonance);
    s.envAmount = value(envAmount) / 100.0f;
    s.detuneCents = value(detune);
    s.attackMs = value(attack);
    s.decayMs = value(decay);
    s.sustain = value(sustain) / 100.0f;
    s.releaseMs = value(release);
    return s;
}

void PluginProcessor::pushUiNote(int note, bool isOn, int velocity)
{
    const int write = uiNoteWrite.load(std::memory_order_relaxed);
    const int next = (write + 1) & ringMask(noteRingCapacity);
    if (next == uiNoteRead) return; // full: audio thread is the reader, dropping is safe
    uiNoteRing[static_cast<size_t>(write)] = { static_cast<std::int8_t>(note),
                                               static_cast<std::int8_t>(velocity),
                                               static_cast<std::int8_t>(isOn ? 1 : 0) };
    uiNoteWrite.store(next, std::memory_order_release);
}

bool PluginProcessor::popHostNote(int& note, bool& isOn)
{
    const int write = hostNoteWrite.load(std::memory_order_acquire);
    if (hostNoteRead == write) return false;
    const auto& event = hostNoteRing[static_cast<size_t>(hostNoteRead)];
    note = event.note;
    isOn = event.isOn != 0;
    hostNoteRead = (hostNoteRead + 1) & ringMask(hostRingCapacity);
    return true;
}

bool PluginProcessor::popScopeSample(float& left, float& right)
{
    const int write = scopeWrite.load(std::memory_order_acquire);
    if (scopeRead == write) return false;
    left = scopeLeft[static_cast<size_t>(scopeRead)];
    right = scopeRight[static_cast<size_t>(scopeRead)];
    scopeRead = (scopeRead + 1) & ringMask(scopeCapacity);
    return true;
}

void PluginProcessor::pushHostNote(int note, bool isOn)
{
    const int write = hostNoteWrite.load(std::memory_order_relaxed);
    const int next = (write + 1) & ringMask(hostRingCapacity);
    if (next == hostNoteRead) return;
    hostNoteRing[static_cast<size_t>(write)] = { static_cast<std::int8_t>(note), 0,
                                                 static_cast<std::int8_t>(isOn ? 1 : 0) };
    hostNoteWrite.store(next, std::memory_order_release);
}

void PluginProcessor::renderScope(const juce::AudioBuffer<float>& buffer)
{
    const auto* left = buffer.getReadPointer(0);
    const auto* right = buffer.getNumChannels() > 1 ? buffer.getReadPointer(1) : nullptr;
    const int numSamples = buffer.getNumSamples();
    const int read = scopeRead;
    int write = scopeWrite.load(std::memory_order_relaxed);
    for (int i = 0; i < numSamples; i += 4)
    {
        const int next = (write + 1) & ringMask(scopeCapacity);
        if (next == read) break;
        scopeLeft[static_cast<size_t>(write)] = left[i];
        scopeRight[static_cast<size_t>(write)] = right != nullptr ? right[i] : left[i];
        write = next;
    }
    scopeWrite.store(write, std::memory_order_release);
}

template <typename Sample>
void PluginProcessor::render(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();

    for (auto i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0 || !(getBus(false, 0) != nullptr && getBus(false, 0)->isEnabled()))
        return;

    // MIDI -> keyboard visuals (drained on the message thread only).
    for (const auto metadata : midiMessages)
    {
        const auto message = metadata.getMessage();
        if (message.isNoteOn())
            pushHostNote(message.getNoteNumber(), true);
        else if (message.isNoteOff())
            pushHostNote(message.getNoteNumber(), false);
    }

    // Per-block parameter snapshot; voices read it on this same thread.
    currentSnapshot = snapshot();

    // UI keyboard events (lock-free ring) -> synthesiser.
    while (uiNoteRead != uiNoteWrite.load(std::memory_order_acquire))
    {
        const auto& event = uiNoteRing[static_cast<size_t>(uiNoteRead)];
        if (event.isOn != 0)
            synth.noteOn(1, event.note, static_cast<float>(event.velocity) / 127.0f);
        else
            synth.noteOff(1, event.note, 1.0f, true);
        uiNoteRead = (uiNoteRead + 1) & ringMask(noteRingCapacity);
    }

    // Chunk to the prepared block size: hosts may deliver larger blocks than
    // they announced, and the JUCE master chain is sized for maxBlock.
    for (int start = 0; start < numSamples;)
    {
        const int chunk = juce::jmin(preparedMaxBlock, numSamples - start);

        // Slice the host MIDI for this chunk (capped so a hostile stream
        // cannot grow the storage on the audio thread).
        scratchMidi.clear();
        int events = 0;
        for (const auto metadata : midiMessages)
        {
            if (metadata.samplePosition < start) continue;
            if (metadata.samplePosition >= start + chunk) break;
            if (++events > 1024) break;
            scratchMidi.addEvent(metadata.data, metadata.numBytes, metadata.samplePosition - start);
        }

        if (buffer.getNumChannels() < 1)
        {
            start += chunk;
            continue;
        }

        if constexpr (std::is_same_v<Sample, float>)
        {
            float* channels[2] = { buffer.getWritePointer(0, start),
                                   buffer.getNumChannels() > 1 ? buffer.getWritePointer(1, start)
                                                               : buffer.getWritePointer(0, start) };
            juce::AudioBuffer<float> view(channels, 2, chunk);
            synth.renderNextBlock(view, scratchMidi, 0, chunk);
            applyMasterChain(view, chunk);
        }
        else
        {
            // The JUCE master chain is float; run it on the preallocated
            // bridge, then widen back into the host buffer.
            float* bridgeChannels[2] = { doubleBridge.getWritePointer(0),
                                         doubleBridge.getWritePointer(1) };
            juce::AudioBuffer<float> bridgeView(bridgeChannels, 2, chunk);
            bridgeView.clear();

            synth.renderNextBlock(bridgeView, scratchMidi, 0, chunk);
            applyMasterChain(bridgeView, chunk);

            auto* outL = buffer.getWritePointer(0, start);
            auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1, start) : nullptr;
            const auto* inL = bridgeView.getReadPointer(0);
            const auto* inR = bridgeView.getReadPointer(1);
            for (int i = 0; i < chunk; ++i)
            {
                outL[i] = static_cast<Sample>(inL[i]);
                if (outR != nullptr) outR[i] = static_cast<Sample>(inR[i]);
            }
        }

        start += chunk;
    }

    int playing = 0;
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (synth.getVoice(i)->isVoiceActive())
            ++playing;
    activeVoices.store(playing, std::memory_order_relaxed);
}

void PluginProcessor::applyMasterChain(juce::AudioBuffer<float>& buffer, int numSamples)
{
    juce::AudioBuffer<float> scopedView(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), numSamples);

    auto& chorus = masterChain.get<0>();
    const auto value = [this](Param index)
    {
        return static_cast<const juce::AudioParameterFloat&>(*params[index]).get();
    };
    chorusRateSmooth.setTargetValue(value(chorusRate));
    chorusDepthSmooth.setTargetValue(value(chorusDepth) / 100.0f);
    chorusMixSmooth.setTargetValue(value(chorusMix) / 100.0f);
    chorus.setRate(chorusRateSmooth.getNextValue());
    chorus.setDepth(chorusDepthSmooth.getNextValue());
    chorus.setMix(chorusMixSmooth.getNextValue());

    auto& reverb = masterChain.get<1>();
    juce::dsp::Reverb::Parameters reverbParams;
    reverbParams.roomSize = 0.5f;
    reverbParams.damping = 0.5f;
    reverbParams.width = 1.0f;
    reverbParams.freezeMode = 0.0f;
    reverbParams.dryLevel = 1.0f;
    reverbWet.setTargetValue(value(reverbMix) / 100.0f);
    reverbParams.wetLevel = static_cast<float>(reverbWet.getNextValue());
    reverb.setParameters(reverbParams);

    masterChain.get<2>().setGainDecibels(value(master));

    juce::dsp::AudioBlock<float> block(scopedView);
    juce::dsp::ProcessContextReplacing<float> context(block);
    masterChain.process(context);

    // Final output safety guard [-2, +2] (+6 dBFS) per AGENTS.md §7.
    for (int channelIndex = 0; channelIndex < scopedView.getNumChannels(); ++channelIndex)
    {
        auto* samples = scopedView.getWritePointer(channelIndex);
        for (int i = 0; i < numSamples; ++i)
        {
            const float v = samples[i];
            if (!(v >= -2.0f && v <= 2.0f))
                samples[i] = v > 0.0f ? 2.0f : -2.0f;
        }
    }
    renderScope(scopedView);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    render(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    render(buffer, midiMessages);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("sunsetchannel84");
    for (auto* p : params)
        xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int bytes)
{
    if (data == nullptr || bytes <= 0) return;
    const auto xml = getXmlFromBinary(data, bytes);
    if (!xml || !xml->hasTagName("sunsetchannel84")) return;
    for (auto* p : params)
    {
        if (p == nullptr || !xml->hasAttribute(p->paramID)) continue;
        const double value = xml->getDoubleAttribute(p->paramID);
        if (value >= 0.0 && value <= 1.0)
            p->setValueNotifyingHost(static_cast<float>(value));
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new Editor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
