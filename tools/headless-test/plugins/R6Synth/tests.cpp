// Standalone engine test with real JUCE DSP. Does not exercise the host wrapper or editor.
#include "R6SynthEngine.h"
#include "R6Presets.h"
#include <algorithm>
#include <initializer_list>
#include <string>
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

struct DriveMetrics
{
    double rms = 0.0;
    double thirdHarmonic = 0.0;
};

template <typename Sample>
DriveMetrics measureDrive(float driveDb)
{
    constexpr int sampleRate = 48000;
    constexpr int windowStart = 512;
    constexpr int windowLength = 9600; // exactly 88 cycles of A4
    constexpr int blockLength = windowStart + windowLength;
    r6::Settings settings;
    settings.masterDb = 0.0f;
    settings.envelope = { 0.001f, 0.01f, 1.0f, 0.01f };
    auto& oscillator = settings.oscillators[0];
    oscillator.waveform = 0; // sine, so saturation-generated harmonics are measurable
    oscillator.level = 1.0f;
    oscillator.mixerLevel = 1.0f;
    oscillator.driveDb = driveDb;
    oscillator.filterBypass = true;

    r6::Engine<Sample> engine;
    engine.prepare(sampleRate, settings);
    engine.noteOn(1, 69, 1.0f, settings);
    std::vector<Sample> left(static_cast<size_t>(blockLength));
    engine.render(left.data(), nullptr, 0, blockLength);

    double sumSquares = 0.0, harmonicReal = 0.0, harmonicImag = 0.0;
    for (int i = windowStart; i < blockLength; ++i)
    {
        const auto sample = static_cast<double>(left[static_cast<size_t>(i)]);
        assert(std::isfinite(sample));
        sumSquares += sample * sample;
        const auto phase = 2.0 * juce::MathConstants<double>::pi * 3.0 * 440.0 * i / sampleRate;
        harmonicReal += sample * std::cos(phase);
        harmonicImag -= sample * std::sin(phase);
    }
    return { std::sqrt(sumSquares / windowLength),
             2.0 * std::hypot(harmonicReal, harmonicImag) / windowLength };
}

