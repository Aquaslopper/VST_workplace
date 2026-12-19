// ASan+UBSan safety and effect-control smoke tests for Jupiter8.
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>

namespace
{
int failures = 0;

void check(bool ok, const char* message)
{
    if (!ok)
    {
        ++failures;
        std::printf("[FAIL] %s\n", message);
    }
}

juce::AudioProcessorParameter* findParam(PluginProcessor& proc, const char* id)
{
    for (auto* p : proc.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id) return p;
    return nullptr;
}

void setChoice(PluginProcessor& proc, const char* id, int index)
{
    auto* p = dynamic_cast<juce::AudioParameterChoice*>(findParam(proc, id));
    check(p != nullptr, "choice parameter exists");
    if (p != nullptr)
        p->setValueNotifyingHost(static_cast<float>(index) / static_cast<float>(p->choices.size() - 1));
}

void setFloat(PluginProcessor& proc, const char* id, float actual)
{
    auto* p = dynamic_cast<juce::AudioParameterFloat*>(findParam(proc, id));
    check(p != nullptr, "float parameter exists");
    if (p != nullptr)
        p->setValueNotifyingHost(p->convertTo0to1(actual));
}

bool render(PluginProcessor& proc, juce::MidiBuffer& midi, int samples, double& peak)
{
    juce::AudioBuffer<double> buffer(2, samples);
    buffer.clear();
    proc.processBlock(buffer, midi);
    bool finite = true;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < samples; ++i)
        {
            const double v = buffer.getSample(ch, i);
            finite = finite && std::isfinite(v);
            peak = std::max(peak, std::abs(v));
        }
    return finite;
}

double renderEnergy(PluginProcessor& proc, int fx, float depth, float delayWet, float reverbWet)
{
    setChoice(proc, "effect_type", fx);
    setChoice(proc, "delay_type", 0);
    setChoice(proc, "reverb_type", 0);
    setFloat(proc, "effect_depth", depth);
    setFloat(proc, "delay_time", 0.25f);
    setFloat(proc, "delay_level", delayWet);
    setFloat(proc, "reverb_time", 2.0f);
    setFloat(proc, "reverb_level", reverbWet);
    proc.reset();
    juce::MidiBuffer note;
    note.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    double energy = 0.0;
    for (int block = 0; block < 110; ++block)
    {
        juce::AudioBuffer<double> buffer(2, 512);
        buffer.clear();
        proc.processBlock(buffer, note);
        note.clear();
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
            {
                const double sample = buffer.getSample(ch, i);
                check(std::isfinite(sample), "effect feature probe output finite");
                energy += sample * sample;
            }
    }
    return energy;
}
}

int main()
{
    PluginProcessor proc;
    proc.setRateAndBufferSizeDetails(44100.0, 512);
    proc.prepareToPlay(44100.0, 512);

    // A held MIDI note exercises the full synth, including the new effect chain.
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    double peak = 0.0;
    for (int i = 0; i < 32; ++i)
        check(render(proc, midi, 512, peak), "default synthesis output finite");
    midi.clear();
    check(peak > 1.0e-5, "default synth produces signal");
    check(peak <= 2.0, "default synth remains inside output safety limit");

    // Exercise every EFX, delay and reverb selector at high wet settings.
    setFloat(proc, "effect_tone", 0.8f);
    setFloat(proc, "effect_depth", 1.0f);
    setFloat(proc, "delay_time", 1.75f);
    setFloat(proc, "delay_level", 1.0f);
    setFloat(proc, "reverb_time", 8.0f);
    setFloat(proc, "reverb_level", 1.0f);
    for (int fx = 0; fx < 7; ++fx)
    {
        setChoice(proc, "effect_type", fx);
        for (int delay = 0; delay < 6; ++delay)
        {
            setChoice(proc, "delay_type", delay);
            for (int reverb = 0; reverb < 6; ++reverb)
            {
                setChoice(proc, "reverb_type", reverb);
                for (int block = 0; block < 10; ++block)
                    check(render(proc, midi, 512, peak), "effect combinations remain finite");
            }
        }
    }
    check(peak <= 2.0, "all effect combinations remain inside output safety limit");

    const double dryEnergy = renderEnergy(proc, 0, 0.0f, 0.0f, 0.0f);
    const double drivenEnergy = renderEnergy(proc, 1, 1.0f, 0.0f, 0.0f);
    const double delayedEnergy = renderEnergy(proc, 0, 0.0f, 1.0f, 0.0f);
    const double reverberantEnergy = renderEnergy(proc, 0, 0.0f, 0.0f, 1.0f);
    check(std::abs(drivenEnergy - dryEnergy) > 1.0e-8, "effect type/depth changes audible signal");
    check(delayedEnergy > dryEnergy * 1.001, "delay level produces delayed energy");
    check(std::abs(reverberantEnergy - dryEnergy) > 1.0e-5, "reverb level changes output signal");

    // Sample-rate reallocation/reset path is preallocated outside processBlock.
    proc.prepareToPlay(96000.0, 1024);
    peak = 0.0;
    for (int i = 0; i < 64; ++i)
        check(render(proc, midi, 1024, peak), "96 kHz effect output finite");
    check(peak <= 2.0, "96 kHz effect output remains inside output safety limit");

    std::printf("Jupiter8 safety/effects tests: %s (%d failures)\n",
                failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
