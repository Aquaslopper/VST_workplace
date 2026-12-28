// Headless ASan+UBSan tests for Aurelia. This is an instrument suite: silence
// without MIDI is expected, while a held note must produce finite audio.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void pass(const std::string& message)
{
    std::printf("  [PASS] %s\n", message.c_str());
}

struct Host
{
    PluginProcessor proc;
    double sampleRate = 44100.0;
    int blockSize = 256;
    int channels = 2;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* parameter : proc.getParameters())
            if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                byId[withID->paramID.toStdString()] = withID;
    }

    void configure(double rate, int block, int channelCount = 2)
    {
        sampleRate = rate;
        blockSize = block;
        channels = channelCount;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                       : juce::AudioChannelSet::stereo();
        if (!proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sampleRate, blockSize);
        proc.prepareToPlay(sampleRate, blockSize);
    }

    void setNorm(const std::string& id, float value)
    {
        const auto it = byId.find(id);
        if (it == byId.end())
        {
            fail("missing parameter: " + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    float norm(const std::string& id) const
    {
        const auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [id, parameter] : byId)
            parameter->setValueNotifyingHost(parameter->getDefaultValue());
    }

    struct Stats
    {
        double rms = 0.0;
        double peak = 0.0;
        double mean = 0.0;
        bool finite = true;
        std::uint64_t count = 0;
    };

    template <typename SampleType>
    Stats run(int blocks, const juce::MidiBuffer* firstMidi = nullptr, bool capture = false,
              std::vector<SampleType>* captured = nullptr)
    {
        double squareSum = 0.0;
        double sum = 0.0;
        double peak = 0.0;
        bool finite = true;
        std::uint64_t count = 0;
        for (int blockIndex = 0; blockIndex < blocks; ++blockIndex)
        {
            juce::AudioBuffer<SampleType> buffer(channels, blockSize);
            juce::MidiBuffer midi;
            if (blockIndex == 0 && firstMidi != nullptr)
                midi = *firstMidi;
            proc.processBlock(buffer, midi);
            for (int channel = 0; channel < channels; ++channel)
                for (int sample = 0; sample < blockSize; ++sample)
                {
                    const double value = static_cast<double>(buffer.getSample(channel, sample));
                    if (!std::isfinite(value))
                        finite = false;
                    squareSum += value * value;
                    sum += value;
                    peak = std::max(peak, std::abs(value));
                    ++count;
                    if (capture && captured != nullptr && channel == 0)
                        captured->push_back(static_cast<SampleType>(value));
                }
        }
        return { std::sqrt(squareSum / static_cast<double>(std::max<std::uint64_t>(1, count))),
                 peak, sum / static_cast<double>(std::max<std::uint64_t>(1, count)), finite, count };
    }

    Stats runFloat(int blocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        return run<float>(blocks, firstMidi);
    }

    Stats runDouble(int blocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        return run<double>(blocks, firstMidi);
    }
};

juce::MidiBuffer noteOn(int note = 60, float velocity = 0.85f, int channel = 1, int position = 0)
{
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(channel, note, velocity), position);
    return midi;
}

juce::MidiBuffer noteOff(int note = 60, int channel = 1, int position = 0)
{
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOff(channel, note), position);
    return midi;
}

void checkStats(const Host::Stats& stats, const std::string& label, double minimumRms = 0.0)
{
    if (!stats.finite)
        fail(label + ": non-finite output");
    if (stats.peak > 2.0)
        fail(label + ": output exceeded the safety clamp");
    if (stats.rms < minimumRms)
        fail(label + ": unexpected silence (RMS=" + std::to_string(stats.rms) + ")");
}

