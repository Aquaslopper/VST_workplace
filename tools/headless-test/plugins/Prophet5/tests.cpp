// Headless ASan+UBSan test suite for Prophet5.
// This is a manual suite; build with tools/headless-test/build.sh plugins/Prophet5.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>

namespace
{
int failures = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void pass(const char* message)
{
    std::printf("  [PASS] %s\n", message);
}

struct Stats
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int block = 256;
    int channels = 2;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }

    void configure(double sampleRate, int blockSize, int numChannels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        channels = numChannels;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                       : juce::AudioChannelSet::stereo();
        if (!proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, block);
        proc.prepareToPlay(sr, block);
    }

    void setNorm(const std::string& id, float value)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail("missing parameter: " + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    float norm(const std::string& id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    float denormalised(const std::string& id) const
    {
        const auto it = byId.find(id);
        if (it == byId.end())
            return -1.0f;
        if (auto* p = dynamic_cast<juce::AudioParameterFloat*>(it->second))
            return p->get();
        if (auto* p = dynamic_cast<juce::AudioParameterChoice*>(it->second))
            return static_cast<float>(p->getIndex());
        if (auto* p = dynamic_cast<juce::AudioParameterBool*>(it->second))
            return p->get() ? 1.0f : 0.0f;
        return -1.0f;
    }

    void setDefaults()
    {
        for (auto& entry : byId)
            entry.second->setValueNotifyingHost(entry.second->getDefaultValue());
    }

    void setAll(float value)
    {
        for (auto& entry : byId)
            entry.second->setValueNotifyingHost(value);
    }

    template <typename T>
    Stats runT(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        Stats result;
        double sumSquares = 0.0;
        long long count = 0;

        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<T> buffer(channels, block);
            buffer.clear();
            juce::MidiBuffer midi;
            if (b == 0 && firstMidi != nullptr)
                midi = *firstMidi;
            proc.processBlock(buffer, midi);

            for (int c = 0; c < buffer.getNumChannels(); ++c)
            {
                for (int n = 0; n < buffer.getNumSamples(); ++n)
                {
                    const double x = static_cast<double>(buffer.getSample(c, n));
                    if (!std::isfinite(x))
                    {
                        result.finite = false;
                        continue;
                    }
                    sumSquares += x * x;
                    result.peak = std::max(result.peak, std::abs(x));
                    ++count;
                }
            }
        }

        result.rms = count > 0 ? std::sqrt(sumSquares / static_cast<double>(count)) : 0.0;
        return result;
    }

    Stats run(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        return runT<float>(numBlocks, firstMidi);
    }

    Stats runDouble(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        return runT<double>(numBlocks, firstMidi);
    }
};

juce::MidiBuffer makeNoteOn(int note)
{
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.9f), 0);
    return midi;
}

juce::MidiBuffer makeNoteOff(int note)
{
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
    return midi;
}

void checkStats(const Stats& stats, const std::string& label, bool requireAudible = false)
{
    if (!stats.finite)
        fail(label + ": non-finite output");
    if (stats.peak > 2.001)
        fail(label + ": output exceeded the safety ceiling");
    if (requireAudible && stats.rms < 1.0e-8)
        fail(label + ": expected audible output, got RMS " + std::to_string(stats.rms));
}

void testDspHelpers()
{
    std::printf("[1] DSP helper edge cases\n");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (double x : { -inf, -100.0, -3.0, -1.0, 0.0, 1.0, 3.0, 100.0, inf, nan })
    {
        const double y = prophet5::fastTanh(x);
        if (!std::isfinite(y) || std::abs(y) > 1.000001)
            fail("fastTanh must remain finite and bounded");
    }

    if (std::abs(prophet5::wrap01(1.25) - 0.25) > 1.0e-12
        || std::abs(prophet5::wrap01(-0.25) - 0.75) > 1.0e-12
        || prophet5::wrap01(nan) != 0.0)
        fail("wrap01 did not handle normal and non-finite phases");

    if (prophet5::polyBlep(0.2, 0.5) != 0.0 || prophet5::polyBlep(0.2, nan) != 0.0)
        fail("polyBlep accepted an invalid step");

    uint32_t seed = 0;
    prophet5::xorshift32(seed);
    if (seed == 0)
        fail("xorshift32 zero-state recovery failed");
    pass("DSP helpers are bounded and deterministic");
}

