// Headless DSP tests for the Undertow engine. Pure C++; no JUCE, audio device or files.
// Build from the repo root with: g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined
//   -fno-sanitize-recover=all -Iplugins/Undertow/source plugins/Undertow/tests/tests.cpp
//   -o plugins/Undertow/build/undertow_tests

#include "UndertowDSP.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>
#include <vector>

namespace
{
bool gTrapAllocations = false;
long gAllocationCount = 0;
int gFailures = 0;

void check(bool condition, const char* what)
{
    std::printf("%s  %s\n", condition ? "PASS" : "FAIL", what);
    if (!condition)
        ++gFailures;
}

struct Setup
{
    double size = 0.5;
    double decay = 2.5;
    double sink = 0.0;
    double damp = 18000.0;
    double mix = 1.0;
};

undertow::Engine makeEngine(double sampleRate, const Setup& setup)
{
    undertow::Engine engine;
    engine.prepare(sampleRate);
    engine.setParameters(setup.size, setup.decay, setup.sink, setup.damp, setup.mix);
    engine.snapControls();
    return engine;
}

std::vector<float> noise(std::size_t count, float amplitude, unsigned seed)
{
    std::mt19937 generator(seed);
    std::uniform_real_distribution<float> distribution(-amplitude, amplitude);
    std::vector<float> values(count);
    for (auto& value : values)
        value = distribution(generator);
    return values;
}

double peakOf(const std::vector<float>& values, std::size_t begin, std::size_t end)
{
    double peak = 0.0;
    for (std::size_t i = begin; i < end && i < values.size(); ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(values[i])));
    return peak;
}

bool allFinite(const std::vector<float>& values)
{
    for (float value : values)
        if (!(value >= -1.0e30f && value <= 1.0e30f))
            return false;
    return true;
}

// Impulse into both channels, return the left output.
std::vector<float> impulseResponse(undertow::Engine& engine, std::size_t length)
{
    std::vector<float> left(length, 0.0f), right(length, 0.0f);
    left[0] = 1.0f;
    right[0] = 1.0f;
    engine.process(left.data(), right.data(), static_cast<int>(length));
    return left;
}

// Count sign changes in [begin, end).
double zeroCrossingRate(const std::vector<float>& values, std::size_t begin, std::size_t end)
{
    std::size_t crossings = 0;
    for (std::size_t i = begin + 1; i < end; ++i)
        if ((values[i - 1] < 0.0f) != (values[i] < 0.0f))
            ++crossings;
    return static_cast<double>(crossings) / static_cast<double>(end - begin);
}

void testFirstArrivalMatchesShortestLine()
{
    // Size 0 scales the shortest line (23.3 ms) by 0.25, so the first echo lands at 5.825 ms.
    const double expectedMs = 23.3 * 0.25;
    for (double sampleRate : { 44100.0, 96000.0 })
    {
        Setup setup;
        setup.size = 0.0;
        setup.sink = 0.0;
        auto engine = makeEngine(sampleRate, setup);
        const auto response = impulseResponse(engine, static_cast<std::size_t>(sampleRate * 0.02));

        std::size_t arrival = 0;
        while (arrival < response.size() && std::fabs(response[arrival]) < 1.0e-9f)
            ++arrival;

        const double expectedSamples = expectedMs * 0.001 * sampleRate;
        const bool close = std::fabs(static_cast<double>(arrival) - expectedSamples) <= 2.0;
        std::printf("      arrival %zu samples, expected %.1f at %.0f Hz\n", arrival, expectedSamples, sampleRate);
        check(close, "first echo arrives at the scaled line length at every sample rate");
    }
}

