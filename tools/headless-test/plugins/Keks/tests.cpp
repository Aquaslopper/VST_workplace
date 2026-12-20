// ASan+UBSan DSP regression suite for Keks.
//
// Keks' processor uses APVTS, so the generic host-wrapper harness is not
// suitable. The engine header uses JUCE's native DSP filter; build this suite
// against the pinned JUCE modules (juce_core, juce_audio_basics, juce_dsp).
// It does not instantiate the APVTS or GUI wrapper.

#include "KeksDSP.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition)
    {
        ++failures;
        std::printf("[FAIL] %s\n", message);
    }
}

void testNativeFilterLifecycle()
{
    std::printf("[test] JUCE StateVariableTPTFilter lifecycle and hostile controls\n");
    for (const double sampleRate : { 8000.0, 44100.0, 96000.0, 192000.0 })
    {
        Keks::TPTLowpassFilter filter;
        filter.prepare(sampleRate);
        for (int i = 0; i < 48000; ++i)
        {
            const double cutoff = (i & 1) != 0 ? 50000.0 : 16.0;
            const double resonance = (i & 2) != 0 ? 1.0 : 0.0;
            const double input = (i & 1) != 0 ? 1.0 : -1.0;
            const double output = filter.processSubSample(input, cutoff, resonance);
            check(Keks::finiteValue(output), "filter produced non-finite output");
            check(std::abs(output) <= 100.0, "filter output exceeded state safety bound");
        }
        filter.reset();
        const auto quiet = filter.processSubSample(0.0, sampleRate, 1.0);
        check(Keks::finiteValue(quiet), "filter reset did not recover");
    }

    Keks::TPTLowpassFilter highQFilter;
    highQFilter.prepare(44100.0);
    double peak = 0.0;
    for (int i = 0; i < 44100; ++i)
    {
        const double output = highQFilter.processSubSample(i == 0 ? 1.0 : 0.0, 1000.0, 1.0);
        check(Keks::finiteValue(output), "max-resonance impulse response became non-finite");
        peak = std::max(peak, std::abs(output));
    }
    check(peak <= 100.0, "max-resonance impulse response exceeded safety bound");
}

void testEngineLifecycleAndNotes()
{
    std::printf("[test] synth note lifecycle, voice allocation, release, and re-prepare\n");
    Keks::KeksEngine engine;
    engine.prepare(44100.0);
    Keks::SynthParams params;
    params.masterVolume = 1.0f;
    params.cutoffHz = 18000.0f;
    params.ampAttack = 0.002f;
    params.ampSustain = 1.0f;

    for (const int note : { 48, 55, 60, 64, 67, 72 })
        engine.handleNoteOn(note, 1.0f, params);

    double peak = 0.0;
    for (int i = 0; i < 48000; ++i)
    {
        double left = 0.0;
        double right = 0.0;
        engine.processSample(params, left, right);
        check(Keks::finiteValue(left) && Keks::finiteValue(right), "synth generated non-finite output");
        peak = std::max(peak, std::max(std::abs(left), std::abs(right)));
    }
    check(peak > 1.0e-4, "held notes unexpectedly silent");

    engine.allNotesOff();
    for (int i = 0; i < 44100; ++i)
    {
        double left = 0.0;
        double right = 0.0;
        engine.processSample(params, left, right);
        check(Keks::finiteValue(left) && Keks::finiteValue(right), "release generated non-finite output");
    }

    engine.prepare(96000.0);
    engine.handleNoteOn(60, 0.8f, params);
    for (int i = 0; i < 9600; ++i)
    {
        double left = 0.0;
        double right = 0.0;
        engine.processSample(params, left, right);
        check(Keks::finiteValue(left) && Keks::finiteValue(right), "re-prepared synth generated non-finite output");
    }
    engine.reset();
}
}

int main()
{
    testNativeFilterLifecycle();
    testEngineLifecycleAndNotes();
    std::printf("Keks DSP tests: %s (%d failure(s))\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
