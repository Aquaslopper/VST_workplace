#include "PluginProcessor.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>

namespace
{
void check(bool valid, const char* message)
{
    if (!valid) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}

template <typename T>
double inspect(const juce::AudioBuffer<T>& b, int begin = 0, int end = -1)
{
    if (end < 0) end = b.getNumSamples();
    double peak = 0;
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int s = begin; s < end; ++s)
        {
            const auto x = b.getSample(c, s);
            check(std::isfinite(x) && std::abs(x) <= 2, "nonfinite or unsafe output");
            peak = std::max(peak, static_cast<double>(std::abs(x)));
        }
    return peak;
}

template <typename T>
void exercise(GrainCurrentProcessor& p, int channels, double rate)
{
    using P = GrainCurrentProcessor;
    auto layout = p.getBusesLayout();
    layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    check(p.setBusesLayout(layout), "output layout rejected");
    p.prepareToPlay(rate, 64);
    juce::AudioBuffer<T> empty(channels, 0), block(channels, 1024);
    juce::MidiBuffer midi;
    p.processBlock(empty, midi);
    juce::AudioBuffer<T> mismatched(channels + 1, 8);
    for (int c = 0; c < mismatched.getNumChannels(); ++c) mismatched.setSample(c, 0, static_cast<T>(0.5));
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
    p.processBlock(mismatched, midi);
    check(inspect(mismatched) == 0 && p.getActiveVoices() == 0, "invalid output layout was rendered");
    midi.clear();
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 15);
    p.processBlock(block, midi);
    check(inspect(block, 0, 15) == 0, "note began before MIDI offset");
    check(inspect(block, 15) > 0.0001, "note failed to sound");
    midi.clear();
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 1);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 4);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 0), 23);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 128);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 15);
    p.processBlock(block, midi);
    check(inspect(block) > 0.0001, "pitch bend under sustain rendered silence");
    midi.clear();
    for (int i = 0; i < 100; ++i) p.processBlock(block, midi);
    check(inspect(block) > 0.0001, "sustain pedal lost note");
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
    p.processBlock(block, midi);
    midi.clear();
    for (int i = 0; i < 100; ++i) p.processBlock(block, midi);
    check(inspect(block) == 0, "release did not reach silence");
    p.audition(53, 0.8f);
    p.processBlock(block, midi);
    check(inspect(block) > 0.0001, "editor audition FIFO did not render");
    for (int i = 0; i < 300; ++i) p.audition(53, 0);
    p.processBlock(block, midi);
    check(inspect(block) == 0, "audition overflow did not clear preview voices");
    for (int i = 0; i < 32; ++i) midi.addEvent(juce::MidiMessage::noteOn(2, 39 + i, 1.0f), i);
    p.processBlock(block, midi);
    check(inspect(block) > 0.0001, "polyphony/stealing produced silence");
    check(p.getActiveVoices() == P::defaultVoices, "default polyphony was not six");
    auto& cap = p.parameter(P::polyphony);
    cap.setValueNotifyingHost(cap.convertTo0to1(1)); // Choice index one = two voices.
    midi.clear();
    p.processBlock(block, midi);
    check(p.getActiveVoices() == 2 && inspect(block) > 0.0001, "lowering polyphony under load failed");
    cap.setValueNotifyingHost(1.0f);
    for (int i = 0; i < 24; ++i) midi.addEvent(juce::MidiMessage::noteOn(2, 43 + i, 1.0f), i);
    p.processBlock(block, midi);
    check(p.getActiveVoices() == P::maxVoices, "raised polyphony did not reach sixteen");
    midi.clear();
    std::mt19937 rng(314);
    std::uniform_real_distribution<float> norm(0, 1);
    for (int j = 0; j < 60; ++j)
    {
        for (int i = 0; i < P::count; ++i) p.parameter(i).setValueNotifyingHost(norm(rng));
        p.processBlock(block, midi);
        inspect(block);
        check(p.getActiveVoices() <= 1 + juce::roundToInt(cap.convertFrom0to1(cap.getValue())), "automation exceeded hard voice cap");
    }
    midi.addEvent(juce::MidiMessage::controllerEvent(2, 120, 0), 0);
    p.processBlock(block, midi);
    check(inspect(block) == 0, "all sound off did not clear channel");
}