void testMetadataAndState()
{
    std::printf("[1] Metadata, parameters, and state\n");
    Host host;
    if (!host.proc.acceptsMidi() || host.proc.producesMidi() || host.proc.isMidiEffect())
        fail("MIDI flags are not instrument flags");
    if (!host.proc.hasEditor() || !host.proc.supportsDoublePrecisionProcessing())
        fail("editor/double-precision capability missing");
    if (host.proc.getNumPrograms() != 1 || host.proc.getProgramName(0) != "Default")
        fail("single Default program invariant failed");
    const PluginProcessor::BusesLayout inputLayout {
        { juce::AudioChannelSet::stereo() },
        { juce::AudioChannelSet::stereo() }
    };
    if (host.proc.isBusesLayoutSupported(inputLayout))
        fail("synth accepted an audio-input bus layout");
    const PluginProcessor::BusesLayout outputLayout {
        { juce::AudioChannelSet::disabled() },
        { juce::AudioChannelSet::quadraphonic() }
    };
    if (host.proc.isBusesLayoutSupported(outputLayout))
        fail("synth accepted a non-mono/non-stereo output layout");
    if (!host.proc.isBusesLayoutSupported(host.proc.getBusesLayout()))
        fail("synth rejected its native no-input bus layout");
    if (host.byId.size() != 23)
        fail("expected 23 Aurelia parameters, got " + std::to_string(host.byId.size()));

    host.setNorm("filter_cutoff", 0.31f);
    host.setNorm("osc_mix", 0.77f);
    host.setNorm("lfo_pitch", 0.25f);
    juce::MemoryBlock saved;
    host.proc.getStateInformation(saved);
    host.setDefaults();
    host.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    if (std::abs(host.norm("filter_cutoff") - 0.31f) > 1.0e-4f
        || std::abs(host.norm("osc_mix") - 0.77f) > 1.0e-4f
        || std::abs(host.norm("lfo_pitch") - 0.25f) > 1.0e-4f)
        fail("state round trip changed parameter values");
    else
        pass("metadata and state round trip");

    const char junk[] = "not an Aurelia state";
    host.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    host.proc.setStateInformation(nullptr, 0);
    pass("corrupt and empty state are ignored safely");
}

void testNoteLifecycleAndSilence()
{
    std::printf("[2] Silence, held note, release, and DC\n");
    Host host;
    host.configure(44100.0, 256);
    host.setDefaults();
    const auto silent = host.runFloat(8);
    checkStats(silent, "silence without MIDI");
    if (silent.peak != 0.0)
        fail("instrument produced sound without MIDI");

    const auto on = noteOn();
    const auto held = host.runFloat(32, &on);
    checkStats(held, "held note", 1.0e-5);
    if (held.peak > 1.0)
        fail("default held note has insufficient headroom");
    if (std::abs(held.mean) > 0.02)
        fail("default held note has a DC plateau");

    const auto off = noteOff();
    const auto earlyTail = host.runFloat(32, &off);
    checkStats(earlyTail, "release tail");
    host.runFloat(300);
    const auto lateTail = host.runFloat(16);
    checkStats(lateTail, "late release");
    if (lateTail.rms > 1.0e-5 || lateTail.peak > 1.0e-4)
        fail("release did not decay to silence");
    else
        pass("MIDI-driven note lifecycle and release");
}

void testSustainPedalRelease()
{
    std::printf("[3] Sustain pedal release\n");
    Host host;
    host.configure(44100.0, 256);
    host.setDefaults();
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
    on.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    const auto held = host.runFloat(16, &on);
    checkStats(held, "sustain held note", 1.0e-5);

    const auto off = noteOff();
    host.runFloat(16, &off);
    const auto sustained = host.runFloat(16);
    checkStats(sustained, "sustain pedal holds note", 1.0e-5);

    juce::MidiBuffer pedalUp;
    pedalUp.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
    host.runFloat(1, &pedalUp);
    host.runFloat(300);
    const auto released = host.runFloat(16);
    checkStats(released, "sustain pedal release");
    if (released.rms > 1.0e-5 || released.peak > 1.0e-4)
        fail("sustain pedal release did not end the note");
    else
        pass("sustain pedal holds and releases correctly");

    Host channels;
    channels.configure(44100.0, 256);
    channels.setDefaults();
    juce::MidiBuffer bothOn;
    bothOn.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    bothOn.addEvent(juce::MidiMessage::noteOn(2, 64, 0.8f), 0);
    bothOn.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
    channels.runFloat(16, &bothOn);
    juce::MidiBuffer channelOneOff;
    channelOneOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    channelOneOff.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
    channels.runFloat(1, &channelOneOff);
    channels.runFloat(300);
    const auto otherChannel = channels.runFloat(16);
    checkStats(otherChannel, "other channel remains held", 1.0e-5);
    if (otherChannel.rms < 1.0e-5)
        fail("channel-scoped sustain released another channel");

    const auto secondOff = noteOff(64, 2);
    channels.runFloat(1, &secondOff);
    channels.runFloat(300);
    const auto allReleased = channels.runFloat(16);
    if (allReleased.rms > 1.0e-5 || allReleased.peak > 1.0e-4)
        fail("second channel did not release");
    else
        pass("sustain and note-off are channel-scoped");
}

