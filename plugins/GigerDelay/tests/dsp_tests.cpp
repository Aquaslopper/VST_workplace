// Standalone JUCE-free DSP tests for GigerDelay (AGENTS.md §5 pure-DSP route).
// Kept inside the plugin folder per the task instruction; build/run from /tmp
// via tests/run.sh. Covers the parameter record and audit bars B1-B4
// (docs/realtime-safety-rules.md). The APVTS shell/GUI are pluginval's (CI).

#include "GigerDelayDSP.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#if defined(__SSE__) && (defined(__x86_64__) || defined(__i386__))
    #include <immintrin.h>
#endif

namespace
{
using namespace gigerdelay;

int failures = 0;

void check (bool condition, const char* label)
{
    if (!condition)
    {
        ++failures;
        std::printf ("[FAIL] %s\n", label);
    }
    else
    {
        std::printf ("[PASS] %s\n", label);
    }
}

bool finiteBounded (double v) noexcept
{
    return v >= -2.0 && v <= 2.0;
}

// Deterministic pseudo-random input in [-1, 1].
double noiseAt (int i)
{
    uint32_t x = static_cast<uint32_t> (i) * 2654435761u + 12345u;
    x ^= x >> 13;
    x *= 0x5bd1e995u;
    x ^= x >> 15;
    return (static_cast<double> (x & 0xffffffu) / static_cast<double> (0x800000u)) - 1.0;
}

double sineAt (int i, double sampleRate, double freqHz, double amp)
{
    return amp * std::sin (2.0 * kPi * freqHz * static_cast<double> (i) / sampleRate);
}

template <typename Sample>
std::vector<std::vector<double>> render (Engine<Sample>& engine, int numChannels, int numSamples,
                                         int blockSize, const Controls& controls,
                                         const std::vector<std::vector<double>>& input)
{
    std::vector<std::vector<Sample>> buffers (static_cast<size_t> (numChannels),
                                              std::vector<Sample> (static_cast<size_t> (numSamples)));
    for (int ch = 0; ch < numChannels; ++ch)
        for (int i = 0; i < numSamples; ++i)
            buffers[static_cast<size_t> (ch)][static_cast<size_t> (i)] =
                static_cast<Sample> (input[static_cast<size_t> (ch)][static_cast<size_t> (i)]);

    std::vector<Sample*> pointers (static_cast<size_t> (numChannels));
    for (int offset = 0; offset < numSamples; offset += blockSize)
    {
        const int count = std::min (blockSize, numSamples - offset);
        for (int ch = 0; ch < numChannels; ++ch)
            pointers[static_cast<size_t> (ch)] = buffers[static_cast<size_t> (ch)].data() + offset;
        engine.process (pointers.data(), numChannels, count, controls);
    }

    std::vector<std::vector<double>> output (static_cast<size_t> (numChannels),
                                             std::vector<double> (static_cast<size_t> (numSamples)));
    for (int ch = 0; ch < numChannels; ++ch)
        for (int i = 0; i < numSamples; ++i)
            output[static_cast<size_t> (ch)][static_cast<size_t> (i)] =
                static_cast<double> (buffers[static_cast<size_t> (ch)][static_cast<size_t> (i)]);
    return output;
}

std::vector<std::vector<double>> makeInput (int numChannels, int numSamples, double sampleRate,
                                            bool impulseOnly)
{
    std::vector<std::vector<double>> input (static_cast<size_t> (numChannels),
                                            std::vector<double> (static_cast<size_t> (numSamples), 0.0));
    for (int ch = 0; ch < numChannels; ++ch)
    {
        input[static_cast<size_t> (ch)][0] = 1.0;
        if (!impulseOnly)
            for (int i = 0; i < numSamples; ++i)
                input[static_cast<size_t> (ch)][static_cast<size_t> (i)] += sineAt (i, sampleRate, 220.0, 0.7);
    }
    return input;
}

template <typename Sample>
double maxAbs (const std::vector<std::vector<double>>& signal)
{
    double peak = 0.0;
    for (const auto& channel : signal)
        for (const double v : channel)
        {
            if (!finiteBounded (v))
                return std::numeric_limits<double>::quiet_NaN();
            peak = std::max (peak, std::abs (v));
        }
    return peak;
}

template <typename Sample>
Engine<Sample> makeEngine (double sampleRate, const Controls& initial)
{
    Engine<Sample> engine;
    engine.prepare (sampleRate, 2, initial);
    return engine;
}

void testParameterRecord()
{
    check (kTimeMinMs == 1.0 && kTimeMaxMs == 2000.0 && kTimeDefaultMs == 350.0
               && kTimeSkewCentreMs > kTimeMinMs && kTimeSkewCentreMs < kTimeMaxMs,
           "time range/default/centre interior");
    check (kFeedbackMinPercent == 0.0 && kFeedbackMaxPercent == 100.0 && kFeedbackDefaultPercent == 45.0,
           "feedback stops at 100 %");
    check (kDampingMinHz == 200.0 && kDampingMaxHz == 18000.0 && kDampingDefaultHz == 6000.0
               && kDampingSkewCentreHz > kDampingMinHz && kDampingSkewCentreHz < kDampingMaxHz,
           "damping range/default/centre interior");
    check (kMixDefaultPercent == 100.0, "mix default 100 % (insert, AGENTS.md §6)");
    check (kWobbleDefaultPercent == 20.0 && kGrindDefaultPercent == 0.0 && kSliceDefaultPercent == 0.0
               && kTapsDefault == 2 && kTapsMin == 0 && kTapsMax == 4,
           "texture defaults");

    const auto skew = [] (double start, double end, double centre)
    {
        return std::log (0.5) / std::log ((centre - start) / (end - start));
    };
    const auto from01 = [] (double start, double end, double skewValue, double x)
    {
        const double p = (skewValue != 1.0 && x > 0.0) ? std::exp (std::log (x) / skewValue) : x;
        return start + (end - start) * p;
    };

    const double timeSkew = skew (kTimeMinMs, kTimeMaxMs, kTimeSkewCentreMs);
    check (std::abs (from01 (kTimeMinMs, kTimeMaxMs, timeSkew, 0.5) - kTimeSkewCentreMs) < 1e-6,
           "time skew centre maps knob centre to 300 ms");
    check (std::abs (from01 (kTimeMinMs, kTimeMaxMs, timeSkew, 0.25) - 45.7) < 0.5
               && std::abs (from01 (kTimeMinMs, kTimeMaxMs, timeSkew, 0.75) - 909.5) < 0.5,
           "time skew curve matches DESIGN.md record");

    const double dampSkew = skew (kDampingMinHz, kDampingMaxHz, kDampingSkewCentreHz);
    check (std::abs (from01 (kDampingMinHz, kDampingMaxHz, dampSkew, 0.5) - kDampingSkewCentreHz) < 1e-6,
           "damping skew centre maps knob centre to 2000 Hz");
    check (std::abs (from01 (kDampingMinHz, kDampingMaxHz, dampSkew, 0.25) - 382.0) < 0.5
               && std::abs (from01 (kDampingMinHz, kDampingMaxHz, dampSkew, 0.75) - 7077.0) < 0.5,
           "damping skew curve matches DESIGN.md record");
}

template <typename Sample>
void testDelayAccuracy (double sampleRate)
{
    Controls controls;
    controls.timeMs = 100.0;
    controls.feedbackPercent = 0.0;
    controls.dampingHz = 18000.0;
    controls.wobblePercent = 0.0;
    controls.grindPercent = 0.0;
    controls.slicePercent = 0.0;
    controls.taps = 0;
    controls.mixPercent = 100.0;

    const int numSamples = static_cast<int> (sampleRate * 0.2);
    auto input = makeInput (1, numSamples, sampleRate, true);
    auto engine = makeEngine<Sample> (sampleRate, controls);
    const auto output = render (engine, 1, numSamples, 512, controls, input);

    int peakIndex = 0;
    double peak = 0.0;
    for (int i = 0; i < numSamples; ++i)
    {
        const double v = std::abs (output[0][static_cast<size_t> (i)]);
        if (v > peak)
        {
            peak = v;
            peakIndex = i;
        }
    }
    const int expected = static_cast<int> (std::round (sampleRate * 0.1));
    // A unit impulse through the 18 kHz one-pole damping filter peaks at its
    // coefficient (1 - exp(-2*pi*18000/sr)); the wet DC blockers pass it ~unity.
    const double expectedPeak = 1.0 - std::exp (-2.0 * kPi * 18000.0 / sampleRate);
    char label[160];
    std::snprintf (label, sizeof (label), "delay accuracy %.0f Hz (peak at %d, expected %d, peak %.3f vs coeff %.3f)",
                   sampleRate, peakIndex, expected, peak, expectedPeak);
    check (std::abs (peakIndex - expected) <= 4 && std::abs (peak - expectedPeak) < 0.06, label);
}

void testTaps()
{
    const double sampleRate = 48000.0;
    Controls controls;
    controls.timeMs = 400.0;
    controls.feedbackPercent = 0.0;
    controls.dampingHz = 18000.0;
    controls.wobblePercent = 0.0;
    controls.grindPercent = 0.0;
    controls.slicePercent = 0.0;
    controls.taps = 4;
    controls.mixPercent = 100.0;

    const int numSamples = static_cast<int> (sampleRate * 0.5);
    auto input = makeInput (1, numSamples, sampleRate, true);
    auto engine = makeEngine<float> (sampleRate, controls);
    const auto output = render (engine, 1, numSamples, 512, controls, input);

    // Taps 1-3 sit clear of the main echo at the full delay time.
    double tapPeaks[3] = {};
    bool positionsOk = true;
    for (int tap = 0; tap < 3; ++tap)
    {
        const int centre = static_cast<int> (sampleRate * 0.4 * static_cast<double> (tap + 1) / 4.0);
        int peakIndex = centre;
        double peak = 0.0;
        for (int i = centre - 6; i <= centre + 6; ++i)
        {
            const double v = std::abs (output[0][static_cast<size_t> (i)]);
            if (v > peak)
            {
                peak = v;
                peakIndex = i;
            }
        }
        tapPeaks[tap] = peak;
        positionsOk = positionsOk && std::abs (peakIndex - centre) <= 6 && peak > 0.005;
    }
    check (positionsOk, "tap positions at 1/4, 1/2, 3/4 of delay time");
    check (tapPeaks[0] > tapPeaks[1] && tapPeaks[1] > tapPeaks[2],
           "tap amplitudes decay geometrically");

    // Tap 4 coincides with the main echo, so measure its added contribution by
    // differencing taps=4 against taps=3 renders (identical otherwise).
    Controls threeTaps = controls;
    threeTaps.taps = 3;
    auto threeEngine = makeEngine<float> (sampleRate, threeTaps);
    const auto threeOutput = render (threeEngine, 1, numSamples, 512, threeTaps, input);
    const int centre4 = static_cast<int> (sampleRate * 0.4);
    double diffPeak = 0.0;
    for (int i = centre4 - 6; i <= centre4 + 6; ++i)
        diffPeak = std::max (diffPeak, std::abs (output[0][static_cast<size_t> (i)]
                                                 - threeOutput[0][static_cast<size_t> (i)]));
    char label[128];
    std::snprintf (label, sizeof (label), "tap 4 at full delay time adds %.4f (normalised weight ~0.025)", diffPeak);
    check (diffPeak > 0.01 && diffPeak < 0.05, label);
}

void testMixZeroIsDry()
{
    const double sampleRate = 48000.0;
    const int numSamples = 4800;
    Controls controls;
    controls.mixPercent = 0.0;
    controls.feedbackPercent = 80.0;

    std::vector<std::vector<double>> input (2, std::vector<double> (static_cast<size_t> (numSamples)));
    for (int i = 0; i < numSamples; ++i)
    {
        input[0][static_cast<size_t> (i)] = std::clamp (noiseAt (i) * 0.8 + sineAt (i, sampleRate, 330.0, 0.3), -1.0, 1.0);
        input[1][static_cast<size_t> (i)] = std::clamp (noiseAt (i + 9999) * 0.8, -1.0, 1.0);
    }

    auto engine = makeEngine<float> (sampleRate, controls);
    const auto output = render (engine, 2, numSamples, 128, controls, input);

    bool exact = true;
    for (int ch = 0; ch < 2 && exact; ++ch)
        exact = std::memcmp (output[static_cast<size_t> (ch)].data(), input[static_cast<size_t> (ch)].data(),
                             sizeof (double) * static_cast<size_t> (numSamples)) == 0
             || [&]
                {
                    // double round-trip through float storage: compare as float.
                    for (int i = 0; i < numSamples; ++i)
                        if (static_cast<float> (output[static_cast<size_t> (ch)][static_cast<size_t> (i)])
                            != static_cast<float> (input[static_cast<size_t> (ch)][static_cast<size_t> (i)]))
                            return false;
                    return true;
                }();
    check (exact, "mix 0 % is bit-exact dry (float storage)");
}

template <typename Sample>
void testBounded (double sampleRate, const Controls& controls, const char* label, bool guardMustNotEngage)
{
    const int numSamples = static_cast<int> (sampleRate * 1.0);
    auto input = makeInput (2, numSamples, sampleRate, false);
    for (int i = 0; i < numSamples; ++i)
        for (int ch = 0; ch < 2; ++ch)
            input[static_cast<size_t> (ch)][static_cast<size_t> (i)] =
                std::clamp (input[static_cast<size_t> (ch)][static_cast<size_t> (i)], -1.0, 1.0);

    auto engine = makeEngine<Sample> (sampleRate, controls);
    const auto output = render (engine, 2, numSamples, 512, controls, input);
    const double peak = maxAbs<Sample> (output);

    char message[192];
    std::snprintf (message, sizeof (message), "%s @ %.0f Hz (peak %.4f)", label, sampleRate, peak);
    if (guardMustNotEngage)
        check (peak >= 0.0 && peak < 2.0, message);
    else
        check (peak >= 0.0, message); // finite check inside maxAbs (NaN -> fail)
}

void testBoundedSuite()
{
    Controls minimum;
    minimum.timeMs = kTimeMinMs;
    minimum.feedbackPercent = 0.0;
    minimum.dampingHz = kDampingMinHz;
    minimum.wobblePercent = 0.0;
    minimum.grindPercent = 0.0;
    minimum.slicePercent = 0.0;
    minimum.taps = 0;
    minimum.mixPercent = 0.0;

    Controls maximum; // 1 ms + 100 % feedback + everything maxed: the §7 stress case
    maximum.timeMs = kTimeMinMs;
    maximum.feedbackPercent = 100.0;
    maximum.dampingHz = kDampingMaxHz;
    maximum.wobblePercent = 100.0;
    maximum.grindPercent = 100.0;
    maximum.slicePercent = 100.0;
    maximum.taps = kTapsMax;
    maximum.mixPercent = 100.0;

    Controls defaults;

    for (const double sr : { 44100.0, 96000.0, 192000.0 })
    {
        testBounded<float> (sr, minimum, "bounded min params", false);
        testBounded<float> (sr, defaults, "bounded default params", false);
        testBounded<float> (sr, maximum, "bounded max params, guard untouched", true);
        testBounded<double> (sr, maximum, "bounded max params double, guard untouched", true);
    }
}

void testNaNRecovery()
{
    Controls controls;
    controls.feedbackPercent = 100.0;
    controls.grindPercent = 100.0;
    controls.slicePercent = 100.0;
    controls.timeMs = 5.0;

    auto engine = makeEngine<float> (48000.0, controls);
    float left = std::numeric_limits<float>::quiet_NaN();
    float right = std::numeric_limits<float>::infinity();
    float* pointers[2] = { &left, &right };

    engine.process (pointers, 2, 1, controls);
    bool ok = finiteBounded (left) && finiteBounded (right);

    left = -std::numeric_limits<float>::infinity();
    right = std::numeric_limits<float>::quiet_NaN();
    engine.process (pointers, 2, 1, controls);
    ok = ok && finiteBounded (left) && finiteBounded (right);

    std::vector<float> zerosL (4096, 0.0f), zerosR (4096, 0.0f);
    float* zeroPointers[2] = { zerosL.data(), zerosR.data() };
    engine.process (zeroPointers, 2, 4096, controls);
    for (int i = 0; i < 4096 && ok; ++i)
        ok = finiteBounded (zerosL[static_cast<size_t> (i)]) && finiteBounded (zerosR[static_cast<size_t> (i)]);

    check (ok, "NaN/Inf input sanitised and recovered");
}

void testDcRejection()
{
    for (const double grind : { 0.0, 100.0 })
    {
        const double sampleRate = 48000.0;
        const int numSamples = static_cast<int> (sampleRate * 2.0);
        Controls controls;
        controls.timeMs = 50.0;
        controls.feedbackPercent = 100.0;
        controls.dampingHz = 18000.0;
        controls.wobblePercent = 0.0;
        controls.grindPercent = grind;
        controls.slicePercent = 0.0;
        controls.taps = 0;
        controls.mixPercent = 100.0;

        std::vector<std::vector<double>> input (1, std::vector<double> (static_cast<size_t> (numSamples), 0.5));
        auto engine = makeEngine<float> (sampleRate, controls);
        const auto output = render (engine, 1, numSamples, 512, controls, input);

        const int tailStart = numSamples - static_cast<int> (sampleRate * 0.5);
        double sum = 0.0;
        for (int i = tailStart; i < numSamples; ++i)
            sum += output[0][static_cast<size_t> (i)];
        const double mean = sum / static_cast<double> (numSamples - tailStart);

        char label[128];
        std::snprintf (label, sizeof (label), "DC rejected in loop (grind %.0f %%, tail mean %.5f)", grind, mean);
        check (std::abs (mean) < 0.05, label);
    }
}

void testNoSelfSustainedSignal()
{
    const double sampleRate = 48000.0;
    Controls controls;
    controls.timeMs = 100.0;
    controls.feedbackPercent = 0.0;
    controls.dampingHz = 18000.0;
    controls.wobblePercent = 100.0;
    controls.grindPercent = 100.0;
    controls.slicePercent = 100.0;
    controls.taps = kTapsMax;
    controls.mixPercent = 100.0;

    const int numSamples = static_cast<int> (sampleRate * 1.0);
    auto input = makeInput (2, numSamples, sampleRate, true);
    auto engine = makeEngine<float> (sampleRate, controls);
    const auto output = render (engine, 2, numSamples, 512, controls, input);

    // Filter tails decay exponentially (never bit-exact zero), so silence is
    // asserted as a decayed tail below -120 dB rather than exact zero.
    double tailPeak = 0.0;
    const int tailStart = static_cast<int> (sampleRate * 0.7);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = tailStart; i < numSamples; ++i)
            tailPeak = std::max (tailPeak, std::abs (output[static_cast<size_t> (ch)][static_cast<size_t> (i)]));