void exerciseTopology(GrainCurrentProcessor& p, const juce::MemoryBlock& initial)
{
    using P = GrainCurrentProcessor;
    auto& route = p.parameter(P::route);
    auto& mode = p.parameter(P::filterA + P::mode);
    auto& resonance = p.parameter(P::filterA + P::resonance);
    constexpr double minQ = 0.7071067811865476;
    for (const auto base : {P::filterA, P::filterB})
    {
        auto& q = p.parameter(base + P::resonance);
        check(q.getDefaultValue() == 0, "resonance default is not Butterworth");
        for (float n : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
        {
            const auto expected = minQ * std::pow(8.0 / minQ, n);
            check(std::abs(q.convertFrom0to1(n) - expected) < 0.00001, "resonance mapping is not exponential");
            check(std::abs(q.convertTo0to1(static_cast<float>(expected)) - n) < 0.00001, "Q conversion does not round-trip");
        }
    }
    juce::AudioBuffer<float> block(1, 2048);
    juce::MidiBuffer note;
    note.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
    std::array<float, 2048> reference {};
    const auto set = [](juce::RangedAudioParameter& parameter, float v)
    {
        parameter.setValueNotifyingHost(parameter.convertTo0to1(v));
    };
    p.setStateInformation(initial.getData(), static_cast<int>(initial.getSize()));
    set(resonance, 4.8f);
    for (int filter = 0; filter < 6; ++filter)
    {
        set(mode, static_cast<float>(filter));
        p.prepareToPlay(48000, 64);
        p.processBlock(block, note);
        check(inspect(block) > 0.00001, "filter mode rendered silence");
        if (filter == 0) std::copy_n(block.getReadPointer(0), reference.size(), reference.data());
        else
        {
            double difference = 0;
            for (size_t s = 0; s < reference.size(); ++s) difference += std::abs(reference[s] - block.getReadPointer(0)[s]);
            check(difference > 0.001, "filter mode failed to change output");
        }
    }
    set(mode, 0);
    for (int r = 0; r < 8; ++r)
    {
        set(route, static_cast<float>(r));
        p.prepareToPlay(48000, 64);
        p.processBlock(block, note);
        check(inspect(block) > 0.00001, "routing mode rendered silence");
    }
    auto xml = juce::AudioProcessor::getXmlFromBinary(initial.getData(), static_cast<int>(initial.getSize()));
    check(xml != nullptr, "missing initial state");
    xml->removeAttribute("routeSchema");
    xml->removeAttribute("resonanceSchema");
    xml->setAttribute(resonance.getParameterID(), 1.0); // Old endpoint Q = 5.

    xml->setAttribute(route.getParameterID(), 1.0); // Old third route: A feeds B.
    xml->setAttribute(mode.getParameterID(), 0.5); // Old second filter: band-pass.
    juce::MemoryBlock legacy;
    juce::AudioProcessor::copyXmlToBinary(*xml, legacy);
    p.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
    check(juce::roundToInt(route.convertFrom0to1(route.getValue())) == 2, "legacy route not preserved");
    check(juce::roundToInt(mode.convertFrom0to1(mode.getValue())) == 1, "legacy filter mode not preserved");
    check(std::abs(resonance.convertFrom0to1(resonance.getValue()) - 5.0f) < 0.00001f, "legacy Q not preserved");
}

void renderDemo(GrainCurrentProcessor& p, const char* path)
{
    using P = GrainCurrentProcessor;
    constexpr int rate = 44100, blockSize = 441, blockCount = 1200;
    constexpr int waveBytes = 4 * blockSize * blockCount;
    auto layout = p.getBusesLayout();
    layout.getChannelSet(false, 0) = juce::AudioChannelSet::stereo();
    check(p.setBusesLayout(layout), "demo layout rejected");
    std::ofstream wave(path, std::ios::binary);
    check(static_cast<bool>(wave), "demo output could not be opened");
    const auto word = [&](uint32_t x, int bytes)
    {
        for (int i = 0; i < bytes; ++i) wave.put(static_cast<char>((x >> (8 * i)) & 255));
    };
    wave << "RIFF"; word(waveBytes + 36, 4); wave << "WAVEfmt ";
    word(16, 4); word(1, 2); word(2, 2); word(rate, 4); word(rate * 4, 4);
    word(4, 2); word(16, 2); wave << "data"; word(waveBytes, 4);
    const auto set = [&](int i, float v)
    {
        auto& parameter = p.parameter(i);
        parameter.setValueNotifyingHost(parameter.convertTo0to1(v));
    };
    juce::MemoryBlock initial;
    p.getStateInformation(initial);
    juce::AudioBuffer<float> audio(2, blockSize);
    juce::MidiBuffer midi;
    double maxPeak = 0;
    for (int j = 0; j < blockCount; ++j)
    {
        const auto patch = j / 400, tick = j % 400;
        midi.clear();
        if (tick == 0)
        {
            p.setStateInformation(initial.getData(), static_cast<int>(initial.getSize()));
            if (patch == 1)
            {
                set(P::oscA + P::table, 1); set(P::oscB + P::table, 2);
                set(P::oscA + P::motion, 1.05f); set(P::oscB + P::motion, -0.48f);
                set(P::oscB + P::shift, 7); set(P::modA + P::third, 51);
                set(P::modA + P::second, 42); set(P::modB + P::third, 45);
                set(P::filterA + P::mode, 1); set(P::filterA + P::resonance, 2.1f);
            }
            else if (patch == 2)
            {
                set(P::oscA + P::table, 3); set(P::oscB + P::table, 1);
                set(P::oscA + P::attack, 4); set(P::oscB + P::attack, 7);
                set(P::oscA + P::sustain, 21); set(P::oscB + P::sustain, 15);
                set(P::oscA + P::release, 185); set(P::oscB + P::release, 155);
                set(P::oscB + P::tune, 12); set(P::route, 1); set(P::drive, 12);
                set(P::shapeMode, 2); set(P::filterA + P::cutoff, 1650);
                set(P::envAttack, 10); set(P::envAmount, 33);
            }
            p.prepareToPlay(rate, blockSize);
        }
        if (patch < 2)
        {
            constexpr std::array chord {48, 55, 60, 63, 67};
            for (size_t k = 0; k < chord.size(); ++k)
            {
                if (tick == 12 + static_cast<int>(k) * 9) midi.addEvent(juce::MidiMessage::noteOn(1, chord[k], 0.85f), 0);
                if (tick == 260 + static_cast<int>(k) * 4) midi.addEvent(juce::MidiMessage::noteOff(1, chord[k]), 0);
            }
        }
        else
        {
            constexpr std::array line {43, 55, 62, 58, 46, 58, 65, 60, 48, 60, 67, 62};
            if (tick >= 12 && tick < 12 + 27 * static_cast<int>(line.size()))
            {
                const auto n = (tick - 12) / 27, offset = (tick - 12) % 27;
                if (offset == 0) midi.addEvent(juce::MidiMessage::noteOn(1, line[n], 0.86f), 0);
                if (offset == 14) midi.addEvent(juce::MidiMessage::noteOff(1, line[n]), 0);
            }
        }
        p.processBlock(audio, midi);
        maxPeak = std::max(maxPeak, inspect(audio));
        for (int sample = 0; sample < blockSize; ++sample)
            for (int c = 0; c < 2; ++c)
                word(static_cast<uint16_t>(juce::roundToInt(juce::jlimit(-1.0f, 1.0f, audio.getSample(c, sample)) * 32767)), 2);
    }
    check(static_cast<bool>(wave), "demo output failed");
    std::printf("Processor demo rendered: peak %.4f (linear)\n", maxPeak);
}

}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    auto synth = std::make_unique<GrainCurrentProcessor>();
    juce::MemoryBlock initial;
    synth->getStateInformation(initial);
    exercise<float>(*synth, 2, 44100);
    synth->setStateInformation(initial.getData(), static_cast<int>(initial.getSize()));
    exercise<double>(*synth, 1, 96000);
    exerciseTopology(*synth, initial);
    auto& route = synth->parameter(GrainCurrentProcessor::route);
    route.setValueNotifyingHost(1.0f);
    juce::MemoryBlock save;
    synth->getStateInformation(save);
    route.setValueNotifyingHost(0.0f);
    synth->setStateInformation(save.getData(), static_cast<int>(save.getSize()));
    check(route.getValue() == 1.0f, "routing state did not persist");
    auto& poly = synth->parameter(GrainCurrentProcessor::polyphony);
    auto legacy = juce::AudioProcessor::getXmlFromBinary(save.getData(), static_cast<int>(save.getSize()));
    check(legacy != nullptr, "saved state is not valid XML");
    legacy->removeAttribute(poly.getParameterID());
    juce::MemoryBlock legacyBlob;
    juce::AudioProcessor::copyXmlToBinary(*legacy, legacyBlob);
    poly.setValueNotifyingHost(1.0f);
    synth->setStateInformation(legacyBlob.getData(), static_cast<int>(legacyBlob.getSize()));
    check(juce::roundToInt(poly.convertFrom0to1(poly.getValue())) + 1 == GrainCurrentProcessor::defaultVoices,
          "older/missing polyphony state did not default to six");
    if (argc > 2)
    {
        synth->setStateInformation(initial.getData(), static_cast<int>(initial.getSize()));
        renderDemo(*synth, argv[2]);
    }
    std::puts("PASS: stereo float, mono double, MIDI offsets, pedals, audition/overflow, stealing, automation and state");
    return 0;
}