template <typename Sample>
void testEngine()
{
    r6::Envelope antiClickEnvelope;
    antiClickEnvelope.setSampleRate(48000.0);
    antiClickEnvelope.setParameters({ 0.001f, 0.01f, 1.0f, 0.01f });
    antiClickEnvelope.noteOn();
    const auto firstEnvelopeSample = antiClickEnvelope.getNextSample();
    assert(firstEnvelopeSample > 0.0f && firstEnvelopeSample < 0.03f);
    float envelopeAfterOneMs = firstEnvelopeSample;
    for (int i = 1; i < 48; ++i) envelopeAfterOneMs = antiClickEnvelope.getNextSample();
    assert(envelopeAfterOneMs >= 0.99f);

    r6::Settings onsetSettings;
    onsetSettings.masterDb = 0.0f;
    onsetSettings.envelope = { 0.001f, 0.01f, 1.0f, 0.01f };
    auto& onsetOsc = onsetSettings.oscillators[0];
    onsetOsc.waveform = 1; // saw
    onsetOsc.level = 1.0f;
    onsetOsc.mixerLevel = 1.0f;
    onsetOsc.filterBypass = true;
    r6::Engine<Sample> onsetEngine;
    onsetEngine.prepare(48000.0, onsetSettings);
    onsetEngine.noteOn(1, 69, 1.0f, onsetSettings);
    std::array<Sample, 48> onsetLeft {}, onsetRight {};
    onsetEngine.render(onsetLeft.data(), onsetRight.data(), 0, 1);
    assert(std::abs(onsetLeft[0]) < Sample(0.01));
    onsetEngine.render(onsetLeft.data(), onsetRight.data(), 1, 48);
    bool onsetAudible = false;
    for (const auto sample : onsetLeft)
    {
        assert(std::isfinite(sample));
        onsetAudible = onsetAudible || std::abs(sample) > Sample(0.01);
    }
    assert(onsetAudible);

    const auto cleanDrive = measureDrive<Sample>(0.0f);
    const auto saturatedDrive = measureDrive<Sample>(18.0f);
    assert(saturatedDrive.rms >= cleanDrive.rms);
    assert(saturatedDrive.thirdHarmonic > cleanDrive.thirdHarmonic + 0.01);

    auto engine = std::make_unique<r6::Engine<Sample>>();
    r6::Settings settings;
    settings.oscillators[0].level = 1.0f;
    settings.envelope = { 0.001f, 0.01f, 1.0f, 0.01f };
    engine->prepare(48000, settings);
    constexpr int length = 8192;
    std::vector<Sample> left(length), right(length);
    engine->render(left.data(), right.data(), 0, length);
    for (auto x : left) assert(x == 0);

    // Mirror the processor's factory defaults and exercise a fresh MIDI note
    // at the open-filter ceiling, including the 4-voice / Poly / Unison-1 defaults.
    r6::Settings factorySettings;
    assert(factorySettings.polyphony == 4);
    assert(factorySettings.voiceMode == 0);
    assert(factorySettings.unison == 1);
    assert(factorySettings.masterDb == 0.0f);
    assert(factorySettings.glide == 0.0f);
    assert(factorySettings.detune == 12.0f);
    assert(factorySettings.spread == 0.5f);
    assert(factorySettings.activeRoutes == 4);
    for (const auto& route : factorySettings.routes)
        assert(route.source == 0 && route.destination == 0 && route.amount == 0.0f);
    static constexpr int expectedDefaultWaveforms[] { 1, 2, 4, 1, 5, 0 };
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto& osc = factorySettings.oscillators[static_cast<size_t>(i)];
        assert(osc.level == 1.0f && osc.mixerLevel == 0.8f && osc.keyTrack == 0.8f);
        assert(osc.mute == (i != 0));
        assert(osc.waveform == expectedDefaultWaveforms[i]);
    }
    factorySettings.envelope = { 0.3f, 1.0f, 0.75f, 0.4f };
    static constexpr int factoryWaveforms[] { 1, 2, 4, 1, 5, 0 };
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        auto& osc = factorySettings.oscillators[static_cast<size_t>(i)];
        osc.waveform = factoryWaveforms[i];
        osc.level = 1.0f;
        osc.mixerLevel = 1.0f;
        osc.cutoff = 8000.0f;
        osc.mute = i != 0;
    }
    engine->prepare(48000, factorySettings);
    engine->noteOn(1, 69, 1.0f, factorySettings);
    engine->render(left.data(), right.data(), 0, length);
    engine->applyOutputSafetyGuard(left.data(), right.data(), length);
    bool audible = false;
    for (int i = 0; i < length; ++i)
    {
        const auto leftSample = left[static_cast<size_t>(i)];
        const auto rightSample = right[static_cast<size_t>(i)];
        assert(std::isfinite(leftSample) && leftSample >= Sample(-2) && leftSample <= Sample(2));
        assert(std::isfinite(rightSample) && rightSample >= Sample(-2) && rightSample <= Sample(2));
        audible = audible || leftSample != Sample(0) || rightSample != Sample(0);
    }
    assert(audible);

    settings = {};
    settings.oscillators[0].level = 1.0f;
    settings.envelope = { 0.001f, 0.01f, 1.0f, 0.01f };
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1.0f, settings);
    engine->render(left.data(), right.data(), 0, length);
    engine->applyOutputSafetyGuard(left.data(), right.data(), length);
    double energy = 0;
    for (auto x : left) { assert(std::isfinite(x) && x >= -2 && x <= 2); energy += x * x; }
    assert(energy > 1.0);
    // A4 should produce approximately 440 cycles per second.
    int crossings = 0;
    for (int i = 2049; i < length; ++i)
        if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++crossings;
    assert(crossings >= 54 && crossings <= 58);
    engine->noteOff(1, 69);
    engine->render(left.data(), right.data(), 0, length);
    assert(std::abs(left.back()) < 1.0e-6);
    for (auto& osc : settings.oscillators) { osc.level = 1.0f; osc.resonance = 1.0f; osc.cutoff = 20000; }
    settings.masterDb = 6;
    engine->update(settings);
    for (int i = 0; i < 20; ++i) engine->noteOn(1, 48 + i, 1.0f, settings);
    engine->render(left.data(), right.data(), 0, length);
    Sample rawPeak = 0;
    for (const auto x : left) rawPeak = std::max(rawPeak, std::abs(x));
    assert(rawPeak > 1); // the engine keeps signal headroom; the wrapper guard is separate
    engine->applyOutputSafetyGuard(left.data(), right.data(), length);
    for (auto x : left) assert(std::isfinite(x) && x >= -2 && x <= 2);
    engine->allNotesOff(1, true);
    engine->render(left.data(), nullptr, 0, length);
    for (auto x : left) assert(x == 0);
    // Release from the attack stage must survive repeated block parameter updates,
    // even when sustain is zero.
    settings.envelope = { 0.1f, 0.1f, 0.0f, 0.2f };
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1.0f, settings);
    engine->render(left.data(), nullptr, 0, 2400);
    engine->noteOff(1, 69);
    double releaseEnergy = 0;
    for (int i = 0; i < 16; ++i)
    {
        engine->update(settings);
        engine->render(left.data(), nullptr, 0, 256);
        for (int n = 0; n < 256; ++n) releaseEnergy += left[static_cast<size_t>(n)] * left[static_cast<size_t>(n)];
    }
    assert(releaseEnergy > 0.01);
    engine->prepare(44100, settings);
    engine->render(left.data(), nullptr, 0, length);
    for (auto x : left) assert(x == 0);
    // A one-voice limit steals the first note when the second is played.
    settings = {};
    settings.oscillators[0].level = 1;
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.polyphony = 1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 60, 1, settings);
    engine->noteOn(1, 61, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    engine->noteOff(1, 61);
    engine->render(left.data(), nullptr, 0, length);
    assert(std::abs(left.back()) < 1.0e-6);
    // Eight-voice mode steals the oldest note on the ninth note.
    settings = {};
    settings.oscillators[0].level = 1;
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.polyphony = 8;
    engine->prepare(48000, settings);
    for (int n = 60; n < 69; ++n) engine->noteOn(1, n, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    for (int n = 61; n < 69; ++n) engine->noteOff(1, n);
    engine->render(left.data(), nullptr, 0, length);
    assert(std::abs(left.back()) < 1.0e-6);

    // Sixteen-voice mode keeps nine notes; reducing to eight retires the oldest.
    settings.polyphony = 16;
    engine->prepare(48000, settings);
    for (int n = 60; n < 69; ++n) engine->noteOn(1, n, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    for (int n = 61; n < 69; ++n) engine->noteOff(1, n);
    engine->render(left.data(), nullptr, 0, length);
    double remaining = 0;
    for (int i = length - 1024; i < length; ++i) remaining += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)];
    assert(remaining > 0.01);
    engine->allNotesOff(1, true);
    for (int n = 60; n < 76; ++n) engine->noteOn(1, n, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    settings.polyphony = 8;
    engine->update(settings);
    for (int n = 68; n < 76; ++n) engine->noteOff(1, n);
    engine->render(left.data(), nullptr, 0, length);
    assert(std::abs(left.back()) < 1.0e-6);

    // A sleeping filter must become audible when its oscillator is brought up.
    settings = {};
    settings.oscillators[0].level = 0.0f;
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    for (int i = 0; i < 1024; ++i) assert(left[static_cast<size_t>(i)] == 0);
    settings.oscillators[1].level = 1;
    settings.oscillators[1].mute = false;
    engine->update(settings);
    engine->render(left.data(), nullptr, 0, length);
    double awakened = 0;
    for (auto x : left) awakened += x * x;
    assert(awakened > 0.01);

    // Churn voices, automate levels, and alternate output layouts and block sizes.
    for (int i = 0; i < 300; ++i)
    {
        const int note = 36 + (i % 60);
        if ((i % 4) == 0) engine->noteOff(1, note);
        else engine->noteOn(1, note, 0.7f, settings);
        settings.oscillators[1].level = (i % 11) < 5 ? 0.0f : 1.0f;
        settings.polyphony = (i % 17) < 8 ? 8 : 16;
        engine->update(settings);
        const int count = i % 65; // includes zero samples
        auto* rightOutput = (i % 2) ? right.data() : nullptr;
        engine->render(left.data(), rightOutput, 0, count);
        engine->applyOutputSafetyGuard(left.data(), rightOutput, count);
        for (int n = 0; n < count; ++n)
        {
            const auto x = left[static_cast<size_t>(n)];
            assert(std::isfinite(x) && x >= -2 && x <= 2);
        }
    }

    // Every waveform produces a finite, non-silent output, including noise.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].level = 1;
    for (int wave = 0; wave < 6; ++wave)
    {
        settings.oscillators[0].waveform = wave;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        engine->applyOutputSafetyGuard(left.data(), nullptr, length);
        double power = 0;
        for (auto x : left) { assert(std::isfinite(x) && std::abs(x) <= 2); power += x * x; }
        assert(power > 0.01);
    }
    // Band 1 is limited to two harmonics; the third must not be present.
    r6::BandlimitedWaveforms tables;
    assert(r6::BandlimitedWaveforms::bandFor(48000, 7000) == 1);
    for (int shape = 0; shape < 4; ++shape)
    {
        double thirdSin = 0, thirdCos = 0;
        for (int i = 0; i < 2048; ++i)
        {
            const double angle = 2.0 * std::numbers::pi_v<double> * i / 2048.0;
            const double value = tables.sample(shape, 1, angle - std::numbers::pi_v<double>);
            thirdSin += value * std::sin(3 * angle);
            thirdCos += value * std::cos(3 * angle);
        }
        assert(std::hypot(thirdSin, thirdCos) / 2048 < 1.0e-6);
    }

    // ADSR, AD and AHDSR use the requested stage times and hold behavior.
    {
        r6::Envelope env;
        env.setSampleRate(1000);
        env.setParameters({ 0.01f, 0.01f, 0.3f, 0.02f });
        env.setModeAndHold(2, 0.05f);
        env.noteOn();
        for (int i = 0; i < 10; ++i) env.getNextSample();
        for (int i = 0; i < 40; ++i) assert(env.getNextSample() > 0.99f);
        for (int i = 0; i < 40; ++i) env.getNextSample();
        assert(std::abs(env.getNextSample() - 0.3f) < 0.01f);
        env.noteOff();
        for (int i = 0; i < 30; ++i) env.getNextSample();
        assert(!env.isActive());
        env.reset(); env.setModeAndHold(1, 0); env.noteOn(); env.noteOff();
        float peak = 0;
        for (int i = 0; i < 40; ++i) peak = std::max(peak, env.getNextSample());
        assert(peak > 0.99f && !env.isActive());
        env.reset(); env.setModeAndHold(0, 0); env.noteOn();
        for (int i = 0; i < 30; ++i) env.getNextSample();
        assert(env.isActive());
        env.noteOff();
        for (int i = 0; i < 30; ++i) env.getNextSample();
        assert(!env.isActive());
    }

    // Exercise every oscillator's parameters independently.
    for (int channel = 0; channel < r6::oscillatorCount; ++channel)
    {
        settings = {};
        settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
        auto& s = settings.oscillators[static_cast<size_t>(channel)];
        s.level = 1; s.waveform = 1; s.cutoff = 800; s.resonance = 0.2f; s.mute = false;
        engine->prepare(48000, settings);
        engine->noteOn(1, 72, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        const auto reference = left;
        const auto original = s;
        for (int parameter = 0; parameter < 13; ++parameter)
        {
            s = original;
            switch (parameter)
            {
                case 0: s.waveform = 4; break;
                case 1: s.octave = -1; break;
                case 2: s.semitone = 7; break;
                case 3: s.fine = 35; break;
                case 4: s.level = 0.4f; break;
                case 5: s.pan = 1; break;
                case 6: s.cutoff = 3000; break;
                case 7: s.resonance = 0.6f; break;
                case 8: s.driveDb = 18; break;
                case 9: s.keyTrack = 1; break;
                case 10: s.filterMode = 0; break;
                case 11: s.mixerLevel = 0.4f; break;
                case 12: s.mute = true; break;
            }
            engine->prepare(48000, settings);
            engine->noteOn(1, 72, 1, settings);
            engine->render(left.data(), nullptr, 0, length);
            double difference = 0;
            for (int i = 4096; i < length; ++i) difference += std::abs(left[static_cast<size_t>(i)] - reference[static_cast<size_t>(i)]);
            assert(difference > 0.001);
        }
    }

    // Each oscillator and every mixer switch must affect the output.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    for (int channel = 0; channel < r6::oscillatorCount; ++channel)
    {
        settings.oscillators[static_cast<size_t>(channel)].level = 1;
        settings.oscillators[static_cast<size_t>(channel)].mute = false;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), right.data(), 0, length);
        double power = 0;
        for (auto x : left) power += x * x;
        assert(power > 0.01);
        settings.oscillators[static_cast<size_t>(channel)].mute = true;
        engine->update(settings);
        engine->render(left.data(), right.data(), 0, length);
        assert(std::abs(left.back()) < 1.0e-6);
        settings.oscillators[static_cast<size_t>(channel)].mute = false;
        settings.oscillators[static_cast<size_t>(channel)].level = 0;
    }
    // Solo each channel in turn against a second, oppositely panned channel.
    for (int channel = 0; channel < r6::oscillatorCount; ++channel)
    {
        settings = {};
        settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
        auto& isolated = settings.oscillators[static_cast<size_t>(channel)];
        auto& other = settings.oscillators[static_cast<size_t>((channel + 1) % r6::oscillatorCount)];
        isolated.level = other.level = 1;
        isolated.mute = other.mute = false;
        isolated.pan = -1; isolated.solo = true; other.pan = 1;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), right.data(), 0, length);
        double lp = 0, rp = 0;
        for (int i = 4096; i < length; ++i) { lp += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)]; rp += right[static_cast<size_t>(i)] * right[static_cast<size_t>(i)]; }
        assert(lp > 0.01 && rp < 1.0e-8);
    }
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].level = settings.oscillators[1].level = 1;
    settings.oscillators[1].mute = false;
    settings.oscillators[0].solo = true;
    settings.oscillators[1].pan = 1;
    settings.oscillators[0].pan = -1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), right.data(), 0, length);
    double leftPower = 0, rightPower = 0;
    for (int i = 4096; i < length; ++i) { leftPower += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)]; rightPower += right[static_cast<size_t>(i)] * right[static_cast<size_t>(i)]; }
    assert(leftPower > 0.01 && rightPower < 1.0e-8);
    settings.oscillators[0].solo = false;
    settings.oscillators[0].mixerLevel = 0;
    engine->update(settings);
    engine->render(left.data(), right.data(), 0, length);
    leftPower = rightPower = 0;
    for (int i = 4096; i < length; ++i) { leftPower += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)]; rightPower += right[static_cast<size_t>(i)] * right[static_cast<size_t>(i)]; }
    assert(leftPower < 1.0e-8 && rightPower > 0.01);

    // The ladder slope, drive and key tracking alter the signal.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    auto& osc = settings.oscillators[0];
    osc.level = 1; osc.waveform = 1; osc.cutoff = 700;
    const auto measure = [&](int note)
    {
        engine->prepare(48000, settings);
        engine->noteOn(1, note, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        double power = 0;
        for (int i = 4096; i < length; ++i) power += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)];
        return power;
    };
    osc.filterMode = 1; const auto slope24 = measure(84);
    osc.filterMode = 0; const auto slope12 = measure(84);
    assert(slope12 > slope24 * 1.1);
    osc.filterBypass = true; const auto bypass = measure(84);
    assert(bypass > slope12 * 1.1);
    // Switching an active voice into bypass ramps the filtered path down to dry.
    osc.filterBypass = false; osc.filterMode = 1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 84, 1, settings);
    engine->render(left.data(), nullptr, 0, 512);
    osc.filterBypass = true;
    engine->update(settings);
    engine->render(left.data(), nullptr, 0, length);
    engine->applyOutputSafetyGuard(left.data(), nullptr, length);
    for (const auto sample : left) assert(std::isfinite(sample) && sample >= -2 && sample <= 2);
    osc.filterBypass = false;
    osc.filterMode = 1; osc.keyTrack = 0; const auto noTracking = measure(84);
    osc.keyTrack = 1; const auto tracking = measure(84);
    assert(tracking > noTracking * 1.1);
    osc.keyTrack = 0; osc.cutoff = 10000; osc.driveDb = 0; const auto clean = measure(69);
    osc.driveDb = 24; const auto driven = measure(69);
    assert(std::abs(clean - driven) > 1.0e-4);

    // Rapid cutoff motion and 0–100% resonance automation remain finite and bounded.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    auto& sweepOsc = settings.oscillators[0];
    sweepOsc.level = 1.0f;
    sweepOsc.waveform = 1;
    sweepOsc.filterBypass = false;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1.0f, settings);
    constexpr int sweepBlock = 128;
    for (int block = 0; block < 96; ++block)
    {
        const int cutoffPhase = block % 32;
        const auto cutoffPosition = cutoffPhase < 16 ? cutoffPhase / 15.0f : (31 - cutoffPhase) / 15.0f;
        sweepOsc.cutoff = 20.0f + cutoffPosition * 19980.0f;
        sweepOsc.resonance = (block / 16) % 2 == 0 ? 0.0f : 1.0f;
        engine->update(settings);
        engine->render(left.data(), nullptr, 0, sweepBlock);
        engine->applyOutputSafetyGuard(left.data(), nullptr, sweepBlock);
        for (int i = 0; i < sweepBlock; ++i)
            assert(std::isfinite(left[static_cast<size_t>(i)])
                && left[static_cast<size_t>(i)] >= Sample(-2)
                && left[static_cast<size_t>(i)] <= Sample(2));
    }

    // Each envelope's attack, hold, decay, sustain, release and mode affects audio.
    for (int envelope = 0; envelope < 4; ++envelope)
    {
        settings = {};
        settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
        if (envelope == 0) settings.oscillators[0].level = 1;
        else settings.routes[0] = { envelope + 3, 1, 1.0f };
        auto& target = envelope == 0 ? settings.envelope : settings.auxiliaryEnvelopes[static_cast<size_t>(envelope - 1)];
        target = { 0.01f, 0.04f, 0.6f, 0.03f };
        settings.envelopeModes[static_cast<size_t>(envelope)] = 2;
        settings.envelopeHold[static_cast<size_t>(envelope)] = 0.03f;
        const auto renderEnvelope = [&]
        {
            engine->prepare(48000, settings);
            engine->noteOn(1, 69, 1, settings);
            engine->render(left.data(), nullptr, 0, 4096);
            engine->noteOff(1, 69);
            engine->render(left.data(), nullptr, 4096, length);
        };
        renderEnvelope();
        const auto reference = left;
        const auto original = target;
        for (int field = 0; field < 6; ++field)
        {
            target = original;
            settings.envelopeModes[static_cast<size_t>(envelope)] = 2;
            settings.envelopeHold[static_cast<size_t>(envelope)] = 0.03f;
            if (field == 0) target.attack = 0.08f;
            if (field == 1) settings.envelopeHold[static_cast<size_t>(envelope)] = 0.08f;
            if (field == 2) target.decay = 0.12f;
            if (field == 3) target.sustain = 0.1f;
            if (field == 4) target.release = 0.15f;
            if (field == 5) settings.envelopeModes[static_cast<size_t>(envelope)] = 0;
            renderEnvelope();
            double difference = 0;
            for (int i = 0; i < length; ++i) difference += std::abs(left[static_cast<size_t>(i)] - reference[static_cast<size_t>(i)]);
            assert(difference > 0.001);
        }
    }

    // All eight routing slots accept a source, amount, and destination.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].level = 0.0f;
    settings.activeRoutes = r6::routeCount;
    settings.macros[0] = 1.0f;
    for (int slot = 0; slot < r6::routeCount; ++slot)
    {
        settings.routes = {};
        settings.routes[static_cast<size_t>(slot)] = { 10, 1, 1.0f }; // macro 1 -> osc 1 level
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        engine->applyOutputSafetyGuard(left.data(), nullptr, length);
        double power = 0;
        for (auto x : left) power += x * x;
        assert(power > 0.01);
    }
    settings.routes = {};
    settings.activeRoutes = 1;
    settings.routes[1] = { 10, 1, 1.0f };
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, length);
    for (auto x : left) assert(x == 0);
    settings.activeRoutes = 2;
    engine->update(settings);
    engine->render(left.data(), nullptr, 0, length);
    double activated = 0;
    for (auto x : left) activated += x * x;
    assert(activated > 0.01);
    // Each destination responds to modulation, including the all-oscillator routes.
    for (int destination = 1; destination <= 27; ++destination)
    {
        settings = {};
        settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
        const int target = destination <= 24 ? (destination - 1) % 6 : 0;
        auto& targetOsc = settings.oscillators[static_cast<size_t>(target)];
        targetOsc.level = 0.3f; targetOsc.waveform = 1; targetOsc.cutoff = 900; targetOsc.driveDb = 6;
        targetOsc.mute = false;
        engine->prepare(48000, settings);
        engine->noteOn(1, 72, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        const auto baseline = left;
        settings.macros[0] = 1;
        settings.routes[0] = { 10, destination, 0.5f };
        engine->prepare(48000, settings);
        engine->noteOn(1, 72, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        double difference = 0;
        for (int i = 4096; i < length; ++i) difference += std::abs(left[static_cast<size_t>(i)] - baseline[static_cast<size_t>(i)]);
        assert(difference > 0.01);
    }
    // Mod wheel, channel/poly aftertouch, velocity, all envelopes and macros act as sources.
    for (int source = 3; source <= 13; ++source)
    {
        settings = {};
        settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
        for (auto& env : settings.auxiliaryEnvelopes) env = { 0.001f, 0.001f, 1.0f, 0.01f };
        for (auto& macro : settings.macros) macro = 1;
        settings.routes[0] = { source, 1, 1.0f };
        engine->prepare(48000, settings);
        engine->setModWheel(1, 1);
        engine->setAftertouch(1, -1, 1);
        engine->noteOn(1, 69, 1, settings);
        engine->setAftertouch(1, 69, 1);
        engine->render(left.data(), nullptr, 0, length);
        double power = 0;
        for (auto x : left) power += x * x;
        assert(power > 0.01);
    }
    // LFO shape, delay, rate and tempo sync all alter the routed modulation.
    for (int lfo = 0; lfo < r6::lfoCount; ++lfo)
    {
        settings = {};
        settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
        settings.oscillators[0].level = 0.5f;
        settings.routes[0] = { lfo + 1, 1, 0.5f };
        settings.lfos[static_cast<size_t>(lfo)].rate = 5;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        const auto sineLfo = left;
        for (int shape = 1; shape < 4; ++shape)
        {
            settings.lfos[static_cast<size_t>(lfo)].shape = shape;
            engine->prepare(48000, settings);
            engine->noteOn(1, 69, 1, settings);
            engine->render(left.data(), nullptr, 0, length);
            double difference = 0;
            for (int i = 0; i < length; ++i) difference += std::abs(left[static_cast<size_t>(i)] - sineLfo[static_cast<size_t>(i)]);
            assert(difference > 0.01);
        }
        settings.lfos[static_cast<size_t>(lfo)].shape = 0;
        settings.lfos[static_cast<size_t>(lfo)].delay = 1.0f;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        double difference = 0;
        for (int i = 0; i < length; ++i) difference += std::abs(left[static_cast<size_t>(i)] - sineLfo[static_cast<size_t>(i)]);
        assert(difference > 0.01);
        settings.lfos[static_cast<size_t>(lfo)].delay = 0;
        settings.lfos[static_cast<size_t>(lfo)].sync = true;
        settings.bpm = 60;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        const auto at60 = left;
        settings.bpm = 120;
        engine->prepare(48000, settings);
        engine->noteOn(1, 69, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        difference = 0;
        for (int i = 0; i < length; ++i) difference += std::abs(left[static_cast<size_t>(i)] - at60[static_cast<size_t>(i)]);
        assert(difference > 0.01);
    }

    // Oscillator-to-oscillator hard sync changes the target waveform.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[1].level = 1;
    settings.oscillators[1].mute = false;
    settings.oscillators[1].waveform = 1;
    settings.oscillators[1].semitone = 7;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, length);
    const auto unsynced = left;
    settings.routes[0] = { 14, 29, 1.0f }; // osc 1 syncs osc 2
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, length);
    double syncDifference = 0;
    for (int i = 1024; i < length; ++i) syncDifference += std::abs(left[static_cast<size_t>(i)] - unsynced[static_cast<size_t>(i)]);
    assert(syncDifference > 1.0);

    // Transpose and pitch bend change pitch, including channel-specific bend.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].level = 1;
    settings.transpose = 12;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, length);
    int highCrossings = 0;
    for (int i = 2049; i < length; ++i)
        if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++highCrossings;
    assert(highCrossings >= 110 && highCrossings <= 116);
    settings.transpose = 0;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->setPitchWheel(2, 16383); // another channel must not affect this voice
    engine->render(left.data(), nullptr, 0, length);
    int normalCrossings = 0;
    for (int i = 2049; i < length; ++i)
        if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++normalCrossings;
    assert(normalCrossings >= 54 && normalCrossings <= 58);
    engine->setPitchWheel(1, 16383);
    engine->render(left.data(), nullptr, 0, length);
    highCrossings = 0;
    for (int i = 4097; i < length; ++i)
        if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++highCrossings;
    assert(highCrossings >= 73 && highCrossings <= 77);

    // Bend range independently changes the extent of wheel pitch modulation.
    settings.pitchBendRange = 2;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->setPitchWheel(1, 16383);
    engine->render(left.data(), nullptr, 0, length);
    int narrowCrossings = 0;
    for (int i = 4097; i < length; ++i)
        if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++narrowCrossings;
    assert(narrowCrossings > 40 && narrowCrossings < highCrossings - 15);

    // Master gain is post-mixer and can be changed while sounding.
    settings.pitchBendRange = 12;
    settings.masterDb = 0;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, length);
    double loud = 0, quiet = 0;
    for (int i = 4096; i < length; ++i) loud += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)];
    settings.masterDb = -20;
    engine->update(settings);
    engine->render(left.data(), nullptr, 0, length);
    for (int i = 4096; i < length; ++i) quiet += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)];
    assert(quiet < loud * 0.02 && quiet > loud * 0.005);

    // Mono legato returns to the most recently held note on release.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].level = 1;
    settings.voiceMode = 1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    engine->noteOn(1, 72, 1, settings);
    engine->render(left.data(), nullptr, 0, 1024);
    engine->noteOff(1, 72);
    engine->render(left.data(), nullptr, 0, length);
    normalCrossings = 0;
    for (int i = 2049; i < length; ++i)
        if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++normalCrossings;
    assert(normalCrossings >= 54 && normalCrossings <= 58);
    engine->noteOff(1, 69);
    engine->render(left.data(), nullptr, 0, length);
    assert(std::abs(left.back()) < 1.0e-6);

    // Portamento glides overlapping notes; Always also glides separated notes.
    for (int glideMode = 0; glideMode < 2; ++glideMode)
    {
        settings.glide = 0.1f; settings.glideMode = glideMode;
        engine->prepare(48000, settings);
        engine->noteOn(1, 60, 1, settings);
        engine->render(left.data(), nullptr, 0, 1024);
        if (glideMode == 1)
        {
            engine->noteOff(1, 60);
            engine->render(left.data(), nullptr, 0, length);
        }
        engine->noteOn(1, 72, 1, settings);
        engine->render(left.data(), nullptr, 0, length);
        int early = 0, late = 0;
        for (int i = 1; i < 1500; ++i) if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++early;
        for (int i = 5001; i < 6500; ++i) if (left[static_cast<size_t>(i - 1)] <= 0 && left[static_cast<size_t>(i)] > 0) ++late;
        assert(late > early + 3);
    }
    // Unison detune changes the sound and spread separates the channels.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].level = 1;
    settings.unison = 1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), right.data(), 0, length);
    const auto single = left;
    settings.unison = 4; settings.detune = 30; settings.spread = 1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), right.data(), 0, length);
    double unisonDifference = 0, stereoDifference = 0;
    for (int i = 1024; i < length; ++i)
    {
        unisonDifference += std::abs(left[static_cast<size_t>(i)] - single[static_cast<size_t>(i)]);
        stereoDifference += std::abs(left[static_cast<size_t>(i)] - right[static_cast<size_t>(i)]);
    }
    assert(unisonDifference > 0.1 && stereoDifference > 0.1);

    // Unison mode forces at least two layers even with the Unison control at 1.
    settings.voiceMode = 2; settings.unison = 1; settings.spread = 1;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), right.data(), 0, length);
    double monoUnisonStereoDifference = 0;
    for (int i = 1024; i < length; ++i)
        monoUnisonStereoDifference += std::abs(left[static_cast<size_t>(i)] - right[static_cast<size_t>(i)]);
    assert(monoUnisonStereoDifference > 0.1);

    // Zero-detune, zero-spread unison remains aligned and fully audible.
    settings.voiceMode = 0; settings.unison = 4; settings.detune = 0; settings.spread = 0;
    settings.oscillators[0].waveform = 0; settings.oscillators[0].filterBypass = true;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    engine->render(left.data(), right.data(), 0, length);
    double zeroDetunePower = 0;
    for (int i = 1024; i < length; ++i) zeroDetunePower += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)];
    assert(zeroDetunePower > 1.0);

    // Unison mode is polyphonic up to the configured voice limit.
    settings.voiceMode = 2; settings.unison = 3; settings.polyphony = 4;
    engine->prepare(48000, settings);
    engine->noteOn(1, 60, 1, settings);
    engine->render(left.data(), right.data(), 0, 512);
    engine->noteOn(1, 64, 1, settings);
    engine->render(left.data(), right.data(), 0, 2048);
    engine->noteOff(1, 60);
    engine->render(left.data(), right.data(), 0, 4096);
    double unisonChordPower = 0;
    for (int i = 1024; i < 4096; ++i) unisonChordPower += left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)];
    assert(unisonChordPower > 0.1);
    engine->noteOff(1, 64);
    engine->render(left.data(), right.data(), 0, length);
    assert(std::abs(left.back()) < 1.0e-6);

    // Rapid retriggers preserve continuity in ADSR, AD, and AHDSR modes.
    for (int mode = 0; mode < 3; ++mode)
    {
        settings = {};
        settings.voiceMode = 0;
        settings.polyphony = 1;
        settings.envelopeModes[0] = mode;
        settings.envelopeHold[0] = 0.01f;
        settings.envelope = { 0.002f, 0.02f, 0.7f, 0.03f };
        settings.oscillators[0].waveform = 0;
        settings.oscillators[0].level = 1;
        settings.oscillators[0].filterBypass = true;
        engine->prepare(48000, settings);
        engine->noteOn(1, 60, 1, settings);
        engine->render(left.data(), nullptr, 0, 256);
        auto previous = left[255];
        for (int retrigger = 0; retrigger < 8; ++retrigger)
        {
            engine->noteOn(1, 61 + retrigger, 1, settings);
            engine->render(left.data(), nullptr, 0, 128);
            assert(std::abs(left[0] - previous) < Sample(0.2));
            previous = left[127];
            for (int i = 1; i < 128; ++i)
                assert(std::abs(left[static_cast<size_t>(i)] - left[static_cast<size_t>(i - 1)]) < Sample(0.2));
        }
    }

    // Eight rapid notes with a four-voice limit steal voices without abrupt
    // output steps or resetting active filter state.
    settings = {};
    settings.polyphony = 4;
    settings.voiceMode = 0;
    settings.envelope = { 0.001f, 0.005f, 1.0f, 0.05f };
    settings.oscillators[0].waveform = 0;
    settings.oscillators[0].level = 1;
    settings.oscillators[0].cutoff = 1200;
    settings.oscillators[0].resonance = 0.65f;
    std::array<Sample, 256> stealAudio {};
    engine->prepare(48000, settings);
    engine->noteOn(1, 60, 0.7f, settings);
    engine->render(stealAudio.data(), nullptr, 0, static_cast<int>(stealAudio.size()));
    auto previousSample = stealAudio.back();
    Sample stealMaxStep = 0, stealPower = 0;
    for (int note = 61; note < 68; ++note)
    {
        engine->noteOn(1, note, 0.45f + 0.05f * static_cast<float>(note % 4), settings);
        engine->render(stealAudio.data(), nullptr, 0, static_cast<int>(stealAudio.size()));
        stealMaxStep = std::max(stealMaxStep, std::abs(stealAudio[0] - previousSample));
        for (size_t i = 1; i < stealAudio.size(); ++i)
            stealMaxStep = std::max(stealMaxStep, std::abs(stealAudio[i] - stealAudio[i - 1]));
        for (const auto sample : stealAudio)
        {
            assert(std::isfinite(sample));
            stealPower += sample * sample;
        }
        previousSample = stealAudio.back();
    }
    assert(stealPower > Sample(1));
    assert(stealMaxStep < Sample(0.2));

    // A Square LFO routed to oscillator level is smoothed across its steps.
    settings = {};
    settings.envelope = { 0.001f, 0.001f, 1.0f, 0.01f };
    settings.oscillators[0].waveform = 0;
    settings.oscillators[0].level = 0.5f;
    settings.oscillators[0].filterBypass = true;
    settings.lfos[0].shape = 3;
    settings.lfos[0].rate = 10.0f;
    settings.routes[0] = { 1, 1, 1.0f };
    engine->prepare(48000, settings);
    engine->noteOn(1, 60, 1, settings);
    std::array<Sample, 24000> squareOutput {};
    engine->render(squareOutput.data(), nullptr, 0, static_cast<int>(squareOutput.size()));
    Sample maxStep = 0, squarePower = 0;
    for (size_t i = 1; i < squareOutput.size(); ++i)
    {
        maxStep = std::max(maxStep, std::abs(squareOutput[i] - squareOutput[i - 1]));
        squarePower += squareOutput[i] * squareOutput[i];
    }
    assert(squarePower > Sample(1));
    assert(maxStep < Sample(0.12));

    // Square-LFO pitch modulation uses a short ramp and remains click-free.
    settings.routes = {};
    settings.lfos[0].shape = 3;
    settings.lfos[0].rate = 5.0f;
    settings.oscillators[0].level = 1.0f;
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    std::array<Sample, 24000> pitchReference {};
    engine->render(pitchReference.data(), nullptr, 0, static_cast<int>(pitchReference.size()));
    settings.routes[0] = { 1, 19, 0.5f };
    engine->prepare(48000, settings);
    engine->noteOn(1, 69, 1, settings);
    std::array<Sample, 24000> pitchOutput {};
    engine->render(pitchOutput.data(), nullptr, 0, static_cast<int>(pitchOutput.size()));
    Sample pitchMaxStep = 0, pitchDifference = 0, pitchPower = 0;
    for (size_t i = 1; i < pitchOutput.size(); ++i)
    {
        pitchMaxStep = std::max(pitchMaxStep, std::abs(pitchOutput[i] - pitchOutput[i - 1]));
        pitchDifference += std::abs(pitchOutput[i] - pitchReference[i]);
        pitchPower += pitchOutput[i] * pitchOutput[i];
    }
    assert(pitchDifference > Sample(10));
    assert(pitchPower > Sample(1));
    assert(pitchMaxStep < Sample(0.18));

    // Out-of-band pitches must not be silently retuned to the Nyquist limit.
    settings.voiceMode = 0; settings.unison = 1; settings.detune = 0; settings.spread = 0;
    settings.routes = {}; settings.lfos = {};
    settings.oscillators[0].waveform = 0;
    for (auto& osc : settings.oscillators) { osc.level = 1; osc.octave = 4; }
    engine->prepare(44100, settings);
    engine->noteOn(1, 127, 1.0f, settings);
    engine->render(left.data(), nullptr, 0, length);
    for (auto x : left) assert(x == 0);
}
// Exercise every processor parameter's corresponding engine setting at both
// ends of its range. This is a DSP safety sweep, not an APVTS/host/UI test.
template <typename Sample>
void testAllSettings()
{
    auto engine = std::make_unique<r6::Engine<Sample>>();
    r6::Settings baseline;
    baseline.oscillators[0].level = 1.0f;
    baseline.envelope = { 0.001f, 0.01f, 1.0f, 0.01f };
    engine->prepare(48000, baseline);
    engine->noteOn(1, 60, 1.0f, baseline);
    Sample left[128] {}, right[128] {};
    const auto check = [&](const r6::Settings& settings)
    {
        engine->update(settings);
        engine->render(left, right, 0, 128);
        engine->applyOutputSafetyGuard(left, right, 128);
        for (int i = 0; i < 128; ++i)
        {
            assert(std::isfinite(left[i]) && std::abs(left[i]) <= 2);
            assert(std::isfinite(right[i]) && std::abs(right[i]) <= 2);
        }
    };
    for (int extreme = 0; extreme < 2; ++extreme)
    {
        for (int i = 0; i < r6::oscillatorCount; ++i)
        {
            const auto osc = [&](auto change) { auto s = baseline; change(s.oscillators[static_cast<size_t>(i)]); check(s); };
            osc([&](auto& o) { o.waveform = extreme ? 5 : 0; });
            osc([&](auto& o) { o.level = static_cast<float>(extreme); });
            osc([&](auto& o) { o.pan = extreme ? 1 : -1; });
            osc([&](auto& o) { o.octave = extreme ? 4 : -4; });
            osc([&](auto& o) { o.semitone = extreme ? 12 : -12; });
            osc([&](auto& o) { o.fine = extreme ? 100 : -100; });
            osc([&](auto& o) { o.cutoff = extreme ? 20000 : 20; });
            osc([&](auto& o) { o.resonance = extreme ? 0.8f : 0; });
            osc([&](auto& o) { o.driveDb = extreme ? 24 : 0; });
            osc([&](auto& o) { o.keyTrack = static_cast<float>(extreme); });
            osc([&](auto& o) { o.filterMode = extreme; });
            osc([&](auto& o) { o.mixerLevel = static_cast<float>(extreme); });
            osc([&](auto& o) { o.mute = extreme != 0; });
            osc([&](auto& o) { o.solo = extreme != 0; });
        }
        for (int i = 0; i < 4; ++i)
        {
            const auto env = [&](auto change) { auto s = baseline; auto& e = i == 0 ? s.envelope : s.auxiliaryEnvelopes[static_cast<size_t>(i - 1)]; change(e); check(s); };
            env([&](auto& e) { e.attack = extreme ? 10.0f : 0.001f; });
            env([&](auto& e) { e.decay = extreme ? 10.0f : 0.001f; });
            env([&](auto& e) { e.sustain = static_cast<float>(extreme); });
            env([&](auto& e) { e.release = extreme ? 10.0f : 0.001f; });
            auto s = baseline; s.envelopeHold[static_cast<size_t>(i)] = extreme ? 10.0f : 0.0f; check(s);
            s = baseline; s.envelopeModes[static_cast<size_t>(i)] = extreme ? 2 : 0; check(s);
        }
        for (int i = 0; i < r6::lfoCount; ++i)
        {
            const auto lfo = [&](auto change) { auto s = baseline; change(s.lfos[static_cast<size_t>(i)]); check(s); };
            lfo([&](auto& l) { l.rate = extreme ? 20.0f : 0.01f; });
            lfo([&](auto& l) { l.delay = extreme ? 10.0f : 0.0f; });
            lfo([&](auto& l) { l.shape = extreme ? 3 : 0; });
            lfo([&](auto& l) { l.sync = extreme != 0; });
        }
        for (int i = 0; i < r6::macroCount; ++i) { auto s = baseline; s.macros[static_cast<size_t>(i)] = static_cast<float>(extreme); check(s); }
        for (int i = 0; i < r6::routeCount; ++i)
        {
            auto s = baseline; s.activeRoutes = r6::routeCount;
            auto& route = s.routes[static_cast<size_t>(i)];
            route = { extreme ? 19 : 0, 1, 1 }; check(s);
            route = { 1, extreme ? 33 : 0, 1 }; check(s);
            route = { 1, 1, extreme ? 1.0f : -1.0f }; check(s);
        }
        const auto global = [&](auto change) { auto s = baseline; change(s); check(s); };
        global([&](auto& s) { s.activeRoutes = extreme ? r6::routeCount : 1; });
        global([&](auto& s) { s.masterDb = extreme ? 6 : -60; });
        global([&](auto& s) { s.polyphony = extreme ? 16 : 1; });
        global([&](auto& s) { s.transpose = extreme ? 24 : -24; });
        global([&](auto& s) { s.pitchBendRange = extreme ? 24 : 0; });
        global([&](auto& s) { s.voiceMode = extreme ? 2 : 0; });
        global([&](auto& s) { s.glide = extreme ? 5.0f : 0.0f; });
        global([&](auto& s) { s.glideMode = extreme; });
        global([&](auto& s) { s.unison = extreme ? r6::maxUnison : 1; });
        global([&](auto& s) { s.detune = extreme ? 50 : 0; });
        global([&](auto& s) { s.spread = static_cast<float>(extreme); });
    }
}
// Every stock preset value must name a real parameter ID (mirroring the
// layout scheme in PluginProcessor::makeLayout) within its range, with no
// duplicate IDs in a preset. Ranges are keyed by the suffix after the last
// '_'; underscore-less IDs (envmode, voicemode, ...) use the whole ID.
void testStockPresets()
{
    const auto& presets = r6::stockPresets();
    assert(presets.size() == 10);
    assert(presets.front().values.empty()); // 01 - Init Ridge 6 = factory defaults

    std::vector<std::string> known;
    for (int osc = 1; osc <= 6; ++osc)
        for (const char* suffix : { "waveform", "level", "pan", "octave", "semitone", "fine",
                                    "cutoff", "resonance", "drive", "keytrack", "filtermode",
                                    "filterbypass", "mixer", "mute", "solo" })
            known.push_back("osc" + std::to_string(osc) + "_" + suffix);
    known.insert(known.end(), { "attack", "decay", "sustain", "release", "hold", "envmode",
                                "master", "polyphony", "transpose", "bendrange", "voicemode",
                                "glide", "glidemode", "unison", "detune", "spread" });
    for (int env = 2; env <= 4; ++env)
        for (const char* suffix : { "attack", "decay", "sustain", "release", "hold", "mode" })
            known.push_back("env" + std::to_string(env) + "_" + suffix);
    for (int lfo = 1; lfo <= 2; ++lfo)
        for (const char* suffix : { "rate", "delay", "shape", "sync" })
            known.push_back("lfo" + std::to_string(lfo) + "_" + suffix);
    known.push_back("modrows");
    for (int mod = 1; mod <= 8; ++mod)
        for (const char* suffix : { "source", "destination", "amount" })
            known.push_back("mod" + std::to_string(mod) + "_" + suffix);
    for (int macro = 1; macro <= 4; ++macro)
        known.push_back("macro" + std::to_string(macro));

    struct Range { const char* suffix; float lo, hi; };
    static constexpr Range ranges[] {
        { "waveform", 0, 5 }, { "level", 0, 100 }, { "pan", -100, 100 }, { "octave", -4, 4 },
        { "semitone", -12, 12 }, { "fine", -100, 100 }, { "cutoff", 20, 20000 },
        { "resonance", 0, 100 }, { "drive", 0, 24 }, { "keytrack", 0, 100 },
        { "filtermode", 0, 1 }, { "filterbypass", 0, 1 }, { "mixer", 0, 100 }, { "mute", 0, 1 },
        { "solo", 0, 1 }, { "attack", 1, 10000 }, { "decay", 1, 10000 }, { "sustain", 0, 100 },
        { "release", 1, 10000 }, { "hold", 0, 10000 }, { "mode", 0, 2 }, { "envmode", 0, 2 },
        { "rate", 0.01f, 20 }, { "delay", 0, 10000 }, { "shape", 0, 3 }, { "sync", 0, 1 },
        { "source", 0, 19 }, { "destination", 0, 33 }, { "amount", -100, 100 },
        { "voicemode", 0, 2 }, { "glidemode", 0, 1 }, { "glide", 0, 5000 },
        { "polyphony", 1, 16 }, { "unison", 1, 8 }, { "detune", 0, 50 }, { "spread", 0, 100 },
        { "master", -60, 6 }, { "transpose", -24, 24 }, { "bendrange", 0, 24 }
    };
    const auto rangeFor = [&](const std::string& id) -> const Range*
    {
        const auto pos = id.rfind('_');
        const auto suffix = pos == std::string::npos ? id : id.substr(pos + 1);
        for (const auto& range : ranges)
            if (suffix == range.suffix) return &range;
        return nullptr;
    };

    for (size_t i = 0; i < presets.size(); ++i)
    {
        for (size_t j = i + 1; j < presets.size(); ++j)
            assert(std::string(presets[i].name) != presets[j].name);
        std::vector<const char*> seen;
        for (const auto& [id, value] : presets[i].values)
        {
            assert(std::find(known.begin(), known.end(), id) != known.end());
            assert(std::find(seen.begin(), seen.end(), id) == seen.end());
            seen.push_back(id);
            const auto* range = rangeFor(id);
            assert(range != nullptr && value >= range->lo && value <= range->hi);
        }
    }
}
int main()
{
    testStockPresets();
    testAllSettings<float>();
    testAllSettings<double>();
    testEngine<float>();
    testEngine<double>();
    std::cout << "R6 engine tests passed (float and double)\n";
}
