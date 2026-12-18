#include "PluginProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition)
    {
        ++failures;
        std::printf("[FAIL] %s\n", message);
    }
}

juce::AudioProcessorParameter* findParameter(PluginProcessor& processor, const char* id)
{
    for (auto* parameter : processor.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            if (withId->paramID == id) return parameter;
    return nullptr;
}

template <typename Sample>
double process(PluginProcessor& processor, juce::MidiBuffer& midi, int count)
{
    juce::AudioBuffer<Sample> audio(2, count);
    audio.clear();
    processor.processBlock(audio, midi);
    midi.clear();
    long double squareSum = 0.0;
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int sample = 0; sample < count; ++sample)
        {
            const double value = static_cast<double>(audio.getSample(channel, sample));
            check(std::isfinite(value), "audio output remains finite");
            check(std::abs(value) <= 2.0, "safety clamp bounds output");
            squareSum += value * value;
        }
    return std::sqrt(static_cast<double>(squareSum / (audio.getNumChannels() * count)));
}

void send(juce::MidiBuffer& midi, const juce::MidiMessage& message)
{
    midi.clear();
    midi.addEvent(message, 0);
}

void setFloat(PluginProcessor& processor, const char* id, float value)
{
    auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(findParameter(processor, id));
    if (parameter == nullptr) { check(false, id); return; }
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void setChoice(PluginProcessor& processor, const char* id, int index)
{
    auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(findParameter(processor, id));
    if (parameter == nullptr) { check(false, id); return; }
    const int last = juce::jmax(1, parameter->choices.size() - 1);
    parameter->setValueNotifyingHost(static_cast<float>(index) / last);
}

void setBool(PluginProcessor& processor, const char* id, bool value)
{
    auto* parameter = findParameter(processor, id);
    if (parameter == nullptr) { check(false, id); return; }
    parameter->setValueNotifyingHost(value ? 1.0f : 0.0f);
}

void prepareCleanVoice(PluginProcessor& processor, double sampleRate)
{
    setChoice(processor, "osc1_wave", 0);
    setChoice(processor, "osc2_wave", 0);
    setChoice(processor, "osc1_octave", 2);
    setChoice(processor, "osc2_octave", 2);
    setChoice(processor, "voice_mode", 0);
    setChoice(processor, "vco2_fm_source", 0);
    setFloat(processor, "osc1_level", 0.8f);
    setFloat(processor, "osc2_level", 0.0f);
    setFloat(processor, "osc1_coarse", 0.0f);
    setFloat(processor, "osc1_fine", 0.0f);
    setFloat(processor, "filter_cutoff", 20000.0f);
    setFloat(processor, "filter_resonance", 0.0f);
    setFloat(processor, "filter_env_amount", 0.0f);
    setFloat(processor, "filter_key_track", 0.0f);
    setFloat(processor, "amp_attack", 0.002f);
    setFloat(processor, "amp_decay", 0.02f);
    setFloat(processor, "amp_sustain", 1.0f);
    setFloat(processor, "amp_release", 0.05f);
    setFloat(processor, "filter_env_attack", 0.002f);
    setFloat(processor, "filter_env_decay", 0.02f);
    setFloat(processor, "filter_env_sustain", 0.0f);
    setFloat(processor, "filter_env_release", 0.05f);
    setFloat(processor, "lfo_vco1", 0.0f);
    setFloat(processor, "lfo_vco2", 0.0f);
    setFloat(processor, "lfo_filter", 0.0f);
    setFloat(processor, "lfo_pulse", 0.0f);
    setFloat(processor, "polymod_vco1", 0.0f);
    setFloat(processor, "polymod_vco2", 0.0f);
    setFloat(processor, "polymod_pulse", 0.0f);
    setFloat(processor, "master_volume", 0.0f);
    processor.setRateAndBufferSizeDetails(sampleRate, 512);
    processor.prepareToPlay(sampleRate, 512);
}

std::vector<double> renderSignal(PluginProcessor& processor, int totalSamples, int note, int blockSize = 512)
{
    std::vector<double> result;
    result.reserve(static_cast<size_t>(totalSamples));
    for (int offset = 0; offset < totalSamples; offset += blockSize)
    {
        const int count = juce::jmin(blockSize, totalSamples - offset);
        juce::MidiBuffer midi;
        if (offset == 0 && note >= 0)
            midi.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8) 110), 0);
        juce::AudioBuffer<float> audio(2, count);
        audio.clear();
        processor.processBlock(audio, midi);
        for (int i = 0; i < count; ++i) result.push_back(audio.getSample(0, i));
    }
    return result;
}

