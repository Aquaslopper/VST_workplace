// ASan+UBSan safety and effect-control smoke tests for Jupiter8.
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <limits>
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

void setBool(PluginProcessor& proc, const char* id, bool value)
{
    auto* p = dynamic_cast<juce::AudioParameterBool*>(findParam(proc, id));
    check(p != nullptr, "boolean parameter exists");
    if (p != nullptr)
        p->setValueNotifyingHost(value ? 1.0f : 0.0f);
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

double noteEnergy(float velocity)
{
    PluginProcessor proc;
    proc.setRateAndBufferSizeDetails(44100.0, 512);
    proc.prepareToPlay(44100.0, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, velocity), 0);
    double energy = 0.0;
    for (int block = 0; block < 30; ++block)
    {
        juce::AudioBuffer<float> buffer(2, 512);
        proc.processBlock(buffer, midi);
        midi.clear();
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                energy += static_cast<double>(buffer.getSample(ch, i)) * buffer.getSample(ch, i);
    }
    return energy;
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
    PluginProcessor coldProcessor;
    juce::MidiBuffer coldMidi;
    coldMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(90)), 0);
    double coldPeak = 0.0;
    check(render(coldProcessor, coldMidi, 64, coldPeak),
          "processing before prepare remains finite and safely bypasses unallocated buffers");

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
    check(peak <= 1.0, "default patch stays below full scale out of the box");
    check(peak <= 2.0, "default synth remains inside the mandatory safety clamp");
    check(proc.supportsDoublePrecisionProcessing(), "double-precision processing is advertised");
    auto* range = dynamic_cast<juce::AudioParameterChoice*>(findParam(proc, "vco1_range"));
    check(range != nullptr && range->choices.size() == 4 && range->choices[0] == "32'"
          && range->choices[3] == "4'" && range->getIndex() == 2,
          "VCO range selector presents 32, 16, 8, 4 foot settings with 8 foot default");
    check(noteEnergy(0.95f) > noteEnergy(0.2f) * 10.0,
          "MIDI velocity controls voice amplitude");

    // Note-off must release a voice rather than leaving a held note behind.
    proc.reset();
    juce::MidiBuffer releaseMidi;
    releaseMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    double heldEnergy = 0.0;
    for (int block = 0; block < 30; ++block)
    {
        juce::AudioBuffer<double> buffer(2, 512);
        proc.processBlock(buffer, releaseMidi);
        releaseMidi.clear();
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i) heldEnergy += buffer.getSample(ch, i) * buffer.getSample(ch, i);
    }
    releaseMidi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    double releasedEnergy = 0.0;
    for (int block = 0; block < 180; ++block)
    {
        juce::AudioBuffer<double> buffer(2, 512);
        proc.processBlock(buffer, releaseMidi);
        releaseMidi.clear();
        if (block > 150)
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i) releasedEnergy += buffer.getSample(ch, i) * buffer.getSample(ch, i);
    }
    check(heldEnergy > 1.0e-5, "MIDI note-on produces held energy");
    check(releasedEnergy < heldEnergy * 1.0e-5, "MIDI note-off releases the voice");

    // GUI key events use a bounded lock-free queue and reach the same MIDI voice path.
    proc.reset();
    juce::MidiBuffer keyboardMidi;
    check(proc.enqueueKeyboardNote(60, 0.8f, true), "virtual keyboard accepts note-on");
    peak = 0.0;
    check(render(proc, keyboardMidi, 512, peak), "virtual keyboard output is finite");
    check(peak > 1.0e-6, "virtual keyboard drives the synth voice");
    check(proc.enqueueKeyboardNote(60, 0.0f, false), "virtual keyboard accepts note-off");
    check(render(proc, keyboardMidi, 512, peak), "virtual keyboard note-off is finite");

    proc.reset();
    bool queueFilled = true;
    for (int i = 0; i < 256; ++i)
        queueFilled = proc.enqueueKeyboardNote(60, 0.5f, true) && queueFilled;
    check(queueFilled, "virtual keyboard ring accepts its bounded capacity");
    check(!proc.enqueueKeyboardNote(60, 0.0f, false), "virtual keyboard reports queue overflow");
    check(render(proc, keyboardMidi, 64, peak), "overflow panic path remains finite");

    // The arpeggiator consumes MIDI note-on/off and produces a bounded voice.
    proc.prepareToPlay(44100.0, 512);
    proc.reset();
    setBool(proc, "arp_on", true);
    juce::MidiBuffer arpMidi;
    arpMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    peak = 0.0;
    for (int block = 0; block < 20; ++block)
    {
        check(render(proc, arpMidi, 512, peak), "arpeggiator output remains finite");
        arpMidi.clear();
    }
    check(peak > 1.0e-5, "arpeggiator produces notes from held MIDI input");
    arpMidi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int block = 0; block < 32; ++block)
    {
        check(render(proc, arpMidi, 512, peak), "arpeggiator note-off remains finite");
        arpMidi.clear();
    }
    setBool(proc, "arp_on", false);
    check(render(proc, arpMidi, 512, peak), "arpeggiator disable transition remains finite");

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

    // Corrupt host-rate inputs are bounded before any sample-rate allocation.
    proc.prepareToPlay(std::numeric_limits<double>::max(), 64);
    peak = 0.0;
    juce::MidiBuffer hostileMidi;
    hostileMidi.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
    check(render(proc, hostileMidi, 64, peak), "hostile sample-rate input is safely bounded");
    check(peak <= 2.0, "hostile sample-rate input remains inside output safety limit");

    std::printf("Jupiter8 safety/effects tests: %s (%d failures)\n",
                failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
