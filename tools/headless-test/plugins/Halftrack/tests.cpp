// Headless tests for Halftrack's host wrapper and feed-forward ADT engine.
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;
int failures = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void expect(bool condition, const std::string& message)
{
    if (!condition)
        fail(message);
}

struct BlockResult
{
    double rms = 0.0;
    double peak = 0.0;
    double dc = 0.0;
    bool finite = true;
    int samples = 0;
};

struct Host
{
    PluginProcessor proc;
    double sampleRate = 44100.0;
    double phaseLeft = 0.0;
    double phaseRight = 0.0;
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> parameters;

    Host() { indexParameters(); }

    void indexParameters()
    {
        parameters.clear();
        byId.clear();
        for (auto* parameter : proc.getParameters())
        {
            parameters.push_back(parameter);
            if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                byId[withID->paramID.toStdString()] = parameter;
        }
    }

    void setNorm(const char* id, float value)
    {
        const auto found = byId.find(id);
        if (found == byId.end())
        {
            fail(std::string("unknown parameter ") + id);
            return;
        }
        found->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    float norm(const char* id) const
    {
        const auto found = byId.find(id);
        return found == byId.end() ? -1.0f : found->second->getValue();
    }

    void setDefaults()
    {
        for (auto* parameter : parameters)
            parameter->setValueNotifyingHost(parameter->getDefaultValue());
        proc.reset();
    }

    void setWetProbe()
    {
        setDefaults();
        setNorm("mix", 1.0f);
        setNorm("humanize", 0.55f);
        setNorm("wow", 0.45f);
        setNorm("flutter", 0.35f);
        setNorm("drive", 0.25f);
        setNorm("warmth", 0.25f);
        proc.reset();
    }

    void setAllMax()
    {
        for (auto* parameter : parameters)
            parameter->setValueNotifyingHost(1.0f);
        proc.reset();
    }

    bool configure(double rate, int block, int channels = 2)
    {
        sampleRate = rate;
        phaseLeft = phaseRight = 0.0;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const auto prepared = proc.setBusesLayout(layout);
        const auto safeBlock = std::max(1, block);
        proc.setRateAndBufferSizeDetails(rate, safeBlock);
        proc.prepareToPlay(rate, safeBlock);
        return prepared;
    }

    template <typename T>
    BlockResult run(int frames, int channels = 2, int mode = 0, std::vector<double>* capture = nullptr)
    {
        const auto inputChannels = proc.getChannelCountOfBus(true, 0);
        const auto outputChannels = proc.getChannelCountOfBus(false, 0);
        const auto bufferChannels = std::max(1, std::max(inputChannels, outputChannels));
        juce::AudioBuffer<T> buffer(bufferChannels, frames);
        buffer.clear();

        for (int i = 0; i < frames; ++i)
        {
            double left = 0.0, right = 0.0;
            if (mode == 0)
            {
                left = 0.4 * std::sin(twoPi * phaseLeft);
                right = 0.3 * std::sin(twoPi * phaseRight);
                phaseLeft += 440.0 / sampleRate;
                phaseRight += 660.0 / sampleRate;
                phaseLeft -= std::floor(phaseLeft);
                phaseRight -= std::floor(phaseRight);
            }
            else if (mode == 1)
            {
                left = right = 0.25;
            }
            else if (mode == 2)
            {
                left = (i % 7 == 0) ? std::numeric_limits<double>::quiet_NaN()
                                    : (i % 5 == 0 ? -1.0e6 : 1.0e6);
                right = (i % 11 == 0) ? std::numeric_limits<double>::infinity()
                                      : (i % 3 == 0 ? -1.0e6 : 1.0e6);
            }
            if (inputChannels > 0)
                buffer.setSample(0, i, static_cast<T>(left));
            if (inputChannels > 1)
                buffer.setSample(1, i, static_cast<T>(right));
        }

        proc.processBlock(buffer, midi);
        BlockResult result;
        result.samples = frames * outputChannels;
        if (capture != nullptr)
            capture->assign(static_cast<size_t>(result.samples), 0.0);
        double sum = 0.0, dcSum = 0.0;
        long long count = 0;
        for (int channel = 0; channel < outputChannels; ++channel)
        {
            const auto* data = buffer.getReadPointer(channel);
            for (int i = 0; i < frames; ++i)
            {
                const auto value = static_cast<double>(data[i]);
                if (capture != nullptr)
                    (*capture)[static_cast<size_t>(i * outputChannels + channel)] = value;
                if (!std::isfinite(value))
                {
                    result.finite = false;
                    continue;
                }
                result.peak = std::max(result.peak, std::abs(value));
                sum += value * value;
                dcSum += value;
                ++count;
            }
        }
        if (count > 0)
        {
            result.rms = std::sqrt(sum / static_cast<double>(count));
            result.dc = dcSum / static_cast<double>(count);
        }
        return result;
    }

    BlockResult runFloat(int frames, int channels = 2, int mode = 0, std::vector<double>* capture = nullptr)
    {
        return run<float>(frames, channels, mode, capture);
    }

    BlockResult runDouble(int frames, int channels = 2, int mode = 0, std::vector<double>* capture = nullptr)
    {
        return run<double>(frames, channels, mode, capture);
    }
};

void checkBlock(const BlockResult& result, const std::string& context)
{
    expect(result.finite, context + ": non-finite output");
    expect(result.peak <= 2.0, context + ": safety clamp exceeded");
}

void testMetadata()
{
    std::printf("[test] metadata and parameter record\n");
    Host host;
    expect(host.parameters.size() == 12, "expected twelve parameters");
    expect(host.proc.getNumPrograms() == 1, "program count");
    expect(host.proc.getProgramName(0) == "Default", "default program name");
    expect(host.proc.supportsDoublePrecisionProcessing(), "double precision support");

    const char* ids[] { "lag", "humanize", "rate", "width", "wow", "flutter",
                        "drive", "warmth", "tone", "lowcut", "mix", "output" };
    for (const auto* id : ids)
        expect(host.byId.find(id) != host.byId.end(), std::string("missing ID ") + id);

    const auto* lag = dynamic_cast<const juce::AudioParameterFloat*>(host.byId["lag"]);
    expect(lag != nullptr, "lag must be a float parameter");
    if (lag != nullptr)
    {
        expect(lag->getNormalisableRange().start == 5.0f, "lag minimum");
        expect(lag->getNormalisableRange().end == 40.0f, "lag maximum");
        expect(lag->get() == 18.0f, "lag default");
    }

    const auto* rate = dynamic_cast<const juce::AudioParameterFloat*>(host.byId["rate"]);
    expect(rate != nullptr, "rate must be a float parameter");
    if (rate != nullptr)
    {
        const auto& range = rate->getNormalisableRange();
        const auto middle = range.convertFrom0to1(0.5f);
        expect(std::abs(middle - std::sqrt(0.05f * 8.0f)) < 0.001f, "rate must use a true log taper");
        expect(range.convertFrom0to1(0.0f) == range.start, "log minimum endpoint");
        expect(range.convertFrom0to1(1.0f) == range.end, "log maximum endpoint");
    }
}

void testSmokeAndWet()
{
    std::printf("[test] float/double smoke and wet probe\n");
    Host host;
    expect(host.configure(44100.0, 512), "stereo configuration");
    host.setDefaults();
    for (int block = 0; block < 80; ++block)
        checkBlock(host.runFloat(512), "default float");
    host.setWetProbe();
    double wetEnergy = 0.0;
    for (int block = 0; block < 80; ++block)
    {
        const auto result = host.runFloat(512);
        checkBlock(result, "wet float");
        wetEnergy += result.rms;
    }
    expect(wetEnergy > 1.0e-3, "wet probe is audible");
    for (int block = 0; block < 40; ++block)
        checkBlock(host.runDouble(512), "wet double");
}

void testExactDryAndWet()
{
    std::printf("[test] exact mix neutrals\n");
    Host host;
    expect(host.configure(44100.0, 256), "dry configuration");
    host.setDefaults();
    host.setNorm("mix", 0.0f);
    host.proc.reset();
    for (int block = 0; block < 8; ++block)
    {
        std::vector<double> output;
        const auto result = host.runFloat(128, 2, 1, &output);
        checkBlock(result, "dry neutral");
        for (const auto value : output)
            expect(value == 0.25, "mix=0 must be bit-exact dry");
    }

    host.setWetProbe();
    double energy = 0.0;
    for (int block = 0; block < 40; ++block)
        energy += host.runFloat(256).rms;
    expect(energy > 1.0e-3, "mix=100 must render the wet path");
}

void setCustom(Host& host)
{
    host.setDefaults();
    host.setNorm("lag", 0.7f);
    host.setNorm("humanize", 0.2f);
    host.setNorm("rate", 0.8f);
    host.setNorm("width", 1.0f);
    host.setNorm("wow", 0.4f);
    host.setNorm("flutter", 0.6f);
    host.setNorm("drive", 0.3f);
    host.setNorm("warmth", 0.4f);
    host.setNorm("tone", 0.2f);
    host.setNorm("lowcut", 0.7f);
    host.setNorm("mix", 0.8f);
    host.setNorm("output", 0.6f);
    host.proc.reset();
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip and corrupt state\n");
    Host first, second;
    expect(first.configure(44100.0, 256) && second.configure(44100.0, 256), "state configuration");
    setCustom(first);
    juce::MemoryBlock state;
    first.proc.getStateInformation(state);
    second.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    first.proc.reset();
    second.proc.reset();
    for (const auto* id : { "lag", "humanize", "rate", "width", "wow", "flutter",
                            "drive", "warmth", "tone", "lowcut", "mix", "output" })
        expect(std::abs(first.norm(id) - second.norm(id)) < 1.0e-6f, std::string("state value ") + id);

    first.phaseLeft = first.phaseRight = second.phaseLeft = second.phaseRight = 0.0;
    for (int block = 0; block < 8; ++block)
    {
        std::vector<double> a, b;
        checkBlock(first.runFloat(256, 2, 0, &a), "state first render");
        checkBlock(second.runFloat(256, 2, 0, &b), "state second render");
        expect(a.size() == b.size(), "state render sizes");
        for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
            expect(std::abs(a[i] - b[i]) < 1.0e-6, "state render mismatch");
    }

    second.proc.setStateInformation(nullptr, 0);
    juce::XmlElement corrupt("halftrack");
    corrupt.setAttribute("lag", std::numeric_limits<double>::quiet_NaN());
    juce::MemoryBlock corruptData;
    juce::AudioProcessor::copyXmlToBinary(corrupt, corruptData);
    second.proc.setStateInformation(corruptData.getData(), static_cast<int>(corruptData.getSize()));
    checkBlock(second.runFloat(256), "corrupt state");
}

void testEndpointsAndHostileInput()
{
    std::printf("[test] endpoints, all-max and hostile input\n");
    Host host;
    expect(host.configure(44100.0, 256), "endpoint configuration");
    for (const auto& entry : host.byId)
    {
        for (const float value : { 0.0f, 0.5f, 1.0f })
        {
            host.setDefaults();
            host.setNorm(entry.first.c_str(), value);
            host.proc.reset();
            for (int block = 0; block < 5; ++block)
                checkBlock(host.runFloat(128), entry.first + " endpoint");
        }
    }

    host.setAllMax();
    for (int block = 0; block < 20; ++block)
        checkBlock(host.runFloat(256, 2, 2), "hostile all-max");
    host.setWetProbe();
    for (int block = 0; block < 20; ++block)
        checkBlock(host.runDouble(256, 2, 2), "hostile double");
}

void testLifecycleAndRates()
{
    std::printf("[test] lifecycle, layouts, rates and block sizes\n");
    for (const double rate : { 8000.0, 44100.0, 192000.0, 384000.0 })
    {
        for (const int block : { 0, 1, 127, 512, 5000 })
        {
            Host host;
            expect(host.configure(rate, block), "rate/block configuration");
            host.setWetProbe();
            checkBlock(host.runFloat(block), "rate/block float");
            checkBlock(host.runDouble(block), "rate/block double");
        }
    }
    Host mono;
    expect(mono.configure(48000.0, 128, 1), "mono configuration");
    mono.setWetProbe();
    checkBlock(mono.runFloat(128, 1), "mono float");
    checkBlock(mono.runDouble(128, 1), "mono double");
}

void testBlockInvariance()
{
    std::printf("[test] constant-setting block partition invariance\n");
    Host a, b;
    expect(a.configure(44100.0, 512) && b.configure(44100.0, 127), "invariance configuration");
    a.setWetProbe();
    b.setWetProbe();
    a.phaseLeft = a.phaseRight = b.phaseLeft = b.phaseRight = 0.0;
    std::vector<double> allA, allB;
    for (int block = 0; block < 8; ++block)
    {
        std::vector<double> part;
        checkBlock(a.runFloat(512, 2, 0, &part), "invariance 512");
        allA.insert(allA.end(), part.begin(), part.end());
    }
    for (int block = 0; block < 32; ++block)
    {
        std::vector<double> part;
        checkBlock(b.runFloat(127, 2, 0, &part), "invariance 127");
        allB.insert(allB.end(), part.begin(), part.end());
        if (block == 31)
        {
            std::vector<double> remainder;
            checkBlock(b.runFloat(32, 2, 0, &remainder), "invariance remainder");
            allB.insert(allB.end(), remainder.begin(), remainder.end());
        }
    }
    expect(allA.size() == allB.size(), "invariance capture sizes");
    const auto common = std::min(allA.size(), allB.size());
    expect(common > 0, "invariance captures");
    for (size_t i = 0; i < common; ++i)
        expect(std::abs(allA[i] - allB[i]) < 1.0e-5, "block partition mismatch");
}

void testDecay()
{
    std::printf("[test] excitation decay\n");
    Host host;
    expect(host.configure(44100.0, 512), "decay configuration");
    host.setWetProbe();
    BlockResult settled;
    for (int block = 0; block < 174; ++block)
    {
        settled = host.runFloat(512, 2, 1);
        checkBlock(settled, "DC excitation");
    }
    expect(std::abs(settled.dc) < 1.0e-4, "settled output must not retain DC");
    for (int block = 0; block < 86; ++block)
        checkBlock(host.runFloat(512, 2, 3), "one-second silence");
    std::vector<double> tail;
    for (int block = 0; block < 22; ++block)
    {
        std::vector<double> part;
        checkBlock(host.runFloat(512, 2, 3, &part), "settled silence");
        tail.insert(tail.end(), part.begin(), part.end());
    }
    double sum = 0.0;
    for (const auto value : tail)
        sum += value * value;
    const auto rms = tail.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(tail.size()));
    std::printf("  [note] decay tail RMS %.9g\n", rms);
    expect(rms < 1.0e-4, "output must decay after excitation");
}

void testFuzz(int rounds)
{
    std::printf("[test] randomized automation, rounds=%d\n", rounds);
    std::mt19937 random(0x48414c54u);
    for (int round = 0; round < rounds; ++round)
    {
        Host host;
        expect(host.configure(44100.0, 256), "fuzz configuration");
        for (int set = 0; set < 30; ++set)
        {
            for (auto* parameter : host.parameters)
                parameter->setValueNotifyingHost(static_cast<float>(random()) / static_cast<float>(random.max()));
            host.proc.reset();
            for (int block = 0; block < 3; ++block)
                checkBlock(host.runFloat(128 + block * 37, 2, set % 3), "random automation");
        }
    }
}
} // namespace

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;
    std::printf("Halftrack headless harness, rounds=%d\n", rounds);
    testMetadata();
    testSmokeAndWet();
    testExactDryAndWet();
    testStateRoundTrip();
    testEndpointsAndHostileInput();
    testLifecycleAndRates();
    testBlockInvariance();
    testDecay();
    testFuzz(rounds);
    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
