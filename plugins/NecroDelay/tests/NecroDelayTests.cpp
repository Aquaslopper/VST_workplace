// Headless DSP checks for Necronomicon. Run with plugins/NecroDelay/tests/run.sh.
// Not part of CMake or CI: the APVTS wrapper and VST3 validation are left to pluginval.

#include "NecroDelayDSP.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

namespace
{
int failures = 0;

#define CHECK(condition, message)                                                  \
    do                                                                             \
    {                                                                              \
        if (!(condition))                                                          \
        {                                                                          \
            ++failures;                                                            \
            std::printf("FAIL line %d: %s\n", __LINE__, message);                  \
        }                                                                          \
    } while (false)

necro::Controls dryDelay(double timeMs)
{
    necro::Controls controls;
    controls.timeMs = timeMs;
    controls.feedbackPercent = 0.0;
    controls.biteHz = 18000.0;
    controls.warpPercent = 0.0;
    controls.spineCount = 0;
    controls.pulsePercent = 0.0;
    controls.mixPercent = 100.0;
    return controls;
}

necro::Controls everythingOn()
{
    necro::Controls controls;
    controls.timeMs = 1000.0;
    controls.feedbackPercent = 100.0;
    controls.biteHz = 18000.0;
    controls.warpPercent = 100.0;
    controls.spineCount = 8;
    controls.pulsePercent = 100.0;
    controls.mixPercent = 100.0;
    return controls;
}

template <typename Sample>
void processInBlocks(necro::Engine<Sample>& engine, std::vector<std::vector<Sample>>& channels,
                     int blockSize, const necro::Controls& controls)
{
    const int total = static_cast<int>(channels[0].size());
    const int numChannels = static_cast<int>(channels.size());
    for (int start = 0; start < total; start += blockSize)
    {
        const int length = juce::jmin(blockSize, total - start);
        engine.setControls(controls);
        std::array<Sample*, necro::kMaxChannels> pointers {};
        for (int channel = 0; channel < numChannels; ++channel)
            pointers[static_cast<size_t>(channel)] = channels[static_cast<size_t>(channel)].data() + start;
        engine.process(pointers.data(), numChannels, length);
    }
}

// Impulse at sample 0 on both channels; returns the channel-0 output.
template <typename Sample>
std::vector<Sample> impulseResponse(double sampleRate, const necro::Controls& controls, int length)
{
    necro::Engine<Sample> engine;
    engine.prepare(sampleRate, 512, controls);
    std::vector<std::vector<Sample>> channels(2, std::vector<Sample>(static_cast<size_t>(length), Sample(0)));
    channels[0][0] = Sample(1);
    channels[1][0] = Sample(1);
    processInBlocks(engine, channels, 512, controls);
    return channels[0];
}

int peakIndex(const std::vector<float>& signal, int from, int to)
{
    int best = from;
    for (int i = from; i < to; ++i)
        if (std::abs(signal[static_cast<size_t>(i)]) > std::abs(signal[static_cast<size_t>(best)]))
            best = i;
    return best;
}

void testDelayAccuracy()
{
    const double rates[] = { 44100.0, 48000.0, 96000.0 };
    const double times[] = { 10.0, 350.0, 1000.0 };
    for (const double rate : rates)
    {
        for (const double time : times)
        {
            const int length = static_cast<int>(rate * 1.5);
            const auto response = impulseResponse<float>(rate, dryDelay(time), length);
            const double expected = time * 0.001 * rate;
            const int peak = peakIndex(response, 0, length);
            std::printf("delay %6.0f ms @ %6.0f Hz: peak at sample %d (expected %.1f)\n", time, rate, peak, expected);
            CHECK(std::abs(static_cast<double>(peak) - expected) <= 1.0, "delay time is off by more than one sample");
        }
    }
}

void testMixZeroIsDry()
{
    std::mt19937 random(7);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    const int length = 48000;
    std::vector<std::vector<float>> input(2, std::vector<float>(static_cast<size_t>(length)));
    for (auto& channel : input)
        for (auto& sample : channel)
            sample = noise(random);

    necro::Controls controls = everythingOn();
    controls.mixPercent = 0.0;
    necro::Engine<float> engine;
    engine.prepare(48000.0, 512, controls);
    auto output = input;
    processInBlocks(engine, output, 512, controls);
    CHECK(std::memcmp(output[0].data(), input[0].data(), sizeof(float) * input[0].size()) == 0, "mix 0 % is not bit-exact dry (left)");
    CHECK(std::memcmp(output[1].data(), input[1].data(), sizeof(float) * input[1].size()) == 0, "mix 0 % is not bit-exact dry (right)");
}

void testSpineTapPositions()
{
    const double rate = 48000.0;
    necro::Controls controls = dryDelay(480.0);
    controls.spineCount = 8;
    const auto response = impulseResponse<float>(rate, controls, 30000);

    double weightSum = 0.0;
    for (int tap = 1; tap <= necro::kMaxSpineTaps; ++tap)
        weightSum += std::pow(necro::kSpineRatio, tap);

    for (int tap = 1; tap <= necro::kMaxSpineTaps; ++tap)
    {
        const int position = static_cast<int>(std::lround(480.0 * 0.001 * rate * tap / necro::kMaxSpineTaps));
        const double expected = 0.5 * std::pow(necro::kSpineRatio, tap) / weightSum + (tap == necro::kMaxSpineTaps ? 1.0 : 0.0);
        const int peak = peakIndex(response, position - 2, position + 3);
        const double measured = std::abs(response[static_cast<size_t>(peak)]);
        std::printf("spine tap %d: peak %d amplitude %.4f (expected %.4f)\n", tap, peak, measured, expected);
        CHECK(std::abs(measured - expected) < 0.02, "spine tap amplitude is wrong");
    }
}

void testBoundedAtExtremes()
{
    const double rates[] = { 44100.0, 96000.0, 192000.0 };
    for (const double rate : rates)
    {
        const int length = static_cast<int>(rate * 3.0);
        std::mt19937 random(11);
        std::uniform_real_distribution<float> noise(-1.0f, 1.0f);

        for (const int preset : { 0, 1, 2 })
        {
            necro::Controls controls = everythingOn();
            if (preset == 0)
            {
                controls.timeMs = necro::kMaxTimeMs;
                controls.biteHz = 400.0;
            }
            else if (preset == 1)
            {
                controls.timeMs = 1.0;
                controls.biteHz = necro::kBiteMaxHz;
            }
            else
            {
                controls.timeMs = 350.0;
                controls.feedbackPercent = 45.0;
                controls.warpPercent = 0.0;
                controls.pulsePercent = 0.0;
                controls.spineCount = 3;
            }

            for (const int source : { 0, 1, 2 })
            {
                std::vector<std::vector<float>> channels(2, std::vector<float>(static_cast<size_t>(length)));
                for (int i = 0; i < length; ++i)
                {
                    const double t = static_cast<double>(i) / rate;
                    for (auto& channel : channels)
                    {
                        float value = 0.0f;
                        if (source == 0)
                            value = noise(random);
                        else if (source == 1)
                            value = static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 110.0 * t));
                        else
                            value = (i % 4000 == 0) ? 1.0f : 0.0f;
                        channel[static_cast<size_t>(i)] = value;
                    }
                }

                necro::Engine<float> engine;
                engine.prepare(rate, 512, controls);
                float peak = 0.0f;
                processInBlocks(engine, channels, 512, controls);
                for (const auto& channel : channels)
                    for (const float sample : channel)
                    {
                        CHECK(std::isfinite(sample), "non-finite output at extreme settings");
                        peak = juce::jmax(peak, std::abs(sample));
                    }
                std::printf("extreme preset %d, source %d @ %6.0f Hz: peak %.3f\n", preset, source, rate, peak);
                CHECK(peak <= 2.0f, "output exceeds the +6 dBFS guard");
            }
        }
    }
}