void testParametersAndState()
{
    std::printf("[2] Parameters, glide range and state roundtrip\n");
    Host h;
    if (!h.proc.acceptsMidi() || h.proc.producesMidi() || h.proc.isMidiEffect())
        fail("invalid synth MIDI flags");
    if (!h.proc.supportsDoublePrecisionProcessing())
        fail("double precision processing is disabled");
    if (h.proc.getNumPrograms() != 1 || h.proc.getCurrentProgram() != 0
        || h.proc.getProgramName(0) != "Default")
        fail("host program API must expose one Default program");
    if (h.proc.getFactoryPresetCount() != 12)
        fail("custom editor factory bank must retain 12 presets");

    auto* glide = dynamic_cast<juce::AudioParameterFloat*>(h.byId["glide"]);
    if (glide == nullptr || std::abs(glide->range.start) > 1.0e-6
        || std::abs(glide->range.end - 2.0f) > 1.0e-6)
    {
        fail("glide must have a 0..2 second range");
    }
    else
    {
        float previous = -1.0f;
        for (float norm : { 0.0f, 0.1f, 0.5f, 0.9f, 1.0f })
        {
            const float value = glide->getNormalisableRange().convertFrom0to1(norm);
            if (!std::isfinite(value) || value < 0.0f || value > 2.0f || value < previous
                || (norm > 0.0f && value <= 0.0f))
                fail("glide range must be finite, monotonic and nonzero above zero");
            previous = value;
        }
    }

    h.proc.setFactoryPreset(3);
    h.setNorm("glide", 0.37f);
    h.setNorm("osc_a_sync", 1.0f);
    h.setNorm("osc_b_lo_freq", 1.0f);
    h.setNorm("vcf_cutoff", 0.31f);
    h.setNorm("master_volume", 0.62f);
    const float savedGlide = h.denormalised("glide");
    const float savedCutoff = h.denormalised("vcf_cutoff");
    const float savedVolume = h.denormalised("master_volume");
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setDefaults();
    h.proc.setFactoryPreset(0);
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    if (std::abs(h.denormalised("glide") - savedGlide) > 0.001f
        || h.norm("osc_a_sync") < 0.99f || h.norm("osc_b_lo_freq") < 0.99f
        || std::abs(h.denormalised("vcf_cutoff") - savedCutoff) > 0.51f
        || std::abs(h.denormalised("master_volume") - savedVolume) > 0.0011f
        || h.proc.getFactoryPresetIndex() != 3)
        fail("state roundtrip did not preserve Prophet5 parameters and custom preset");

    // Loading the previous Prophet5State XML root must remain compatible.
    juce::ValueTree legacyTree("Prophet5State");
    juce::ValueTree legacyGlide("PARAM");
    legacyGlide.setProperty("id", "glide", nullptr);
    legacyGlide.setProperty("value", savedGlide, nullptr);
    legacyTree.appendChild(legacyGlide, nullptr);
    juce::ValueTree legacySync("PARAM");
    legacySync.setProperty("id", "osc_a_sync", nullptr);
    legacySync.setProperty("value", 1.0f, nullptr);
    legacyTree.appendChild(legacySync, nullptr);
    if (auto xml = legacyTree.createXml())
    {
        juce::MemoryBlock legacyState;
        h.proc.copyXmlToBinary(*xml, legacyState);
        h.proc.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    }
    if (std::abs(h.denormalised("glide") - savedGlide) > 0.001f
        || h.norm("osc_a_sync") < 0.99f)
        fail("valid Prophet5State XML was rejected");

    const char junk[] = "not valid xml";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    h.proc.setStateInformation(nullptr, 0);
    pass("parameter and state checks completed");
}

void testOscillatorCombinations()
{
    std::printf("[3] Oscillator combinations, sync, Lo-Freq and high pitch\n");
    struct Case
    {
        const char* name;
        bool aSaw, aPulse, bSaw, bTri, bPulse, sync, loFreq, high;
        int note;
    };
    const Case cases[] = {
        { "saw pair", true, false, true, false, false, false, false, false, 60 },
        { "A pulse", false, true, false, false, false, false, false, false, 60 },
        { "B triangle", false, false, false, true, false, false, false, false, 60 },
        { "pulse sync high", false, true, false, false, true, true, false, true, 108 },
        { "B Lo-Freq", true, false, false, false, true, false, true, false, 60 },
        { "all waves sync", true, true, true, true, true, true, false, true, 96 }
    };

    for (const auto& c : cases)
    {
        Host h;
        h.configure(44100.0, 256, 2);
        h.setDefaults();
        h.setNorm("osc_a_saw", c.aSaw ? 1.0f : 0.0f);
        h.setNorm("osc_a_pulse", c.aPulse ? 1.0f : 0.0f);
        h.setNorm("osc_b_saw", c.bSaw ? 1.0f : 0.0f);
        h.setNorm("osc_b_tri", c.bTri ? 1.0f : 0.0f);
        h.setNorm("osc_b_pulse", c.bPulse ? 1.0f : 0.0f);
        h.setNorm("osc_a_sync", c.sync ? 1.0f : 0.0f);
        h.setNorm("osc_b_lo_freq", c.loFreq ? 1.0f : 0.0f);
        h.setNorm("mix_osc_a", (c.aSaw || c.aPulse) ? 0.8f : 0.0f);
        h.setNorm("mix_osc_b", (c.bSaw || c.bTri || c.bPulse) ? 0.6f : 0.0f);
        h.setNorm("vcf_cutoff", 0.7f);
        h.setNorm("vcf_resonance", 0.65f);
        h.setNorm("vca_attack", 0.0f);
        h.setNorm("vca_sustain", 1.0f);
        if (c.high)
        {
            h.setNorm("osc_a_freq", 1.0f);
            h.setNorm("osc_b_freq", 1.0f);
        }
        const auto on = makeNoteOn(c.note);
        checkStats(h.run(12, &on), c.name, true);
    }
    pass("oscillator combination checks completed");
}

