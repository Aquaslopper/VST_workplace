#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
int failures = 0;

void check(bool condition, const std::string& message)
{
    if (!condition)
    {
        ++failures;
        std::printf("[FAIL] %s\n", message.c_str());
    }
}

struct Metrics
{
    double rms = 0.0;
    double peak = 0.0;
    double dc = 0.0;
    bool finite = true;
};

struct Host
{
    PluginProcessor processor;
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* parameter : processor.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                byId[withId->paramID.toStdString()] = withId;
    }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        auto layout = processor.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono()
                                       : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        check(processor.setBusesLayout(layout), "setBusesLayout");
        processor.setRateAndBufferSizeDetails(sampleRate, blockSize);
        processor.prepareToPlay(sampleRate, blockSize);
    }

    void set(const std::string& id, float value)
    {
        const auto found = byId.find(id);
        if (found == byId.end())
        {
            check(false, "missing parameter " + id);
            return;
        }
        found->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    void setRaw(const std::string& id, float value)
    {
        const auto found = byId.find(id);
        if (found == byId.end())
        {
            check(false, "missing parameter " + id);
            return;
        }
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(found->second);
        check(parameter != nullptr, "float parameter " + id);
        if (parameter != nullptr)
            parameter->setValueNotifyingHost(parameter->getNormalisableRange().convertTo0to1(value));
    }

    float norm(const std::string& id) const
    {
        const auto found = byId.find(id);
        return found == byId.end() ? -1.0f : found->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [id, parameter] : byId)
            parameter->setValueNotifyingHost(
                static_cast<juce::AudioProcessorParameter*>(parameter)->getDefaultValue());
    }

    template <typename T>
    Metrics process(juce::AudioBuffer<T>& buffer)
    {
        processor.processBlock(buffer, midi);
        Metrics result;
        double sumSquares = 0.0;
        double sum = 0.0;
        int count = 0;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
            {
                const double value = static_cast<double>(buffer.getSample(channel, sample));
                if (!std::isfinite(value))
                {
                    result.finite = false;
                    continue;
                }
                result.peak = std::max(result.peak, std::abs(value));
                sumSquares += value * value;
                sum += value;
                ++count;
            }
        if (count > 0)
        {
            result.rms = std::sqrt(sumSquares / count);
            result.dc = sum / count;
        }
        return result;
    }
};

void testParameters()
{
    Host host;
    check(host.byId.size() == 6, "Prism has six parameters");
    check(host.processor.getNumPrograms() == 1, "one program");
    check(host.processor.getProgramName(0) == "Default", "default program name");
    check(host.processor.supportsDoublePrecisionProcessing(), "double precision support");
    check(host.processor.getTailLengthSeconds() == 1.0, "tail length");

    const std::pair<const char*, float> defaults[] {
        { "crossover", 1000.0f }, { "rate", 0.35f }, { "rotation", 0.65f },
        { "drive", 0.0f }, { "mix", 0.35f }, { "output", 0.0f }
    };
    for (const auto& [id, expected] : defaults)
    {
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(host.byId.at(id));
        check(parameter != nullptr, std::string("float parameter ") + id);
        if (parameter != nullptr)
            check(std::abs(parameter->get() - expected) < 1.0e-5f,
                  std::string("default ") + id);
    }

    auto* crossover = dynamic_cast<juce::AudioParameterFloat*>(host.byId.at("crossover"));
    auto* rate = dynamic_cast<juce::AudioParameterFloat*>(host.byId.at("rate"));
    check(std::abs(crossover->getNormalisableRange().convertFrom0to1(0.5f) - 1000.0f) < 0.01f,
          "crossover skew centre");
    check(std::abs(rate->getNormalisableRange().convertFrom0to1(0.5f) - 0.5f) < 0.0001f,
          "rate skew centre");
    check(host.processor.getParameterTree().getSubgroups(false).size() == 3,
          "three hardware columns");
}

