// Headless suite for Undertow. Pure DSP + host-facing contract checks, no GUI.
// Built by tools/headless-test/build.sh under ASan+UBSan. Expected values come
// from plugins/Undertow/DESIGN.md (parameter record), not from observed output.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <vector>

// Allocation trap: any heap allocation while processBlock runs aborts the suite.
namespace
{
bool g_trapAllocations = false;
int failures = 0;

void check(bool condition, const std::string& what)
{
    if (condition)
        std::printf("ok   %s\n", what.c_str());
    else
    {
        ++failures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

void* trappedAllocate(std::size_t bytes)
{
    if (g_trapAllocations)
    {
        std::fputs("allocation inside processBlock\n", stderr);
        std::abort();
    }
    void* pointer = std::malloc(bytes == 0 ? 1 : bytes);
    if (pointer == nullptr)
        throw std::bad_alloc();
    return pointer;
}
} // namespace

void* operator new(std::size_t bytes) { return trappedAllocate(bytes); }
void* operator new[](std::size_t bytes) { return trappedAllocate(bytes); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

namespace
{
using Signal = std::vector<double>;

juce::AudioParameterFloat* findParameter(PluginProcessor& processor, const char* name)
{
    for (auto* parameter : processor.getParameters())
        if (auto* floatParameter = dynamic_cast<juce::AudioParameterFloat*>(parameter))
            if (floatParameter->getName(64) == juce::String(name))
                return floatParameter;
    return nullptr;
}

void setValue(PluginProcessor& processor, const char* name, float value)
{
    auto* parameter = findParameter(processor, name);
    parameter->setValueNotifyingHost(parameter->getNormalisableRange().convertTo0to1(value));
}

Signal sine(double frequency, double amplitude, int count, double sampleRate)
{
    Signal out(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
        out[static_cast<size_t>(i)] = amplitude * std::sin(2.0 * 3.14159265358979323846 * frequency * i / sampleRate);
    return out;
}

Signal noise(double amplitude, int count, unsigned seed)
{
    std::mt19937 generator(seed);
    std::uniform_real_distribution<double> distribution(-amplitude, amplitude);
    Signal out(static_cast<size_t>(count));
    for (auto& sample : out)
        sample = distribution(generator);
    return out;
}

// Renders stereo (or mono) input in blocks of `blockSize` through the processor in float or double.
template <typename SampleType>
std::vector<Signal> render(PluginProcessor& processor, double sampleRate, int blockSize,
                           const std::vector<Signal>& input)
{
    const int channels = static_cast<int>(input.size());
    const int total = static_cast<int>(input[0].size());
    std::vector<Signal> output(static_cast<size_t>(channels), Signal(static_cast<size_t>(total)));

    processor.prepareToPlay(sampleRate, blockSize);
    juce::MidiBuffer midi;

    for (int start = 0; start < total; start += blockSize)
    {
        const int count = std::min(blockSize, total - start);
        juce::AudioBuffer<SampleType> buffer(channels, count);
        for (int channel = 0; channel < channels; ++channel)
            for (int i = 0; i < count; ++i)
                buffer.setSample(channel, i, static_cast<SampleType>(input[static_cast<size_t>(channel)][static_cast<size_t>(start + i)]));

        g_trapAllocations = true;
        processor.processBlock(buffer, midi);
        g_trapAllocations = false;

        for (int channel = 0; channel < channels; ++channel)
            for (int i = 0; i < count; ++i)
                output[static_cast<size_t>(channel)][static_cast<size_t>(start + i)] = static_cast<double>(buffer.getSample(channel, i));
    }
    return output;
}

double peakOf(const std::vector<Signal>& signal)
{
    double peak = 0.0;
    for (const auto& channel : signal)
        for (double sample : channel)
            peak = std::max(peak, std::abs(sample));
    return peak;
}

bool allFinite(const std::vector<Signal>& signal)
{
    for (const auto& channel : signal)
        for (double sample : channel)
            if (!(sample >= -1.0e30 && sample <= 1.0e30))
                return false;
    return true;
}

double rmsOf(const Signal& signal, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; ++i)
        sum += signal[i] * signal[i];
    return std::sqrt(sum / static_cast<double>(std::max<size_t>(1, to - from)));
}

void configureMono(PluginProcessor& processor)
{
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add(juce::AudioChannelSet::mono());
    layout.outputBuses.add(juce::AudioChannelSet::mono());
    check(processor.setBusesLayout(layout), "mono layout accepted");
}

void testDefaultsAndRanges()
{
    PluginProcessor processor;
    check(processor.getParameters().size() == 6, "six parameters exposed");

    struct Expectation { const char* name; float start; float end; float defaultValue; float centre; };
    const Expectation expectations[] = {
        { "Rate", 0.05f, 8.0f, 0.5f, 0.5f },
        { "Depth", 0.0f, 100.0f, 50.0f, -1.0f },
        { "Spin", 0.0f, 180.0f, 90.0f, -1.0f },
        { "Tone", 800.0f, 20000.0f, 12000.0f, 5000.0f },
        { "Mix", 0.0f, 100.0f, 50.0f, -1.0f },
        { "Gain", -24.0f, 6.0f, 0.0f, -1.0f },
    };

    for (const auto& expected : expectations)
    {
        auto* parameter = findParameter(processor, expected.name);
        check(parameter != nullptr, std::string(expected.name) + " exists");
        if (parameter == nullptr)
            continue;

        check(std::abs(parameter->get() - expected.defaultValue) < 1e-4f, std::string(expected.name) + " default");

        setValue(processor, expected.name, expected.start);
        check(std::abs(parameter->get() - expected.start) < 1e-3f, std::string(expected.name) + " lower endpoint");
        setValue(processor, expected.name, expected.end);
        check(std::abs(parameter->get() - expected.end) < 1e-3f, std::string(expected.name) + " upper endpoint");

        if (expected.centre > 0.0f)
        {
            const float atHalf = parameter->getNormalisableRange().convertFrom0to1(0.5f);
            check(std::abs(atHalf - expected.centre) / expected.centre < 0.01f, std::string(expected.name) + " skew centre");
        }
        setValue(processor, expected.name, expected.defaultValue);
    }
}

void testSilenceIsSilent()
{
    PluginProcessor processor;
    const std::vector<Signal> silence(2, Signal(44100, 0.0));
    const auto output = render<float>(processor, 44100.0, 512, silence);
    check(peakOf(output) == 0.0, "zero input gives exact zero output at defaults");
}

void testMixZeroIsTransparent()
{
    PluginProcessor processor;
    setValue(processor, "Mix", 0.0f);
    setValue(processor, "Gain", 0.0f);
    const std::vector<Signal> input(2, sine(330.0, 0.5, 44100, 44100.0));
    const auto output = render<double>(processor, 44100.0, 512, input);
    double worst = 0.0;
    for (size_t i = 4410; i < input[0].size(); ++i)
        worst = std::max(worst, std::abs(output[0][i] - input[0][i]));
    check(worst < 1e-6, "Mix 0% and Gain 0 dB pass the dry signal through");
}

void testBoundedAtEndpoints()
{
    struct Config { const char* label; float rate, depth, spin, tone, mix, gain; };
    const Config configs[] = {
        { "defaults", 0.5f, 50.0f, 90.0f, 12000.0f, 50.0f, 0.0f },
        { "minimum", 0.05f, 0.0f, 0.0f, 800.0f, 0.0f, -24.0f },
        { "maximum", 8.0f, 100.0f, 180.0f, 20000.0f, 100.0f, 6.0f },
        { "fast deep wet boosted", 8.0f, 100.0f, 0.0f, 20000.0f, 100.0f, 6.0f },
        { "slow spin wet", 0.05f, 100.0f, 180.0f, 800.0f, 100.0f, 6.0f },
    };

    for (const auto& config : configs)
    {
        for (int precision = 0; precision < 2; ++precision)
        {
            PluginProcessor processor;
            setValue(processor, "Rate", config.rate);
            setValue(processor, "Depth", config.depth);
            setValue(processor, "Spin", config.spin);
            setValue(processor, "Tone", config.tone);
            setValue(processor, "Mix", config.mix);
            setValue(processor, "Gain", config.gain);

            const std::vector<Signal> input = {
                noise(1.0, 88200, 0x1234u + static_cast<unsigned>(precision)),
                noise(1.0, 88200, 0x9876u + static_cast<unsigned>(precision)),
            };
            const auto output = precision == 0 ? render<float>(processor, 44100.0, 512, input)
                                               : render<double>(processor, 44100.0, 512, input);
            const std::string label = std::string(config.label) + (precision == 0 ? " float" : " double");
            check(allFinite(output), label + " finite");
            check(peakOf(output) <= 2.0, label + " peak within +6 dBFS guard");
        }
    }
}

void testDecayAfterBurst()
{
    PluginProcessor processor;
    setValue(processor, "Depth", 100.0f);
    setValue(processor, "Mix", 100.0f);
    const double sampleRate = 48000.0;
    Signal burst = noise(0.9, static_cast<int>(0.1 * sampleRate), 0xBEEFu);
    burst.resize(static_cast<size_t>(0.6 * sampleRate), 0.0);
    const std::vector<Signal> input(2, burst);
    const auto output = render<float>(processor, sampleRate, 256, input);
    const size_t quietFrom = static_cast<size_t>(0.2 * sampleRate);
    double tailPeak = 0.0;
    for (size_t i = quietFrom; i < output[0].size(); ++i)
        tailPeak = std::max(tailPeak, std::abs(output[0][i]));
    check(tailPeak < 1e-6, "output decays to silence 100 ms after the input stops");
}

void testPartitionInvariance()
{
    const double sampleRate = 44100.0;
    const std::vector<Signal> input = { noise(0.5, 22050, 0xCAFEu), noise(0.5, 22050, 0xF00Du) };

    PluginProcessor reference;
    setValue(reference, "Rate", 3.0f);
    setValue(reference, "Depth", 100.0f);
    setValue(reference, "Mix", 100.0f);
    const auto expected = render<double>(reference, sampleRate, 512, input);

    for (int blockSize : { 37, 1 })
    {
        PluginProcessor processor;
        setValue(processor, "Rate", 3.0f);
        setValue(processor, "Depth", 100.0f);
        setValue(processor, "Mix", 100.0f);
        const auto actual = render<double>(processor, sampleRate, blockSize, input);
        double worst = 0.0;
        for (size_t channel = 0; channel < expected.size(); ++channel)
            for (size_t i = 0; i < expected[channel].size(); ++i)
                worst = std::max(worst, std::abs(expected[channel][i] - actual[channel][i]));
        check(worst < 1e-6, "block size " + std::to_string(blockSize) + " matches 512 render");
    }
}

void testRateInvariance()
{
    for (double sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        PluginProcessor processor;
        setValue(processor, "Mix", 100.0f);
        const std::vector<Signal> input(2, sine(440.0, 0.5, static_cast<int>(sampleRate * 0.5), sampleRate));
        const auto output = render<float>(processor, sampleRate, 512, input);
        const std::string label = std::to_string(static_cast<int>(sampleRate)) + " Hz";
        check(allFinite(output), label + " finite");
        check(peakOf(output) <= 2.0, label + " bounded");
        check(rmsOf(output[0], output[0].size() / 2, output[0].size()) > 0.05, label + " alive");
    }
}

void testHostileInput()
{
    PluginProcessor processor;
    setValue(processor, "Mix", 100.0f);
    Signal input = noise(0.5, 4096, 0xDEADu);
    input[10] = std::nan("");
    input[20] = std::numeric_limits<double>::infinity();
    input[30] = -std::numeric_limits<double>::infinity();
    input[40] = 1.0e30;
    input[50] = -1.0e30;
    const auto output = render<double>(processor, 44100.0, 512, { input, input });
    check(allFinite(output), "NaN, Inf and huge samples never reach the output");
    check(peakOf(output) <= 2.0, "hostile input stays within the output guard");
}

void testMonoLayout()
{
    PluginProcessor processor;
    configureMono(processor);
    setValue(processor, "Mix", 100.0f);
    const auto output = render<float>(processor, 44100.0, 512, { sine(220.0, 0.5, 44100, 44100.0) });
    check(allFinite(output) && rmsOf(output[0], 22050, 44100) > 0.05, "mono processing alive");
}

void testStateRoundTrip()
{
    PluginProcessor source;
    setValue(source, "Rate", 2.5f);
    setValue(source, "Depth", 80.0f);
    setValue(source, "Spin", 45.0f);
    setValue(source, "Tone", 3000.0f);
    setValue(source, "Mix", 35.0f);
    setValue(source, "Gain", -6.0f);

    juce::MemoryBlock state;
    source.getStateInformation(state);

    PluginProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(std::abs(findParameter(restored, "Rate")->get() - 2.5f) < 1e-3f, "state restores Rate");
    check(std::abs(findParameter(restored, "Tone")->get() - 3000.0f) < 1.0f, "state restores Tone");
    check(std::abs(findParameter(restored, "Gain")->get() + 6.0f) < 1e-3f, "state restores Gain");
    check(std::abs(findParameter(restored, "Mix")->get() - 35.0f) < 1e-2f, "state restores Mix");
}

void testHostileState()
{
    PluginProcessor processor;
    const char* garbage = "\x01\x02 not xml at all";
    processor.setStateInformation(garbage, static_cast<int>(std::strlen(garbage)));
    check(std::abs(findParameter(processor, "Mix")->get() - 50.0f) < 1e-4f, "garbage state keeps defaults");

    // Hosts hand back JUCE's binary-wrapped XML: magic, length, XML text, NUL. The magic is taken from a real state block.
    juce::MemoryBlock validState;
    PluginProcessor donor;
    donor.getStateInformation(validState);
    const std::string hostile = "<undertow mix=\"nan\" rate=\"7.5\" gain=\"-1e300\" tone=\"0.25\"/>";
    juce::MemoryBlock hostileState;
    hostileState.append(validState.getData(), 4);
    const auto length = static_cast<juce::uint32>(hostile.size());
    const juce::uint8 lengthBytes[4] = { static_cast<juce::uint8>(length & 0xFFu), static_cast<juce::uint8>((length >> 8) & 0xFFu),
                                         static_cast<juce::uint8>((length >> 16) & 0xFFu), static_cast<juce::uint8>((length >> 24) & 0xFFu) };
    hostileState.append(lengthBytes, 4);
    hostileState.append(hostile.data(), hostile.size());
    const juce::uint8 terminator = 0;
    hostileState.append(&terminator, 1);
    processor.setStateInformation(hostileState.getData(), static_cast<int>(hostileState.getSize()));
    check(std::abs(findParameter(processor, "Mix")->get() - 50.0f) < 1e-4f, "NaN state value ignored");
    check(std::abs(findParameter(processor, "Rate")->get() - 8.0f) < 1e-3f, "out-of-range state value clamps to the range");

    const auto output = render<float>(processor, 44100.0, 512, { sine(200.0, 0.8, 22050, 44100.0) });
    check(allFinite(output) && peakOf(output) <= 2.0, "processing after hostile state stays bounded");
}
} // namespace

int main()
{
    juce::ScopedNoDenormals noDenormals;

    testDefaultsAndRanges();
    testSilenceIsSilent();
    testMixZeroIsTransparent();
    testBoundedAtEndpoints();
    testDecayAfterBurst();
    testPartitionInvariance();
    testRateInvariance();
    testHostileInput();
    testMonoLayout();
    testStateRoundTrip();
    testHostileState();

    std::printf("failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