double rms(const std::vector<double>& signal, size_t start, size_t count)
{
    long double sum = 0.0;
    for (size_t i = start; i < start + count; ++i) sum += signal[i] * signal[i];
    return std::sqrt(static_cast<double>(sum / juce::jmax<size_t>(1, count)));
}

double maxStep(const std::vector<double>& signal)
{
    double peak = 0.0;
    for (size_t i = 1; i < signal.size(); ++i)
        peak = juce::jmax(peak, std::abs(signal[i] - signal[i - 1]));
    return peak;
}

double goertzelAmplitude(const std::vector<double>& signal, size_t start, size_t count, int bin)
{
    const double omega = 6.283185307179586 * bin / static_cast<double>(count);
    const double coefficient = 2.0 * std::cos(omega);
    double s1 = 0.0, s2 = 0.0;
    for (size_t i = 0; i < count; ++i)
    {
        const double window = 0.5 - 0.5 * std::cos(6.283185307179586 * i / (count - 1));
        const double s0 = signal[start + i] * window + coefficient * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double power = juce::jmax(0.0, s1 * s1 + s2 * s2 - coefficient * s1 * s2);
    return 4.0 * std::sqrt(power) / static_cast<double>(count);
}
}

int main()
{
    PluginProcessor processor;
    processor.setRateAndBufferSizeDetails(48000.0, 256);
    processor.prepareToPlay(48000.0, 256);
    juce::MidiBuffer midi;

    check(processor.supportsDoublePrecisionProcessing(), "double precision supported");
    check(processor.getNumPrograms() == 1 && processor.getProgramName(0) == "Default",
          "single default program is named");
    const char* required[] = {
        "osc1_wave", "osc2_wave", "osc2_sync", "filter_cutoff", "filter_resonance",
        "amp_attack", "filter_env_attack", "lfo_rate", "polymod_vco1", "vco2_fm_source",
        "voice_mode", "glide_time", "unison_detune", "master_volume"
    };
    for (const auto* id : required) check(findParameter(processor, id) != nullptr, id);

    send(midi, juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100));
    double activeRms = process<float>(processor, midi, 2048);
    check(activeRms > 1.0e-3, "MIDI note produces sound");

    send(midi, juce::MidiMessage::controllerEvent(1, 64, 127));
    process<float>(processor, midi, 256);
    send(midi, juce::MidiMessage::noteOff(1, 60));
    double sustainedRms = process<float>(processor, midi, 1024);
    check(sustainedRms > 1.0e-3, "sustain pedal holds released note");
    send(midi, juce::MidiMessage::controllerEvent(1, 64, 0));
    process<float>(processor, midi, 256);
    double releasedRms = 0.0;
    for (int i = 0; i < 32; ++i) releasedRms = process<float>(processor, midi, 256);
    check(releasedRms < 0.01, "pedal release lets voices decay");

    auto* mode = findParameter(processor, "voice_mode");
    check(mode != nullptr, "voice mode parameter exists");
    if (mode != nullptr)
    {
        for (float value : { 0.0f, 0.5f, 1.0f })
        {
            mode->setValueNotifyingHost(value);
            send(midi, juce::MidiMessage::noteOn(1, 48, (juce::uint8) 100));
            check(process<float>(processor, midi, 1024) > 1.0e-4, "poly/mono/unison mode renders audio");
            send(midi, juce::MidiMessage::controllerEvent(1, 123, 0));
            process<float>(processor, midi, 256);
            for (int i = 0; i < 20; ++i) process<float>(processor, midi, 256);
        }
    }

    // Fast repeated notes and overlapping instances must remain safe and releasable.
    for (int repeat = 0; repeat < 12; ++repeat)
    {
        send(midi, juce::MidiMessage::noteOn(1, 64, (juce::uint8) 110));
        process<float>(processor, midi, 64);
    }
    for (int repeat = 0; repeat < 12; ++repeat)
    {
        send(midi, juce::MidiMessage::noteOff(1, 64));
        process<float>(processor, midi, 64);
    }
    send(midi, juce::MidiMessage::controllerEvent(1, 123, 0));
    process<float>(processor, midi, 256);
    for (int i = 0; i < 24; ++i) process<float>(processor, midi, 256);

    // Exercise sync, the top of the resonance range, FM, modulation and unison.
    for (const auto* id : { "osc2_sync", "filter_resonance", "vco2_fm_source", "vco2_fm_amount",
                             "lfo_vco1", "lfo_vco2", "lfo_filter", "lfo_pulse",
                             "polymod_vco1", "polymod_vco2", "polymod_pulse", "unison_detune" })
    {
        auto* parameter = findParameter(processor, id);
        if (parameter != nullptr) parameter->setValueNotifyingHost(1.0f);
    }
    send(midi, juce::MidiMessage::noteOn(1, 72, (juce::uint8) 120));
    process<float>(processor, midi, 256);
    for (int i = 0; i < 12; ++i) process<float>(processor, midi, 256);
    send(midi, juce::MidiMessage::controllerEvent(1, 120, 0));
    process<float>(processor, midi, 256);

    // Verify serialization round-trip and double-precision processing.
    if (auto* cutoff = findParameter(processor, "filter_cutoff"))
    {
        cutoff->setValueNotifyingHost(0.72f);
        juce::MemoryBlock state;
        processor.getStateInformation(state);
        cutoff->setValueNotifyingHost(0.13f);
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        check(std::abs(cutoff->getValue() - 0.72f) < 0.01f, "state restores parameter values");
    }
    send(midi, juce::MidiMessage::noteOn(1, 55, (juce::uint8) 96));
    check(process<double>(processor, midi, 512) > 1.0e-5, "double-precision audio path produces sound");
    send(midi, juce::MidiMessage::allNotesOff(1));
    process<double>(processor, midi, 256);

    // Spectral check: measure folded saw partials in bins that are not true harmonics.
    PluginProcessor aliasProcessor;
    prepareCleanVoice(aliasProcessor, 44100.0);
    const auto sawSignal = renderSignal(aliasProcessor, 88200, 69);
    constexpr size_t spectrumSize = 44100;
    double fundamental = 0.0;
    for (int bin = 435; bin <= 445; ++bin)
        fundamental = juce::jmax(fundamental, goertzelAmplitude(sawSignal, spectrumSize, spectrumSize, bin));
    std::set<int> aliasBins;
    for (int harmonic = 51; harmonic <= 250; ++harmonic)
    {
        double folded = std::fmod(harmonic * 440.0, 44100.0);
        if (folded > 22050.0) folded = 44100.0 - folded;
        const int bin = juce::roundToInt(folded);
        const int nearestHarmonic = juce::roundToInt(static_cast<double>(bin) / 440.0) * 440;
        if (bin >= 60 && bin < 22050 && std::abs(bin - nearestHarmonic) > 4)
            aliasBins.insert(bin);
    }
    long double aliasPower = 0.0;
    for (const int bin : aliasBins)
    {
        const double amplitude = goertzelAmplitude(sawSignal, spectrumSize, spectrumSize, bin);
        aliasPower += amplitude * amplitude;
    }
    const double foldedAliasRatio = fundamental > 0.0
        ? std::sqrt(static_cast<double>(aliasPower)) / fundamental : 1.0;
    std::printf("[QA] saw folded-alias / fundamental ratio: %.6g (%zu bins)\n",
                foldedAliasRatio, aliasBins.size());
    check(fundamental > 1.0e-3 && foldedAliasRatio < 0.15,
          "PolyBLEP saw keeps folded-harmonic energy bounded");

    // Hard sync must materially change VCO-2 while keeping sample transitions bounded.
    PluginProcessor syncOff, syncOn;
    prepareCleanVoice(syncOff, 48000.0);
    prepareCleanVoice(syncOn, 48000.0);
    setFloat(syncOff, "osc2_level", 0.7f);
    setFloat(syncOn, "osc2_level", 0.7f);
    setBool(syncOn, "osc2_sync", true);
    const auto unsynced = renderSignal(syncOff, 8192, 60);
    const auto synced = renderSignal(syncOn, 8192, 60);
    long double syncDifference = 0.0;
    for (size_t i = 512; i < synced.size(); ++i)
    {
        const double difference = synced[i] - unsynced[i];
        syncDifference += difference * difference;
    }
    const double syncDiffRms = std::sqrt(static_cast<double>(syncDifference / (synced.size() - 512)));
    const double syncPeakStep = maxStep(synced);
    std::printf("[QA] hard-sync delta RMS %.5f, max sample step %.5f\n", syncDiffRms, syncPeakStep);
    check(syncDiffRms > 1.0e-4, "hard sync changes the oscillator signal");
    check(syncPeakStep < 1.0, "hard-sync BLEP keeps transitions bounded");

    // With the VCA held open, remove oscillator drive and verify resonant filter ringing persists.
    PluginProcessor resonator;
    prepareCleanVoice(resonator, 48000.0);
    setFloat(resonator, "filter_cutoff", 900.0f);
    setFloat(resonator, "filter_resonance", 1.0f);
    renderSignal(resonator, 12000, 60);
    setFloat(resonator, "osc1_level", 0.0f);
    const auto ringTail = renderSignal(resonator, 48000, -1);
    const double ringRms = rms(ringTail, 24000, 12000);
    std::printf("[QA] high-resonance ring RMS after drive removal: %.6f\n", ringRms);
    check(ringRms > 1.0e-5, "high resonance sustains filter ringing after excitation");

    // Steal a voice from a full six-note chord and measure the boundary transient.
    PluginProcessor stealing;
    prepareCleanVoice(stealing, 48000.0);
    juce::MidiBuffer chordMidi;
    for (int i = 0; i < 6; ++i)
        chordMidi.addEvent(juce::MidiMessage::noteOn(1, 48 + i * 3, (juce::uint8) 110), i * 256);
    juce::AudioBuffer<float> chordAudio(2, 1536);
    stealing.processBlock(chordAudio, chordMidi);
    std::vector<double> stealSignal;
    stealSignal.reserve(4096);
    for (int i = 0; i < chordAudio.getNumSamples(); ++i) stealSignal.push_back(chordAudio.getSample(0, i));
    for (int block = 0; block < 4; ++block)
    {
        juce::MidiBuffer noMidi;
        juce::AudioBuffer<float> audio(2, 512);
        stealing.processBlock(audio, noMidi);
        for (int i = 0; i < audio.getNumSamples(); ++i) stealSignal.push_back(audio.getSample(0, i));
    }
    juce::MidiBuffer stealMidi;
    stealMidi.addEvent(juce::MidiMessage::noteOn(1, 84, (juce::uint8) 120), 0);
    juce::AudioBuffer<float> stolenAudio(2, 512);
    stealing.processBlock(stolenAudio, stealMidi);
    for (int i = 0; i < stolenAudio.getNumSamples(); ++i) stealSignal.push_back(stolenAudio.getSample(0, i));
    const double stealStep = maxStep(stealSignal);
    std::printf("[QA] max adjacent-sample step across voice steal: %.5f\n", stealStep);
    check(stealStep < 0.75, "quietest-voice stealing avoids a large discontinuity");

    // Fixed-cost unison CPU smoke benchmark; report ratio against real time.
    PluginProcessor cpuSynth;
    prepareCleanVoice(cpuSynth, 48000.0);
    setChoice(cpuSynth, "voice_mode", 2);
    setFloat(cpuSynth, "osc2_level", 0.7f);
    juce::MidiBuffer cpuMidi;
    cpuMidi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 110), 0);
    juce::AudioBuffer<float> cpuBlock(2, 512);
    const auto cpuStart = std::chrono::steady_clock::now();
    const int cpuBlocks = 188; // approximately two seconds at 48 kHz
    for (int block = 0; block < cpuBlocks; ++block)
    {
        cpuBlock.clear();
        cpuSynth.processBlock(cpuBlock, cpuMidi);
        cpuMidi.clear();
    }
    const double cpuSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - cpuStart).count();
    const double realtimeRatio = cpuSeconds / (cpuBlocks * 512.0 / 48000.0);
    std::printf("[QA] six-voice unison processing: %.3f x real-time\n", realtimeRatio);
    check(realtimeRatio < 8.0, "six-voice unison CPU smoke limit");

    processor.releaseResources();
    std::printf("HELIOS headless suite: %s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
