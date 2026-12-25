// Standalone ASan+UBSan test suite for the CrystalLoFi engine.
//
// The plugin itself uses APVTS, which the tools/headless-test harness does
// not compile, so -- like the Prophet5 suite -- this test exercises the DSP
// engine directly. It is deliberately not part of the CMake build; compile
// it manually against a JUCE checkout (see README.md in this folder's
// parent for the exact command). Exit code 0 means every check passed.

#include "LofiEngine.h"

#include <cmath>
#include <cstdio>
#include <vector>

// The headless module build guards these two symbols out of juce_core
// (the tools/headless-test harness stubs them the same way).
namespace juce
{
char juce_compilationDate[] = "Jan 01 2026";
char juce_compilationTime[] = "00:00:00";
}

namespace
{

int failures = 0;

void fail(const char* message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message);
}

struct RenderStats
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
    bool bounded = true;
};

struct Rendered
{
    std::vector<float> left;
    std::vector<float> right;
    RenderStats stats;
};

template <typename Sample>
Rendered renderBlocks(crystal_lofi::Engine<Sample>& engine, int totalSamples, int blockSize)
{
    Rendered result;
    result.left.assign(static_cast<size_t>(totalSamples), 0.0f);
    result.right.assign(static_cast<size_t>(totalSamples), 0.0f);

    std::vector<Sample> blockL(static_cast<size_t>(blockSize));
    std::vector<Sample> blockR(static_cast<size_t>(blockSize));
    double sumSquares = 0.0;

    for (int start = 0; start < totalSamples; start += blockSize)
    {
        const int count = blockSize < totalSamples - start ? blockSize : totalSamples - start;
        engine.render(blockL.data(), blockR.data(), 0, count);
        for (int i = 0; i < count; ++i)
        {
            const double l = static_cast<double>(blockL[static_cast<size_t>(i)]);
            const double r = static_cast<double>(blockR[static_cast<size_t>(i)]);
            result.left[static_cast<size_t>(start + i)] = static_cast<float>(l);
            result.right[static_cast<size_t>(start + i)] = static_cast<float>(r);
            if (!std::isfinite(l) || !std::isfinite(r))
                result.stats.finite = false;
            if (std::abs(l) > 2.0 || std::abs(r) > 2.0)
                result.stats.bounded = false;
            result.stats.peak = std::fmax(result.stats.peak, std::fmax(std::abs(l), std::abs(r)));
            sumSquares += 0.5 * (l * l + r * r);
        }
    }
    result.stats.rms = totalSamples > 0 ? std::sqrt(sumSquares / static_cast<double>(totalSamples)) : 0.0;
    return result;
}

void checkStats(const RenderStats& stats, const char* context, bool requireAudible)
{
    if (!stats.finite)
        fail(context);
    if (!stats.bounded)
        fail(context);
    if (requireAudible && stats.rms < 1.0e-4)
        fail(context);
}

crystal_lofi::Settings testSettings()
{
    crystal_lofi::Settings settings;
    settings.wave = crystal_lofi::waveTriangle;
    settings.cutoffHz = 2400.0f;
    settings.resonanceQ = 0.9f;
    settings.attack = 0.03f;
    settings.decay = 0.20f;
    settings.sustain = 0.70f;
    settings.release = 0.50f;
    settings.wowAmount = 0.30f;
    settings.crushAmount = 0.25f;
    settings.noiseAmount = 0.08f;
    settings.masterGain = 0.5f;
    return settings;
}

template <typename Sample>
void testNoteLifecycle()
{
    crystal_lofi::Engine<Sample> engine;
    engine.prepare(44100.0);
    const auto settings = testSettings();
    engine.update(settings);

    engine.allNotesOff(1, true);
    const auto silent = renderBlocks<Sample>(engine, 1024, 512);
    // Noise is on in the defaults, so silence is only expected with it off;
    // that exact-neutral case is covered by testNoiseNeutral below.

    engine.noteOn(1, 60, 0.9f);
    const auto held = renderBlocks<Sample>(engine, 22050, 512);
    checkStats(held.stats, "held note must be finite, bounded and audible", true);
    if (engine.countActiveVoices() != 1)
        fail("one held note should report exactly one active voice");

    engine.noteOff(1, 60);
    renderBlocks<Sample>(engine, 30000, 512); // let the 0.5 s release finish first
    const auto tail = renderBlocks<Sample>(engine, 22050, 512);
    checkStats(tail.stats, "release tail must stay finite and bounded", false);
    if (tail.stats.rms >= held.stats.rms * 0.05)
        fail("release tail should have decayed well below the held level");
    if (engine.countActiveVoices() != 0)
        fail("voice should be retired after the release finishes");

    (void) silent;
}