void testNaNRecovery()
{
    necro::Controls controls = everythingOn();
    necro::Engine<float> engine;
    engine.prepare(48000.0, 512, controls);

    std::vector<std::vector<float>> channels(2, std::vector<float>(48000, 0.0f));
    channels[0][100] = std::numeric_limits<float>::quiet_NaN();
    channels[1][100] = std::numeric_limits<float>::infinity();
    processInBlocks(engine, channels, 512, controls);

    bool finite = true;
    for (const auto& channel : channels)
        for (const float sample : channel)
            finite = finite && std::isfinite(sample);
    CHECK(finite, "NaN or infinite input leaked to the output");
}

void testBlockSizeInvariance()
{
    necro::Controls controls;
    controls.timeMs = 123.4;
    controls.feedbackPercent = 60.0;
    controls.biteHz = 3000.0;
    controls.warpPercent = 40.0;
    controls.spineCount = 4;
    controls.pulsePercent = 50.0;
    controls.mixPercent = 80.0;

    const int length = 96000;
    std::mt19937 random(3);
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
    std::vector<std::vector<float>> source(2, std::vector<float>(static_cast<size_t>(length)));
    for (auto& channel : source)
        for (auto& sample : channel)
            sample = noise(random);

    std::vector<std::vector<float>> reference;
    for (const int blockSize : { length, 512, 37, 1 })
    {
        necro::Engine<float> engine;
        engine.prepare(48000.0, 512, controls);
        auto output = source;
        processInBlocks(engine, output, blockSize, controls);
        if (reference.empty())
        {
            reference = output;
            continue;
        }
        float maxDifference = 0.0f;
        for (size_t channel = 0; channel < 2; ++channel)
            for (size_t i = 0; i < output[channel].size(); ++i)
                maxDifference = juce::jmax(maxDifference, std::abs(output[channel][i] - reference[channel][i]));
        std::printf("block size %6d: max difference vs whole-buffer render %.3g\n", blockSize, maxDifference);
        CHECK(maxDifference == 0.0f, "render depends on host block size");
    }
}