void testDecayMeansWhatItSays()
{
    // Feedback is set so a loop of mean length L loses 60 dB in decay seconds.
    const double sampleRate = 44100.0;
    for (double decay : { 1.0, 3.0 })
    {
        Setup setup;
        setup.size = 0.5;
        setup.sink = 0.0;
        setup.decay = decay;
        auto engine = makeEngine(sampleRate, setup);
        const auto response = impulseResponse(engine, static_cast<std::size_t>(sampleRate * (decay + 1.0)));

        const std::size_t windowSamples = static_cast<std::size_t>(sampleRate * 0.02);
        double peakLevel = 0.0;
        std::size_t peakWindow = 0;
        std::vector<double> levels;
        for (std::size_t start = 0; start + windowSamples <= response.size(); start += windowSamples)
        {
            double sum = 0.0;
            for (std::size_t i = start; i < start + windowSamples; ++i)
                sum += static_cast<double>(response[i]) * response[i];
            const double level = std::sqrt(sum / static_cast<double>(windowSamples));
            levels.push_back(level);
            if (level > peakLevel)
            {
                peakLevel = level;
                peakWindow = levels.size() - 1;
            }
        }

        double timeTo60dB = -1.0;
        for (std::size_t w = peakWindow; w < levels.size(); ++w)
        {
            if (levels[w] <= peakLevel * 1.0e-3)
            {
                timeTo60dB = static_cast<double>(w - peakWindow) * 0.02;
                break;
            }
        }
        std::printf("      decay %.1f s -> measured 60 dB fall %.2f s\n", decay, timeTo60dB);
        check(timeTo60dB > 0.0 && std::fabs(timeTo60dB - decay) < 0.15 * decay,
              "decay time lands within 15% of the Decay setting (Sink 0)");
    }
}

void testSinkLowersTheTail()
{
    const double sampleRate = 44100.0;
    const std::size_t burstSamples = static_cast<std::size_t>(sampleRate * 0.1);
    const std::size_t tailBegin = static_cast<std::size_t>(sampleRate * 0.5);
    const std::size_t tailEnd = static_cast<std::size_t>(sampleRate * 1.5);

    double rates[2] {};
    for (int index = 0; index < 2; ++index)
    {
        Setup setup;
        setup.size = 0.5;
        setup.decay = 3.0;
        setup.sink = index == 0 ? 0.0 : 12.0;  // st/s
        auto engine = makeEngine(sampleRate, setup);

        std::vector<float> left(tailEnd, 0.0f), right(tailEnd, 0.0f);
        for (std::size_t i = 0; i < burstSamples; ++i)
        {
            const float value = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979 * 1000.0 * static_cast<double>(i) / sampleRate));
            left[i] = value;
            right[i] = value;
        }
        engine.process(left.data(), right.data(), static_cast<int>(tailEnd));
        rates[index] = zeroCrossingRate(left, tailBegin, tailEnd);
    }
    std::printf("      tail zero-crossing rate: sink 0 = %.4f, sink 12 = %.4f\n", rates[0], rates[1]);
    check(rates[1] < 0.6 * rates[0], "Sink 12 st/s drops the tail well below the un-sunk tail");
}

void testBlockSizeInvariance()
{
    const double sampleRate = 48000.0;
    const std::size_t total = 8192;
    const auto inputLeft = noise(total, 0.5f, 7u);
    const auto inputRight = noise(total, 0.5f, 11u);

    Setup setup;
    setup.sink = 6.0;
    auto whole = makeEngine(sampleRate, setup);
    auto chunked = makeEngine(sampleRate, setup);

    auto wholeLeft = inputLeft;
    auto wholeRight = inputRight;
    whole.process(wholeLeft.data(), wholeRight.data(), static_cast<int>(total));

    auto chunkLeft = inputLeft;
    auto chunkRight = inputRight;
    const std::size_t chunks[] { 37, 1, 512, 3, 1024 };
    std::size_t position = 0;
    std::size_t chunkIndex = 0;
    while (position < total)
    {
        const std::size_t length = std::min(chunks[chunkIndex % 5], total - position);
        chunked.process(chunkLeft.data() + position, chunkRight.data() + position, static_cast<int>(length));
        position += length;
        ++chunkIndex;
    }

    bool identical = true;
    for (std::size_t i = 0; i < total; ++i)
        identical = identical && wholeLeft[i] == chunkLeft[i] && wholeRight[i] == chunkRight[i];
    check(identical, "output is identical for any host block partition");
}

void testDryPassThroughAtZeroMix()
{
    Setup setup;
    setup.mix = 0.0;
    auto engine = makeEngine(44100.0, setup);
    const auto input = noise(4096, 0.9f, 3u);
    auto left = input;
    auto right = input;
    engine.process(left.data(), right.data(), static_cast<int>(input.size()));
    bool exact = true;
    for (std::size_t i = 0; i < input.size(); ++i)
        exact = exact && left[i] == input[i] && right[i] == input[i];
    check(exact, "Mix 0% passes the dry signal through bit-exact");
}