void testDryAndWet()
{
    Host host;
    host.configure(44100.0, 256);
    host.set("mix", 0.0f);
    host.set("output", 1.0f); // 0 dB is the maximum of this range

    juce::AudioBuffer<float> buffer(2, 256);
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < 256; ++sample)
            buffer.setSample(channel, sample, 0.25f * std::sin(0.07f * sample + channel));
    const auto original = buffer;
    const auto dryMetrics = host.process(buffer);
    check(dryMetrics.finite && dryMetrics.peak <= 2.0, "dry metrics are safe");
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < 256; ++sample)
            check(buffer.getSample(channel, sample) == original.getSample(channel, sample),
                  "Mix 0% is bit-exact dry");

    Host wetHost;
    wetHost.configure(44100.0, 256);
    wetHost.set("mix", 1.0f);
    wetHost.set("rotation", 0.8f);
    wetHost.set("drive", 0.5f);
    Metrics wetMetrics;
    for (int block = 0; block < 20; ++block)
    {
        juce::AudioBuffer<float> wetBuffer(2, 256);
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < 256; ++sample)
                wetBuffer.setSample(channel, sample,
                    0.4f * std::sin(kTwoPi * 440.0 * (block * 256 + sample) / 44100.0 + channel));
        const auto metrics = wetHost.process(wetBuffer);
        check(metrics.finite && metrics.peak <= 2.0, "wet endpoint remains safe");
        wetMetrics = metrics;
    }
    check(wetMetrics.rms > 1.0e-4, "wet path produces audio");
    std::printf("  wet RMS %.6f, peak %.6f\n", wetMetrics.rms, wetMetrics.peak);

    Host cleanDrive;
    Host driven;
    cleanDrive.configure(44100.0, 256);
    driven.configure(44100.0, 256);
    for (auto* host : { &cleanDrive, &driven })
    {
        host->set("mix", 1.0f);
        host->set("rotation", 0.4f);
        host->set("rate", 0.5f);
    }
    driven.set("drive", 1.0f);
    double difference = 0.0;
    for (int block = 0; block < 8; ++block)
    {
        juce::AudioBuffer<double> a(2, 256), b(2, 256);
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < 256; ++sample)
            {
                const double value = 0.3 * std::sin(kTwoPi * 730.0 * (block * 256 + sample) / 44100.0);
                a.setSample(channel, sample, value);
                b.setSample(channel, sample, value);
            }
        cleanDrive.process(a);
        driven.process(b);
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < 256; ++sample)
                difference = std::max(difference,
                    std::abs(a.getSample(channel, sample) - b.getSample(channel, sample)));
    }
    check(difference > 1.0e-5, "Drive changes the wet sound");
}

void testState()
{
    Host host;
    host.set("crossover", 0.2f);
    host.set("rate", 0.7f);
    host.set("rotation", 0.4f);
    host.set("drive", 0.8f);
    host.set("mix", 0.6f);
    host.set("output", 0.3f);
    std::map<std::string, float> before;
    for (const auto& [id, parameter] : host.byId)
        before[id] = parameter->getValue();

    juce::MemoryBlock saved;
    host.processor.getStateInformation(saved);
    host.setDefaults();
    host.processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    for (const auto& [id, value] : before)
        check(std::abs(host.norm(id) - value) < 1.0e-5f, "state round-trip " + id);

    host.set("mix", 0.8f);
    juce::XmlElement invalidXml("prism");
    invalidXml.setAttribute("mix", "garbage");
    juce::MemoryBlock invalidState;
    juce::AudioProcessor::copyXmlToBinary(invalidXml, invalidState);
    host.processor.setStateInformation(invalidState.getData(), static_cast<int>(invalidState.getSize()));
    check(std::abs(host.norm("mix") - 0.35f) < 1.0e-5f, "invalid state value restores default");

    const char invalid[] = "not a state";
    host.processor.setStateInformation(invalid, static_cast<int>(sizeof(invalid)));
    juce::AudioBuffer<float> buffer(2, 64);
    buffer.clear();
    const auto metrics = host.process(buffer);
    check(metrics.finite && metrics.peak <= 2.0, "invalid state is harmless");
}

std::vector<double> renderPartitioned(int blockSize)
{
    Host host;
    host.configure(44100.0, blockSize);
    host.set("crossover", 0.4f);
    host.set("rate", 0.6f);
    host.set("rotation", 0.7f);
    host.set("drive", 0.3f);
    host.set("mix", 0.8f);
    host.set("output", 0.5f);

    std::vector<double> result(4096 * 2, 0.0);
    for (int position = 0; position < 4096; position += blockSize)
    {
        const int count = std::min(blockSize, 4096 - position);
        juce::AudioBuffer<double> buffer(2, count);
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < count; ++sample)
            {
                const int absolute = position + sample;
                const double value = 0.35 * std::sin(kTwoPi * 440.0 * absolute / 44100.0)
                                   + 0.15 * std::sin(kTwoPi * 3000.0 * absolute / 44100.0 + channel);
                buffer.setSample(channel, sample, value);
            }
        host.process(buffer);
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < count; ++sample)
                result[static_cast<size_t>((position + sample) * 2 + channel)]
                    = buffer.getSample(channel, sample);
    }
    return result;
}

void testBlockPartitioning()
{
    const auto reference = renderPartitioned(512);
    for (int blockSize : { 1, 7, 128, 256, 1024, 4096 })
    {
        const auto rendered = renderPartitioned(blockSize);
        check(rendered.size() == reference.size(), "partition render size");
        double difference = 0.0;
        for (size_t i = 0; i < std::min(rendered.size(), reference.size()); ++i)
            difference = std::max(difference, std::abs(rendered[i] - reference[i]));
        check(difference < 1.0e-10, "block partition invariance at " + std::to_string(blockSize));
        std::printf("  block %4d: max difference %.3e\n", blockSize, difference);
    }
}