void testDoubleMatchesFloat()
{
    necro::Controls controls;
    controls.timeMs = 240.0;
    controls.feedbackPercent = 55.0;
    controls.biteHz = 5000.0;
    controls.warpPercent = 30.0;
    controls.spineCount = 3;
    controls.pulsePercent = 30.0;
    controls.mixPercent = 100.0;

    const int length = 48000;
    std::vector<std::vector<float>> singleInput(2, std::vector<float>(static_cast<size_t>(length)));
    std::vector<std::vector<double>> doubleInput(2, std::vector<double>(static_cast<size_t>(length)));
    for (size_t channel = 0; channel < 2; ++channel)
        for (int i = 0; i < length; ++i)
        {
            const double value = 0.4 * std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / 48000.0);
            singleInput[channel][static_cast<size_t>(i)] = static_cast<float>(value);
            doubleInput[channel][static_cast<size_t>(i)] = static_cast<double>(static_cast<float>(value));
        }

    necro::Engine<float> single;
    single.prepare(48000.0, 512, controls);
    processInBlocks(single, singleInput, 512, controls);

    necro::Engine<double> doubles;
    doubles.prepare(48000.0, 512, controls);
    processInBlocks(doubles, doubleInput, 512, controls);

    double maxDifference = 0.0;
    for (size_t channel = 0; channel < 2; ++channel)
        for (int i = 0; i < length; ++i)
            maxDifference = juce::jmax(maxDifference, std::abs(static_cast<double>(singleInput[channel][static_cast<size_t>(i)]) - doubleInput[channel][static_cast<size_t>(i)]));
    std::printf("float vs double max difference: %.3g\n", maxDifference);
    CHECK(maxDifference < 1.0e-3, "double precision drifts from single precision");
}