double measureMiddleCOctave(float octaveNormalized)
{
    Host host;
    host.configure(44100.0, 512);
    host.setDefaults();
    host.setNorm("osc_a_wave", 0.0f);       // Sine
    host.setNorm("osc_a_octave", octaveNormalized);
    host.setNorm("osc_mix", 0.0f);          // A only
    host.setNorm("detune", 0.0f);
    host.setNorm("drive", 0.0f);
    host.setNorm("width", 0.0f);
    host.setNorm("filter_cutoff", 1.0f);
    host.setNorm("filter_resonance", 0.0f);
    host.setNorm("attack", 0.0f);
    host.setNorm("sustain", 1.0f);
    host.setNorm("lfo_pitch", 0.5f);        // 0%
    host.setNorm("lfo_cutoff", 0.5f);       // 0%
    host.setNorm("glide", 0.0f);

    const auto on = noteOn(60, 1.0f);
    host.run<float>(4, &on);
    std::vector<float> samples;
    samples.reserve(128 * 512);
    host.run<float>(128, nullptr, true, &samples);

    // Ignore the attack/DC-blocker settling region and count positive-going
    // zero crossings. This catches choice-index/octave mapping errors directly.
    std::size_t crossings = 0;
    const std::size_t first = 4410;
    for (std::size_t i = first + 1; i < samples.size(); ++i)
        if (samples[i - 1] < 0.0f && samples[i] >= 0.0f)
            ++crossings;
    const double duration = static_cast<double>(samples.size() - first) / 44100.0;
    return static_cast<double>(crossings) / duration;
}

void testPitchMapping()
{
    std::printf("[4] Octave choice mapping\n");
    const struct { float normalized; double expected; const char* label; } cases[] {
        { 0.25f, 130.8128, "-1 octave" },
        { 0.50f, 261.6256, "0 octave (default)" },
        { 0.75f, 523.2511, "+1 octave" }
    };
    for (const auto& item : cases)
    {
        const double measured = measureMiddleCOctave(item.normalized);
        std::printf("       %s: measured %.3f Hz, expected %.3f Hz\n",
                    item.label, measured, item.expected);
        if (std::abs(measured - item.expected) > item.expected * 0.03)
            fail(std::string("incorrect octave mapping: ") + item.label);
    }
    pass("octave choices map to semitone offsets");
}

void testPrecisionLayoutsAndRates()
{
    std::printf("[5] Float/double, mono/stereo, rates, and block edges\n");
    Host unprepared;
    juce::AudioBuffer<float> untouched(2, 64);
    for (int channel = 0; channel < untouched.getNumChannels(); ++channel)
        for (int sample = 0; sample < untouched.getNumSamples(); ++sample)
            untouched.setSample(channel, sample, 1.0f);
    juce::MidiBuffer ignoredMidi = noteOn();
    unprepared.proc.processBlock(untouched, ignoredMidi);
    for (int channel = 0; channel < untouched.getNumChannels(); ++channel)
        for (int sample = 0; sample < untouched.getNumSamples(); ++sample)
            if (untouched.getSample(channel, sample) != 0.0f)
                fail("processing before prepareToPlay did not clear the buffer");

    for (double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (int channels : { 1, 2 })
        {
            Host host;
            host.configure(rate, 128, channels);
            host.setDefaults();
            const auto on = noteOn(57, 0.9f);
            const auto stats = (channels == 1 ? host.runFloat(12, &on) : host.runDouble(12, &on));
            checkStats(stats, "rate/layout render", 1.0e-6);
        }
    }

    Host host;
    host.configure(44100.0, 64);
    host.setDefaults();
    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer emptyMidi;
    host.proc.processBlock(empty, emptyMidi);
    juce::AudioBuffer<float> oversized(2, 4097);
    juce::MidiBuffer largeMidi = noteOn(60, 0.8f, 1, 4096);
    host.proc.processBlock(oversized, largeMidi);
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < oversized.getNumSamples(); ++sample)
            if (!std::isfinite(oversized.getSample(channel, sample))
                || std::abs(oversized.getSample(channel, sample)) > 2.0f)
                fail("oversized block produced invalid output");
    pass("zero-length and oversized blocks");
}