    char label[128];
    std::snprintf (label, sizeof (label), "feedback 0 textures: no injected/self-sustained signal (tail peak %.2e)", tailPeak);
    check (tailPeak < 1e-6, label);
}

void testBlockSizeInvariance()
{
    const double sampleRate = 48000.0;
    const int numSamples = static_cast<int> (sampleRate * 0.5);
    Controls controls;
    controls.timeMs = 50.0;
    controls.feedbackPercent = 70.0;
    controls.dampingHz = 3000.0;
    controls.wobblePercent = 60.0;
    controls.grindPercent = 40.0;
    controls.slicePercent = 30.0;
    controls.taps = 3;
    controls.mixPercent = 70.0;

    auto input = makeInput (2, numSamples, sampleRate, false);

    auto engine512 = makeEngine<float> (sampleRate, controls);
    const auto out512 = render (engine512, 2, numSamples, 512, controls, input);
    auto engine37 = makeEngine<float> (sampleRate, controls);
    const auto out37 = render (engine37, 2, numSamples, 37, controls, input);
    auto engine1 = makeEngine<float> (sampleRate, controls);
    const auto out1 = render (engine1, 2, numSamples, 1, controls, input);

    const auto identical = [] (const std::vector<std::vector<double>>& a,
                               const std::vector<std::vector<double>>& b)
    {
        for (size_t ch = 0; ch < a.size(); ++ch)
            if (std::memcmp (a[ch].data(), b[ch].data(), a[ch].size() * sizeof (double)) != 0)
                return false;
        return true;
    };

    check (identical (out512, out37) && identical (out512, out1),
           "block-size invariance 512/37/1 identical (bar B1)");
}