void testResetEqualsFresh()
{
    necro::Controls controls = everythingOn();
    controls.timeMs = 200.0;
    controls.feedbackPercent = 70.0;

    necro::Engine<float> fresh;
    fresh.prepare(48000.0, 512, controls);
    std::vector<std::vector<float>> reference(2, std::vector<float>(20000, 0.0f));
    reference[0][0] = 1.0f;
    reference[1][0] = 1.0f;
    processInBlocks(fresh, reference, 512, controls);

    necro::Engine<float> reused;
    reused.prepare(48000.0, 512, controls);
    std::vector<std::vector<float>> warmup(2, std::vector<float>(20000, 0.5f));
    processInBlocks(reused, warmup, 512, controls);
    reused.prepare(48000.0, 512, controls);

    std::vector<std::vector<float>> again(2, std::vector<float>(20000, 0.0f));
    again[0][0] = 1.0f;
    again[1][0] = 1.0f;
    processInBlocks(reused, again, 512, controls);
    CHECK(std::memcmp(again[0].data(), reference[0].data(), sizeof(float) * reference[0].size()) == 0,
          "prepare() after use does not restore the fresh state");
}

void testParameterRecord()
{
    // Skew centres from DESIGN.md: the knob centre must hit the stated value exactly.
    juce::NormalisableRange<float> time { 1.0f, 2000.0f, 0.01f };
    time.setSkewForCentre(300.0f);
    CHECK(std::abs(time.convertFrom0to1(0.5f) - 300.0f) < 0.01f, "Time skew centre is not 300 ms");
    CHECK(std::abs(time.convertFrom0to1(0.0f) - 1.0f) < 1.0e-5f, "Time minimum is not 1 ms");
    CHECK(std::abs(time.convertFrom0to1(1.0f) - 2000.0f) < 1.0e-3f, "Time maximum is not 2000 ms");

    juce::NormalisableRange<float> bite { 400.0f, 18000.0f, 1.0f };
    bite.setSkewForCentre(4000.0f);
    CHECK(std::abs(bite.convertFrom0to1(0.5f) - 4000.0f) < 0.01f, "Bite skew centre is not 4000 Hz");
    CHECK(std::abs(bite.convertFrom0to1(0.0f) - 400.0f) < 1.0e-3f, "Bite minimum is not 400 Hz");
    CHECK(std::abs(bite.convertFrom0to1(1.0f) - 18000.0f) < 1.0e-2f, "Bite maximum is not 18000 Hz");

    CHECK(necro::kLoopCeiling > 0.35 && necro::kLoopCeiling <= 0.5, "loop soft-clip ceiling is outside docs/DSP_RULES.md §2");
    CHECK(necro::kBiteMaxHz <= 18000.0 + 1.0e-9, "Bite maximum exceeds the record");
}

void reportCost()
{
    necro::Controls controls = everythingOn();
    necro::Engine<float> engine;
    engine.prepare(48000.0, 512, controls);
    std::vector<std::vector<float>> channels(2, std::vector<float>(48000 * 4, 0.1f));
    const auto start = std::chrono::steady_clock::now();
    processInBlocks(engine, channels, 512, controls);
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("cost: %.1f ms to render 4 s of stereo at 48 kHz with every feature on (%.1f %% of real time)\n",
                elapsed, elapsed / 4000.0 * 100.0);
}
} // namespace

int main()
{
    juce::ScopedNoDenormals noDenormals;

    testDelayAccuracy();
    testMixZeroIsDry();
    testSpineTapPositions();
    testBoundedAtExtremes();
    testNaNRecovery();
    testBlockSizeInvariance();
    testDoubleMatchesFloat();
    testResetEqualsFresh();
    testParameterRecord();
    reportCost();

    if (failures == 0)
        std::printf("ALL PASSED\n");
    else
        std::printf("%d FAILURE(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