void testParameterEndpointsAndFuzz()
{
    std::printf("[6] Parameter endpoints and hostile automation\n");
    Host host;
    host.configure(48000.0, 128);
    host.setDefaults();
    const auto on = noteOn(60, 0.9f);
    host.runFloat(4, &on);
    for (auto& [id, parameter] : host.byId)
    {
        for (float value : { 0.0f, 1.0f })
        {
            parameter->setValueNotifyingHost(value);
            const auto stats = host.runFloat(2);
            checkStats(stats, "endpoint " + id);
        }
        parameter->setValueNotifyingHost(parameter->getDefaultValue());
    }
    pass("all parameter endpoints remain finite and clamped");

    std::mt19937 random(0xA0E11u);
    for (int round = 0; round < 4; ++round)
    {
        Host fuzz;
        fuzz.configure(44100.0 + 16000.0 * round, 127, round % 2 == 0 ? 1 : 2);
        fuzz.setDefaults();
        for (int block = 0; block < 32; ++block)
        {
            juce::MidiBuffer midi;
            if (block % 5 == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, 36 + static_cast<int>(random() % 48), 0.8f), 0);
            if (block % 7 == 0)
                midi.addEvent(juce::MidiMessage::noteOff(1, 36 + static_cast<int>(random() % 48)), 17);
            if (block % 11 == 0)
                midi.addEvent(juce::MidiMessage::pitchWheel(1, static_cast<int>(random() % 16384)), 31);
            if (block % 13 == 0)
            {
                const juce::uint8 sysex[] { 0xf0, 0x01, 0x02, 0x03, 0xf7 };
                midi.addEvent(sysex, static_cast<int>(sizeof(sysex)), 0);
            }
            if (block % 9 == 0)
                midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, block % 18 == 0 ? 127 : 0), 63);
            for (auto& [id, parameter] : fuzz.byId)
                if ((random() & 7) == 0)
                    parameter->setValueNotifyingHost(static_cast<float>(random() % 1001) / 1000.0f);
            const auto stats = (block & 1) == 0 ? fuzz.runFloat(1, &midi) : fuzz.runDouble(1, &midi);
            checkStats(stats, "random automation round " + std::to_string(round));
        }
    }
    pass("random MIDI, pitch bend, sustain, and automation fuzz");
}

std::vector<float> renderPartitioned(int blockSize)
{
    Host host;
    host.configure(44100.0, blockSize);
    host.setDefaults();
    const auto on = noteOn(60, 0.8f);
    std::vector<float> captured;
    captured.reserve(8192);
    host.run<float>(8192 / blockSize, &on, true, &captured);
    return captured;
}

void testPartitionInvariance()
{
    std::printf("[7] Block partition invariance\n");
    const auto small = renderPartitioned(64);
    const auto large = renderPartitioned(512);
    if (small.size() != large.size())
    {
        fail("partition renders have different lengths");
        return;
    }
    double difference = 0.0;
    for (std::size_t i = 0; i < small.size(); ++i)
    {
        const double delta = static_cast<double>(small[i]) - static_cast<double>(large[i]);
        difference += delta * delta;
    }
    const double rmsDifference = std::sqrt(difference / static_cast<double>(small.size()));
    std::printf("       partition difference RMS=%.9g\n", rmsDifference);
    if (rmsDifference > 1.0e-6)
        fail("block-size-dependent render");
    else
        pass("64-sample and 512-sample renders match");
}
} // namespace

int main()
{
    std::printf("=== Aurelia headless ASan+UBSan suite ===\n");
    testMetadataAndState();
    testNoteLifecycleAndSilence();
    testSustainPedalRelease();
    testPitchMapping();
    testPrecisionLayoutsAndRates();
    testParameterEndpointsAndFuzz();
    testPartitionInvariance();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