void testZeroAndOversizedBlocks()
{
    Controls controls;
    auto engine = makeEngine<float> (48000.0, controls);
    float sample = 0.25f;
    float* pointers[1] = { &sample };

    engine.process (pointers, 1, 0, controls);
    check (sample == 0.25f, "zero-length block is a no-op");

    const int numSamples = 16384;
    auto input = makeInput (1, numSamples, 48000.0, false);
    const auto output = render (engine, 1, numSamples, numSamples, controls, input);
    check (maxAbs<float> (output) >= 0.0, "oversized single block bounded (bar B4)");
}

void testMonoStereoIndependence()
{
    const double sampleRate = 48000.0;
    const int numSamples = 4800;
    Controls controls;
    controls.feedbackPercent = 50.0;

    std::vector<std::vector<double>> input (2, std::vector<double> (static_cast<size_t> (numSamples), 0.0));
    input[0][0] = 1.0;

    auto engine = makeEngine<float> (sampleRate, controls);
    const auto output = render (engine, 2, numSamples, 512, controls, input);

    bool rightSilent = true;
    for (int i = 0; i < numSamples; ++i)
        rightSilent = rightSilent && output[1][static_cast<size_t> (i)] == 0.0;

    std::vector<std::vector<double>> monoInput (1, input[0]);
    auto monoEngine = makeEngine<float> (sampleRate, controls);
    const auto monoOutput = render (monoEngine, 1, numSamples, 512, controls, monoInput);

    bool monoMatches = true;
    for (int i = 0; i < numSamples; ++i)
        monoMatches = monoMatches
            && static_cast<float> (monoOutput[0][static_cast<size_t> (i)])
                   == static_cast<float> (output[0][static_cast<size_t> (i)]);

    check (rightSilent, "stereo channels independent (no cross-feed)");
    check (monoMatches, "mono render matches stereo left channel");
}

