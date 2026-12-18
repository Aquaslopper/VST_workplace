// Headless smoke test for the HeroSynth plugin.
//
// Verifies the things the sanitizers + silence detector can catch without a
// GUI: note-on produces finite, non-silent audio; extreme parameter sweeps
// (cutoff/reso/feedback/drive) never blow up; note-off decays to silence;
// state save/load round-trips. Mirrors the harness phases used by the other
// per-plugin suites.

#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
juce::AudioProcessorParameter* findParam(PluginProcessor& proc, const char* id)
{
    for (auto* p : proc.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (std::strcmp(withId->paramID.toRawUTF8(), id) == 0)
                return p;
    return nullptr;
}

bool setParam(PluginProcessor& proc, const char* id, float normalized)
{
    auto* p = findParam(proc, id);
    if (p == nullptr)
    {
        std::printf("missing parameter: %s\n", id);
        return false;
    }
    p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, normalized));
    return true;
}

double runBlocks(PluginProcessor& proc, juce::MidiBuffer& midi, int blocks, int blockSize,
                 double* peak = nullptr)
{
    juce::AudioBuffer<float> buffer(2, blockSize);
    double sumSq = 0.0;
    double maxAbs = 0.0;
    long samples = 0;

    for (int b = 0; b < blocks; ++b)
    {
        buffer.clear();
        proc.processBlock(buffer, midi);
        midi.clear(); // events are consumed on the first block
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            const auto* data = buffer.getReadPointer(ch);
            for (int i = 0; i < blockSize; ++i)
            {
                const double v = data[i];
                if (!std::isfinite(v))
                {
                    std::printf("non-finite output at block %d sample %d\n", b, i);
                    return -1.0;
                }
                sumSq += v * v;
                maxAbs = juce::jmax(maxAbs, std::abs(v));
                ++samples;
            }
        }
    }
    if (peak != nullptr)
        *peak = maxAbs;
    return samples > 0 ? std::sqrt(sumSq / static_cast<double>(samples)) : 0.0;
}
} // namespace

int main()
{
    PluginProcessor proc;
    proc.setRateAndBufferSizeDetails(44100.0, 256);
    proc.prepareToPlay(44100.0, 256);

    // 1. Note on at defaults must produce finite, audible output.
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        double peak = 0.0;
        const double rms = runBlocks(proc, midi, 8, 256, &peak);
        if (rms < 0.001)
        {
            std::printf("note-on produced silence (rms=%f)\n", rms);
            return 1;
        }
        if (peak > 2.0)
        {
            std::printf("output exceeded safety clamp: peak=%f\n", peak);
            return 2;
        }
    }

    // 2. Hostile parameter sweep while a note is held: must stay finite and clamped.
    {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 48, 1.0f), 0);
        const char* extremes[][2] = {
            { "flt_cutoff", "0" },   { "flt_cutoff", "1" },   { "flt_reso", "1" },
            { "mix_fb", "1" },       { "ring_drive", "1" },   { "flt_amt", "1" },
            { "flt_env1", "1" },     { "flt_fmdepth", "1" },  { "o1_xmod", "1" },
            { "o1_sync", "1" },      { "mix_o1", "1" },       { "mix_noise", "1" },
            { "lfo1_ampmod", "1" },  { "om_vibrato", "1" },   { "om_pwm", "1" },
        };
        double peak = 0.0;
        for (auto& e : extremes)
        {
            if (!setParam(proc, e[0], std::strtof(e[1], nullptr)))
                return 3;
            const double rms = runBlocks(proc, midi, 4, 256, &peak);
            if (rms < 0.0)
                return 4;
            if (peak > 2.0)
            {
                std::printf("sweep %s=%s exceeded clamp: peak=%f\n", e[0], e[1], peak);
                return 5;
            }
        }
    }

    // 3. Note offs decay to (near) silence (measure only the tail window).
    {
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOff(1, 48), 0);
        off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        runBlocks(proc, off, 4, 256);
        juce::MidiBuffer empty;
        runBlocks(proc, empty, 120, 256);          // let the release finish (~1.1 s)
        const double tail = runBlocks(proc, empty, 40, 256); // must be silent
        if (tail > 1.0e-5)
        {
            std::printf("release did not decay to silence (tail rms=%f)\n", tail);
            return 6;
        }
    }

    // 4. State round-trip keeps processing finite.
    {
        juce::MemoryBlock state;
        proc.getStateInformation(state);
        PluginProcessor fresh;
        fresh.setRateAndBufferSizeDetails(44100.0, 256);
        fresh.prepareToPlay(44100.0, 256);
        fresh.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 72, 0.5f), 0);
        const double rms = runBlocks(fresh, midi, 4, 256);
        if (rms < 0.0)
            return 7;
    }

    // 5. Block-size churn.
    {
        proc.prepareToPlay(48000.0, 64);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 55, 0.7f), 0);
        const double rms = runBlocks(proc, midi, 32, 64);
        if (rms < 0.0)
            return 8;
        proc.prepareToPlay(44100.0, 256);
    }

    std::printf("HeroSynth headless smoke test passed (audible, finite, clamped, release decays, state round-trips).\n");
    return 0;
}