void testParameterSweep()
{
    std::printf("[4] Every parameter at both extremes and all-parameter stress\n");
    Host h;
    h.configure(44100.0, 256, 2);
    for (auto& entry : h.byId)
    {
        for (float extreme : { 0.0f, 1.0f })
        {
            h.proc.reset();
            h.setDefaults();
            entry.second->setValueNotifyingHost(extreme);
            const auto on = makeNoteOn(60);
            checkStats(h.run(3, &on), entry.first + " extreme " + std::to_string(extreme));
        }
    }

    h.proc.reset();
    h.setAll(1.0f);
    juce::MidiBuffer chord;
    for (int note : { 36, 48, 60, 72, 84, 96 })
        chord.addEvent(juce::MidiMessage::noteOn(1, note, 0.9f), 0);
    checkStats(h.run(12, &chord), "all parameters maximum");

    h.proc.reset();
    h.setAll(0.0f);
    const auto on = makeNoteOn(60);
    checkStats(h.run(6, &on), "all parameters minimum");
    pass("parameter sweep completed");
}

void testMidiOrderingAndConsumption()
{
    std::printf("[5] MIDI ordering and input-buffer consumption\n");
    Host h;
    h.configure(44100.0, 64, 2);
    h.setDefaults();

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 16);
    juce::AudioBuffer<float> buffer(2, 64);
    buffer.clear();
    h.proc.processBlock(buffer, midi);

    if (midi.getNumEvents() != 0)
        fail("instrument must consume its input MIDI buffer");
    if (h.proc.getKeyboardState().isNoteOn(1, 60))
        fail("note-off at sample 16 was not processed after note-on at sample 0");
    for (int c = 0; c < buffer.getNumChannels(); ++c)
        for (int n = 0; n < buffer.getNumSamples(); ++n)
            if (!std::isfinite(buffer.getSample(c, n)))
                fail("MIDI ordering render produced non-finite output");
    pass("MIDI events render in order and are consumed");
}

void testLifecycleAndPrecision()
{
    std::printf("[6] Sample-rate, channel, precision and lifecycle churn\n");
    for (double rate : { 8000.0, 44100.0, 192000.0 })
    {
        for (int channels : { 1, 2 })
        {
            Host h;
            h.configure(rate, 256, channels);
            h.setDefaults();
            h.setNorm("master_volume", 0.75f);
            auto on = makeNoteOn(60);
            checkStats(h.run(4, &on), "initial render");
            const auto off = makeNoteOff(60);
            checkStats(h.run(2, &off), "note-off render");

            h.proc.releaseResources();
            h.proc.prepareToPlay(rate, h.block);
            on = makeNoteOn(67);
            checkStats(h.run(4, &on), "render after release/prepare");

            h.proc.reset();
            h.setDefaults();
            h.setNorm("master_volume", 0.75f);
            on = makeNoteOn(72);
            checkStats(h.runDouble(4, &on), "double precision render");

            juce::AudioBuffer<float> empty(channels, 0);
            juce::MidiBuffer midi;
            h.proc.processBlock(empty, midi);
        }
    }
    pass("lifecycle and precision checks completed");
}
} // namespace

int main()
{
    // APVTS owns a Timer; initialise JUCE's message thread without creating a window.
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    std::printf("=== Prophet5 headless ASan+UBSan suite ===\n");
    testDspHelpers();
    testParametersAndState();
    testOscillatorCombinations();
    testParameterSweep();
    testMidiOrderingAndConsumption();
    testLifecycleAndPrecision();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
