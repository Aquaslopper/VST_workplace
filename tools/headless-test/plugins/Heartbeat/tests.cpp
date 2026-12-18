// Headless ASan+UBSan test suite for Heartbeat.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <limits>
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
    PluginProcessor processor;
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameterWithID*> parameters;

    Host()
    {
        for (auto* parameter : processor.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                parameters[withId->paramID.toStdString()] = withId;
    }

    void configure(double sampleRate = 44100.0, int blockSize = 256, int channels = 2)
    {
        auto layout = processor.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        if (!processor.setBusesLayout(layout))
            fail("setBusesLayout failed");
        processor.setRateAndBufferSizeDetails(sampleRate, blockSize);
        processor.prepareToPlay(sampleRate, blockSize);
    }

    void setNorm(const std::string& id, float value)
    {
        const auto it = parameters.find(id);
        if (it == parameters.end())
        {
            fail("missing parameter: " + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    float norm(const std::string& id) const
    {
        const auto it = parameters.find(id);
        return it == parameters.end() ? -1.0f : it->second->getValue();
    }

    void defaults()
    {
        for (const auto& [id, parameter] : parameters)
        {
            juce::ignoreUnused(id);
            parameter->setValueNotifyingHost(parameter->getDefaultValue());
        }
    }
};

bool finiteAndGuarded(const juce::AudioBuffer<float>& buffer)
{
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const auto value = buffer.getSample(ch, i);
            if (!std::isfinite(value) || value < -2.00001f || value > 2.00001f)
                return false;
        }
    return true;
}

std::vector<float> renderMode(int mode)
{
    Host host;
    host.configure();
    host.defaults();
    host.setNorm("mode", static_cast<float>(mode) / 3.0f);
    host.setNorm("pulse", 1.0f);
    host.setNorm("mix", 1.0f);
    std::vector<float> result;
    result.reserve(4096);

    for (int block = 0; block < 16; ++block)
    {
        juce::AudioBuffer<float> audio(2, 256);
        if (block == 0)
        {
            audio.setSample(0, 16, 0.8f);
            audio.setSample(1, 16, 0.8f);
        }
        host.processor.processBlock(audio, host.midi);
        for (int i = 0; i < audio.getNumSamples(); ++i)
            result.push_back(audio.getSample(0, i));
    }
    return result;
}

void testContractAndParameters()
{
    std::printf("[1] Plugin contract and parameters\n");
    Host host;
    if (!host.processor.supportsDoublePrecisionProcessing()) fail("double precision processing not supported");
    if (host.processor.getNumPrograms() != 1 || host.processor.getProgramName(0) != "Default")
        fail("program contract mismatch");
    if (host.parameters.size() != 6) fail("expected six stable parameters");
    if (!host.parameters.contains("mode") || !host.parameters.contains("pulse")
        || !host.parameters.contains("body") || !host.parameters.contains("gap")
        || !host.parameters.contains("decay") || !host.parameters.contains("mix"))
        fail("parameter IDs missing");
    else
        pass("one program, double precision, and six stable controls");

    if (std::abs(host.norm("mix") - 1.0f) > 1.0e-4f)
        fail("parallel insert Mix should default to 100%");
    else
        pass("parallel effect Mix defaults to 100%");
}

void testModeImpulseResponses()
{
    std::printf("[2] Transient-triggered note across all modes\n");
    std::vector<std::vector<float>> responses;
    for (int mode = 0; mode < 4; ++mode)
    {
        responses.push_back(renderMode(mode));
        double energy = 0.0;
        for (size_t i = 32; i < responses.back().size(); ++i)
            energy += static_cast<double>(responses.back()[i]) * responses.back()[i];
        if (energy < 1.0e-5)
            fail("mode " + std::to_string(mode) + " produced no audible pulse");
        else
            pass("mode " + std::to_string(mode) + " produces a finite resonant response");
    }

    bool distinctMode = false;
    for (size_t i = 0; i < responses[0].size(); ++i)
        if (std::abs(responses[0][i] - responses[1][i]) > 1.0e-4f)
        {
            distinctMode = true;
            break;
        }
    if (!distinctMode) fail("Lo-Fi mode did not alter the pulse texture");
    else pass("Lo-Fi mode has a distinct stepped/quantized pulse texture");
}

void testSilenceStateAndDouble()
{
    std::printf("[3] Silence, state round-trip, and double processing\n");
    Host host;
    host.configure(48000.0, 128, 1);
    host.defaults();

    juce::AudioBuffer<float> silence(1, 128);
    silence.clear();
    host.processor.processBlock(silence, host.midi);
    if (!finiteAndGuarded(silence)) fail("silence output was not finite and bounded");
    double peak = 0.0;
    for (int i = 0; i < silence.getNumSamples(); ++i)
        peak = std::max(peak, std::abs(static_cast<double>(silence.getSample(0, i))));
    if (peak > 1.0e-7)
    {
        std::printf("       silent peak=%.9g\n", peak);
        fail("silence generated an autonomous pulse");
    }
    else pass("silence remains silent; the effect is input-triggered");

    host.setNorm("mode", 2.0f / 3.0f);
    host.setNorm("body", 0.73f);
    host.setNorm("gap", 0.61f);
    juce::MemoryBlock saved;
    host.processor.getStateInformation(saved);
    host.defaults();
    host.processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    if (std::abs(host.norm("mode") - 2.0f / 3.0f) > 1.0e-4f
        || std::abs(host.norm("body") - 0.73f) > 1.0e-3f
        || std::abs(host.norm("gap") - 0.61f) > 1.0e-3f)
        fail("parameter state round-trip failed");
    else
        pass("mode and shape settings survive state round-trip");

    juce::AudioBuffer<double> doubleAudio(1, 128);
    doubleAudio.setSample(0, 0, 0.5);
    host.processor.processBlock(doubleAudio, host.midi);
    for (int i = 0; i < doubleAudio.getNumSamples(); ++i)
        if (!std::isfinite(doubleAudio.getSample(0, i)) || std::abs(doubleAudio.getSample(0, i)) > 2.00001)
        {
            fail("double processBlock returned unsafe output");
            return;
        }
    pass("double processing remains finite and within the safety ceiling");
}

void testHostileSignalsAndAutomation()
{
    std::printf("[4] Hostile level and automated parameter sweep\n");
    Host host;
    host.configure(96000.0, 64, 2);
    host.defaults();
    for (int block = 0; block < 80; ++block)
    {
        host.setNorm("mode", static_cast<float>(block % 4) / 3.0f);
        host.setNorm("pulse", static_cast<float>((block * 17) % 101) / 100.0f);
        host.setNorm("body", static_cast<float>((block * 29) % 101) / 100.0f);
        host.setNorm("gap", static_cast<float>((block * 41) % 101) / 100.0f);
        host.setNorm("decay", static_cast<float>((block * 13) % 101) / 100.0f);
        host.setNorm("mix", static_cast<float>((block * 7) % 101) / 100.0f);
        juce::AudioBuffer<float> audio(2, 64);
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const float signal = (i == 0) ? (block % 2 == 0 ? 40.0f : -40.0f)
                                          : (i % 13 == 0 ? 0.8f : 0.0f);
            audio.setSample(0, i, signal);
            audio.setSample(1, i, -signal);
        }
        host.processor.processBlock(audio, host.midi);
        if (!finiteAndGuarded(audio))
        {
            fail("hostile signal or automation escaped output safety");
            return;
        }
    }

    juce::AudioBuffer<float> nonFinite(2, 64);
    nonFinite.clear();
    nonFinite.setSample(0, 0, std::numeric_limits<float>::quiet_NaN());
    nonFinite.setSample(1, 0, std::numeric_limits<float>::infinity());
    host.processor.processBlock(nonFinite, host.midi);
    if (!finiteAndGuarded(nonFinite))
        fail("NaN/Inf input escaped the sanitization guard");
    else
        pass("NaN/Inf input is cleared before it can poison DSP state");

    pass("extreme input and automation remain finite and clamped at 96 kHz");
}
}

int main()
{
    testContractAndParameters();
    testModeImpulseResponses();
    testSilenceStateAndDouble();
    testHostileSignalsAndAutomation();
    std::printf("\n%s (%d failure%s)\n", failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED",
                failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