void testResetEqualsFresh()
{
    const double sampleRate = 48000.0;
    const int numSamples = 9600;
    Controls controls;
    controls.feedbackPercent = 65.0;
    controls.wobblePercent = 50.0;
    controls.grindPercent = 25.0;
    controls.taps = 3;

    auto input = makeInput (2, numSamples, sampleRate, false);

    auto used = makeEngine<float> (sampleRate, controls);
    (void) render (used, 2, numSamples, 512, controls, input);
    used.reset();
    const auto afterReset = render (used, 2, numSamples, 512, controls, input);

    auto fresh = makeEngine<float> (sampleRate, controls);
    const auto freshRender = render (fresh, 2, numSamples, 512, controls, input);

    bool identical = true;
    for (int ch = 0; ch < 2; ++ch)
        identical = identical && std::memcmp (afterReset[static_cast<size_t> (ch)].data(),
                                              freshRender[static_cast<size_t> (ch)].data(),
                                              static_cast<size_t> (numSamples) * sizeof (double)) == 0;
    check (identical, "reset() equals fresh engine");

    used.prepare (sampleRate, 2, controls);
    const auto afterReprepare = render (used, 2, numSamples, 512, controls, input);
    bool identical2 = true;
    for (int ch = 0; ch < 2; ++ch)
        identical2 = identical2 && std::memcmp (afterReprepare[static_cast<size_t> (ch)].data(),
                                                freshRender[static_cast<size_t> (ch)].data(),
                                                static_cast<size_t> (numSamples) * sizeof (double)) == 0;
    check (identical2, "re-prepare() equals fresh engine");
}