void testSilenceStaysSilent()
{
    Setup setup;
    auto engine = makeEngine(44100.0, setup);
    std::vector<float> left(16384, 0.0f), right(16384, 0.0f);
    engine.process(left.data(), right.data(), static_cast<int>(left.size()));
    check(peakOf(left, 0, left.size()) == 0.0 && peakOf(right, 0, right.size()) == 0.0,
          "silence in gives exact silence out");
}

void testExtremesStayBounded()
{
    const double sampleRates[] { 44100.0, 192000.0 };
    const double sizes[] { 0.0, 1.0 };
    const double decays[] { 0.2, 12.0 };
    const double sinks[] { 0.0, 12.0 };
    const double damps[] { 1500.0, 18000.0 };
    double worstPeak = 0.0;
    bool finite = true;

    gAllocationCount = 0;
    for (double sampleRate : sampleRates)
    {
        for (double size : sizes)
            for (double decay : decays)
                for (double sink : sinks)
                    for (double damp : damps)
                        for (double mix : { 0.0, 1.0 })
                        {
                            Setup setup { size, decay, sink, damp, mix };
                            auto engine = makeEngine(sampleRate, setup);
                            const std::size_t inputSamples = static_cast<std::size_t>(sampleRate * 1.0);
                            const std::size_t totalSamples = static_cast<std::size_t>(sampleRate * 3.0);
                            const auto source = noise(inputSamples, 1.0f, 99u);
                            std::vector<float> left(totalSamples, 0.0f), right(totalSamples, 0.0f);
                            for (std::size_t i = 0; i < inputSamples; ++i)
                            {
                                left[i] = source[i];
                                right[i] = -source[i];
                            }
                            gTrapAllocations = true;
                            engine.process(left.data(), right.data(), static_cast<int>(totalSamples));
                            gTrapAllocations = false;
                            worstPeak = std::max(worstPeak, peakOf(left, 0, totalSamples));
                            worstPeak = std::max(worstPeak, peakOf(right, 0, totalSamples));
                            finite = finite && allFinite(left) && allFinite(right);
                        }
    }
    std::printf("      worst peak across the parameter grid: %.3f\n", worstPeak);
    check(finite, "every parameter corner stays finite");
    check(worstPeak < 2.0, "every parameter corner stays below the +6 dBFS guard");
    check(gAllocationCount == 0, "processing never allocates on the audio path");
}

void testDoublePrecisionMatchesFloat()
{
    Setup setup;
    setup.sink = 4.0;
    auto floatEngine = makeEngine(44100.0, setup);
    auto doubleEngine = makeEngine(44100.0, setup);

    const auto source = noise(4096, 0.7f, 5u);
    auto floatLeft = source;
    auto floatRight = source;
    floatEngine.process(floatLeft.data(), floatRight.data(), static_cast<int>(source.size()));

    std::vector<double> doubleLeft(source.begin(), source.end());
    std::vector<double> doubleRight(source.begin(), source.end());
    doubleEngine.process(doubleLeft.data(), doubleRight.data(), static_cast<int>(source.size()));

    double maxDifference = 0.0;
    for (std::size_t i = 0; i < source.size(); ++i)
        maxDifference = std::max(maxDifference, std::fabs(doubleLeft[i] - static_cast<double>(floatLeft[i])));
    check(maxDifference < 1.0e-6, "double-precision path matches the float path");
}

} // namespace

void* operator new(std::size_t size)
{
    if (gTrapAllocations)
        ++gAllocationCount;
    void* pointer = std::malloc(size == 0 ? 1 : size);
    if (pointer == nullptr)
        throw std::bad_alloc();
    return pointer;
}

void operator delete(void* pointer) noexcept
{
    std::free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

int main()
{
    testSilenceStaysSilent();
    testDryPassThroughAtZeroMix();
    testFirstArrivalMatchesShortestLine();
    testDecayMeansWhatItSays();
    testSinkLowersTheTail();
    testBlockSizeInvariance();
    testDoublePrecisionMatchesFloat();
    testExtremesStayBounded();

    std::printf("%s (%d failure%s)\n", gFailures == 0 ? "ALL PASSED" : "FAILED", gFailures, gFailures == 1 ? "" : "s");
    return gFailures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