template <typename Sample>
void testWaveformsAndExtremes()
{
    for (int wave = 0; wave < crystal_lofi::numWaves; ++wave)
    {
        crystal_lofi::Engine<Sample> engine;
        engine.prepare(44100.0);
        auto settings = testSettings();
        settings.wave = wave;
        settings.crushAmount = 0.0f;
        settings.noiseAmount = 0.0f;
        settings.wowAmount = 0.0f;
        engine.update(settings);
        engine.noteOn(1, 57, 1.0f);
        const auto held = renderBlocks<Sample>(engine, 11025, 128);
        checkStats(held.stats, "every waveform must sound and stay bounded", true);
    }

    // Hostile corners: minimum cutoff with maximum resonance, maximum
    // cutoff, maximum crush/noise/wow, full volume, eight voices at once.
    crystal_lofi::Engine<Sample> engine;
    engine.prepare(48000.0);
    auto settings = testSettings();
    settings.cutoffHz = 100.0f;
    settings.resonanceQ = 6.0f;
    settings.attack = 0.001f;
    settings.decay = 0.001f;
    settings.sustain = 1.0f;
    settings.release = 0.001f;
    settings.wowAmount = 1.0f;
    settings.crushAmount = 1.0f;
    settings.noiseAmount = 1.0f;
    settings.masterGain = 2.0f;
    engine.update(settings);
    for (int i = 0; i < 20; ++i)
        engine.noteOn(1, 36 + i * 3, 1.0f);
    if (engine.countActiveVoices() != crystal_lofi::Engine<Sample>::voiceCount)
        fail("voice stealing should cap polyphony at the voice count");
    const auto loud = renderBlocks<Sample>(engine, 8192, 512);
    checkStats(loud.stats, "extreme settings must stay finite and bounded", false);

    settings.cutoffHz = 14000.0f;
    settings.resonanceQ = 0.70710678f;
    engine.update(settings);
    const auto bright = renderBlocks<Sample>(engine, 8192, 333);
    checkStats(bright.stats, "maximum cutoff must stay finite and bounded", false);
}

template <typename Sample>
void testExactNeutrals()
{
    // Crush at 0% and noise at 0% with no notes: bit-exact silence.
    crystal_lofi::Engine<Sample> engine;
    engine.prepare(44100.0);
    auto settings = testSettings();
    settings.crushAmount = 0.0f;
    settings.noiseAmount = 0.0f;
    settings.wowAmount = 0.0f;
    engine.update(settings);
    const auto silent = renderBlocks<Sample>(engine, 2048, 512);
    if (silent.stats.rms != 0.0 || silent.stats.peak != 0.0)
        fail("with crush/noise off and no notes the output must be exactly silent");

    // Tape hiss alone (no notes) at 100%: audible but bounded.
    settings.noiseAmount = 1.0f;
    engine.update(settings);
    const auto hiss = renderBlocks<Sample>(engine, 4410, 512);
    checkStats(hiss.stats, "tape hiss must stay bounded", true);
}

template <typename Sample>
void testBlockPartitionInvariance()
{
    const auto settings = testSettings();

    crystal_lofi::Engine<Sample> reference;
    reference.prepare(44100.0);
    reference.update(settings);
    reference.noteOn(1, 64, 0.9f);
    const auto whole = renderBlocks<Sample>(reference, 8192, 8192);

    crystal_lofi::Engine<Sample> chunked;
    chunked.prepare(44100.0);
    chunked.update(settings);
    chunked.noteOn(1, 64, 0.9f);
    const auto pieces = renderBlocks<Sample>(chunked, 8192, 137);

    double maxDifference = 0.0;
    for (size_t i = 0; i < whole.left.size(); ++i)
    {
        maxDifference = std::fmax(maxDifference,
                                  std::abs(static_cast<double>(whole.left[i] - pieces.left[i])));
        maxDifference = std::fmax(maxDifference,
                                  std::abs(static_cast<double>(whole.right[i] - pieces.right[i])));
    }
    if (maxDifference > 1.0e-6)
        fail("rendering must not depend on the host block size");
}

template <typename Sample>
void testSampleRates()
{
    for (const double sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        crystal_lofi::Engine<Sample> engine;
        engine.prepare(sampleRate);
        const auto settings = testSettings();
        engine.update(settings);
        engine.noteOn(1, 60, 0.9f);
        const int samples = static_cast<int>(sampleRate / 4.0);
        const auto held = renderBlocks<Sample>(engine, samples, 512);
        checkStats(held.stats, "every sample rate must sound and stay bounded", true);
    }
}

template <typename Sample>
void testMonoRender()
{
    // Mono hosts pass right == nullptr and must receive the averaged pair,
    // not silence (regression test: the render guard once rejected this).
    crystal_lofi::Engine<Sample> engine;
    engine.prepare(48000.0);
    auto settings = testSettings();
    settings.crushAmount = 0.0f;
    settings.noiseAmount = 0.0f;
    engine.update(settings);
    engine.noteOn(1, 60, 0.9f);

    std::vector<Sample> mono(4800, Sample(0));
    engine.render(mono.data(), nullptr, 0, static_cast<int>(mono.size()));

    double peak = 0.0;
    for (const auto sample : mono)
    {
        if (!std::isfinite(static_cast<double>(sample)))
            fail("mono render must stay finite");
        peak = std::fmax(peak, std::abs(static_cast<double>(sample)));
    }
    if (peak < 0.01)
        fail("mono render (right == nullptr) must be audible, not silent");
}

} // namespace

int main()
{
    testNoteLifecycle<float>();
    testNoteLifecycle<double>();
    testWaveformsAndExtremes<float>();
    testWaveformsAndExtremes<double>();
    testExactNeutrals<float>();
    testExactNeutrals<double>();
    testBlockPartitionInvariance<float>();
    testBlockPartitionInvariance<double>();
    testSampleRates<float>();
    testSampleRates<double>();
    testMonoRender<float>();
    testMonoRender<double>();

    std::printf(failures == 0 ? "CrystalLoFi engine tests PASSED\n" : "CrystalLoFi engine tests FAILED (%d)\n",
                failures);
    return failures == 0 ? 0 : 1;
}