void testFloatDoubleParity()
{
    const double sampleRate = 48000.0;
    const int numSamples = 24000;
    Controls controls;
    controls.feedbackPercent = 75.0;
    controls.wobblePercent = 80.0;
    controls.grindPercent = 60.0;
    controls.slicePercent = 45.0;
    controls.taps = 4;
    controls.mixPercent = 85.0;

    auto input = makeInput (2, numSamples, sampleRate, false);

    auto floatEngine = makeEngine<float> (sampleRate, controls);
    const auto floatOut = render (floatEngine, 2, numSamples, 512, controls, input);
    auto doubleEngine = makeEngine<double> (sampleRate, controls);
    const auto doubleOut = render (doubleEngine, 2, numSamples, 512, controls, input);

    double maxDiff = 0.0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < numSamples; ++i)
            maxDiff = std::max (maxDiff, std::abs (floatOut[static_cast<size_t> (ch)][static_cast<size_t> (i)]
                                                   - doubleOut[static_cast<size_t> (ch)][static_cast<size_t> (i)]));

    char label[128];
    std::snprintf (label, sizeof (label), "float/double parity (max diff %.2e)", maxDiff);
    check (maxDiff < 1e-4, label);
}

} // namespace

int main()
{
#if defined(__SSE__) && (defined(__x86_64__) || defined(__i386__))
    _mm_setcsr (_mm_getcsr() | 0x8040); // FTZ + DAZ, pinned per architecture-layers.md
#endif

    testParameterRecord();
    testDelayAccuracy<float> (44100.0);
    testDelayAccuracy<float> (48000.0);
    testDelayAccuracy<double> (96000.0);
    testTaps();
    testMixZeroIsDry();
    testBoundedSuite();
    testNaNRecovery();
    testDcRejection();
    testNoSelfSustainedSignal();
    testBlockSizeInvariance();
    testZeroAndOversizedBlocks();
    testMonoStereoIndependence();
    testResetEqualsFresh();
    testFloatDoubleParity();

    if (failures == 0)
        std::printf ("ALL GIGERDELAY DSP TESTS PASSED\n");
    else
        std::printf ("%d TEST(S) FAILED\n", failures);

    return failures == 0 ? 0 : 1;
}