void testDecayAndSilence()
{
    Host host;
    host.configure(44100.0, 256);
    host.set("mix", 1.0f);
    host.set("rotation", 0.0f);
    host.set("drive", 0.0f);
    host.set("output", 1.0f);

    juce::AudioBuffer<float> impulse(2, 256);
    impulse.clear();
    impulse.setSample(0, 0, 0.8f);
    impulse.setSample(1, 0, 0.8f);
    host.process(impulse);

    double lastPeak = 0.0;
    for (int block = 0; block < 400; ++block)
    {
        juce::AudioBuffer<float> silence(2, 256);
        silence.clear();
        const auto metrics = host.process(silence);
        check(metrics.finite && metrics.peak <= 2.0, "decay remains finite");
        lastPeak = metrics.peak;
    }
    check(lastPeak < 1.0e-4, "effect decays below -80 dBFS");
    std::printf("  decay peak after 2.3 s: %.3e\n", lastPeak);

    host.processor.reset();
    juce::AudioBuffer<float> zeros(2, 256);
    zeros.clear();
    const auto zeroMetrics = host.process(zeros);
    check(zeroMetrics.peak == 0.0, "reset and silence produce digital silence");
}

void testStress()
{
    std::mt19937 random(0xC0FFEEu);
    const double rates[] { 44100.0, 48000.0, 96000.0, 192000.0 };
    for (double sampleRate : rates)
        for (int channels : { 1, 2 })
        {
            Host host;
            host.configure(sampleRate, 128, channels);
            for (int block = 0; block < 32; ++block)
            {
                for (auto& [id, parameter] : host.byId)
                    parameter->setValueNotifyingHost((block + static_cast<int>(id.size())) % 2 == 0 ? 0.0f : 1.0f);

                const int count = block % 3 == 0 ? 257 : 128;
                if (block % 2 == 0)
                {
                    juce::AudioBuffer<float> buffer(channels, count);
                    for (int channel = 0; channel < channels; ++channel)
                        for (int sample = 0; sample < count; ++sample)
                            buffer.setSample(channel, sample,
                                static_cast<float>(static_cast<int>(random() % 2001) - 1000) / 1000.0f);
                    if (block == 4)
                    {
                        buffer.setSample(0, 0, std::numeric_limits<float>::quiet_NaN());
                        buffer.setSample(0, 1, std::numeric_limits<float>::infinity());
                        buffer.setSample(0, 2, 1.0e30f);
                    }
                    const auto metrics = host.process(buffer);
                    check(metrics.finite && metrics.peak <= 2.0, "float stress safety");
                }
                else
                {
                    juce::AudioBuffer<double> buffer(channels, count);
                    for (int channel = 0; channel < channels; ++channel)
                        for (int sample = 0; sample < count; ++sample)
                            buffer.setSample(channel, sample,
                                (static_cast<int>(random() % 2001) - 1000) / 1000.0);
                    if (block == 5)
                    {
                        buffer.setSample(0, 0, std::numeric_limits<double>::quiet_NaN());
                        buffer.setSample(0, 1, std::numeric_limits<double>::infinity());
                        buffer.setSample(0, 2, 1.0e200);
                    }
                    const auto metrics = host.process(buffer);
                    check(metrics.finite && metrics.peak <= 2.0, "double stress safety");
                }
            }

            juce::AudioBuffer<float> empty(channels, 0);
            host.process(empty);
            juce::AudioBuffer<double> oversized(channels, 4096);
            oversized.clear();
            const auto metrics = host.process(oversized);
            check(metrics.finite && metrics.peak <= 2.0, "zero and oversized blocks");
            host.processor.releaseResources();
            host.processor.prepareToPlay(sampleRate, 128);
        }

    Host hostileRates;
    hostileRates.configure(44100.0, 128);
    const double invalidRates[] { 0.0, -1.0, 0.1,
        std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 1.0e308 };
    for (double sampleRate : invalidRates)
    {
        hostileRates.processor.prepareToPlay(sampleRate, 128);
        juce::AudioBuffer<float> buffer(2, 128);
        buffer.clear();
        const auto metrics = hostileRates.process(buffer);
        check(metrics.finite && metrics.peak <= 2.0, "hostile sample-rate fallback");
    }

    hostileRates.processor.prepareToPlay(44100.0, std::numeric_limits<int>::max());
    juce::AudioBuffer<float> buffer(2, 128);
    buffer.clear();
    const auto metrics = hostileRates.process(buffer);
    check(metrics.finite && metrics.peak <= 2.0, "hostile block-size preparation");
}
} // namespace

int main()
{
    juce::ScopedNoDenormals noDenormals;
    std::printf("=== Prism headless ASan+UBSan suite ===\n");
    testParameters();
    testDryAndWet();
    testState();
    testBlockPartitioning();
    testDecayAndSilence();
    testStress();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
