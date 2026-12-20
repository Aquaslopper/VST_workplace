// ASan+UBSan safety and effect-control smoke tests for J8X.
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <limits>
#include <string>
#include <vector>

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
std::vector<float> renderControlProbe(const std::string& id, float normalized)
{
    PluginProcessor p;
    setFloat(p, "vcf_cutoff", 1200.0f);
    setFloat(p, "vco_lfo_mod", 0.35f);
    setFloat(p, "vco_env_mod", 0.3f);
    setFloat(p, "vcf_env_mod", 0.3f);
    setFloat(p, "vcf_lfo_mod", 0.2f);
    setFloat(p, "mod_vco", 0.2f);
    setFloat(p, "mod_vcf", 0.2f);
    setFloat(p, "env1_a", 0.03f); setFloat(p, "env1_d", 0.08f);
    setFloat(p, "env1_s", 0.4f); setFloat(p, "env1_r", 0.12f);
    setFloat(p, "env2_a", 0.03f); setFloat(p, "env2_d", 0.08f);
    setFloat(p, "env2_s", 0.5f); setFloat(p, "env2_r", 0.12f);
    setChoice(p, "vco1_wave", 2);
    setChoice(p, "vco2_wave", 2);
    setFloat(p, "vco2_fine", 17.0f);
    setChoice(p, "chorus", 0);
    if (id == "vco2_sub") setBool(p, "vco2_low", true);
    if (id == "pwm_mode") setFloat(p, "pwm", 0.8f);
    if (id == "vcf_env_sel") setFloat(p, "env2_s", 0.9f);
    if (id == "env1_key" || id == "env2_key") { setFloat(p, "env1_a", 0.3f); setFloat(p, "env2_a", 0.3f); }
    if (id.rfind("arp_", 0) == 0) setBool(p, "arp_on", true);
    if (id == "porta_time" || id == "porta_on")
    {
        setBool(p, "porta_on", true);
        setFloat(p, "porta_time", 0.4f);
        setChoice(p, "assigner", 0);
    }
    if (id.rfind("effect_", 0) == 0) { setChoice(p, "effect_type", 2); setFloat(p, "effect_depth", 0.7f); }
    if (id.rfind("delay_", 0) == 0) { setFloat(p, "delay_time", 0.08f); setFloat(p, "delay_level", 0.7f); }
    if (id.rfind("reverb_", 0) == 0) { setFloat(p, "reverb_time", 1.0f); setFloat(p, "reverb_level", 0.7f); }
    auto* param = findParam(p, id.c_str());
    check(param != nullptr, "audited parameter exists");
    if (param) param->setValueNotifyingHost(normalized);
    p.setRateAndBufferSizeDetails(44100.0, 256);
    p.prepareToPlay(44100.0, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, 100), 0);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 12000), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 72, static_cast<juce::uint8>(110)), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 79, static_cast<juce::uint8>(100)), 128);
    std::vector<float> output;
    output.reserve(256 * 150);
    for (int block = 0; block < 150; ++block)
    {
        if (block == (id.rfind("arp_", 0) == 0 ? 130 : 80))
        {
            midi.addEvent(juce::MidiMessage::noteOff(1, 72), 0);
            midi.addEvent(juce::MidiMessage::noteOff(1, 79), 0);
        }
        juce::AudioBuffer<float> audio(2, 256);
        p.processBlock(audio, midi);
        midi.clear();
        for (int i = 0; i < 256; ++i) output.push_back(audio.getSample(0, i));
    }
    return output;
}

std::vector<float> renderRoutingProbe(int oscillator, int destination, float depth)
{
    PluginProcessor p;
    setFloat(p, "vco1_level", oscillator == 1 ? 1.0f : 0.0f);
    setFloat(p, "vco2_level", oscillator == 2 ? 1.0f : 0.0f);
    setFloat(p, "vco_lfo_mod", depth);
    setChoice(p, "vco_mod_sw", destination);
    setChoice(p, "chorus", 0);
    p.setRateAndBufferSizeDetails(44100.0, 256);
    p.prepareToPlay(44100.0, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    std::vector<float> output;
    for (int block = 0; block < 30; ++block)
    {
        juce::AudioBuffer<float> audio(2, 256);
        p.processBlock(audio, midi);
        midi.clear();
        for (int i = 0; i < 256; ++i) output.push_back(audio.getSample(0, i));
    }
    return output;
}

double difference(const std::vector<float>& a, const std::vector<float>& b)
{
    double sum = 0.0;
    for (size_t i = 0; i < a.size(); ++i) sum += std::abs(a[i] - b[i]);
    return sum;
}

std::vector<float> renderEffectProbe(int type, float depth, float tone, float reverb)
{
    PluginProcessor p;
    setChoice(p, "chorus", 0);
    setChoice(p, "effect_type", type);
    setFloat(p, "effect_depth", depth);
    setFloat(p, "effect_tone", tone);
    setFloat(p, "reverb_level", reverb);
    p.setRateAndBufferSizeDetails(44100.0, 256);
    p.prepareToPlay(44100.0, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    std::vector<float> result;
    for (int block = 0; block < 100; ++block)
    {
        juce::AudioBuffer<float> audio(2, 256);
        p.processBlock(audio, midi);
        midi.clear();
        for (int i = 0; i < 256; ++i) result.push_back(audio.getSample(0, i));
    }
    return result;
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

    // Resonance safety probe across cutoff and both filter slopes at normal master gain.
    for (double sampleRate : {44100.0, 96000.0})
    for (int slope = 0; slope < 2; ++slope)
        for (float cutoff : {100.0f, 440.0f, 1000.0f, 4000.0f, 10000.0f})
            for (float resonance : {0.5f, 6.0f, 12.0f})
            {
                PluginProcessor probe;
                setChoice(probe, "vcf_slope", slope);
                setFloat(probe, "vcf_cutoff", cutoff);
                setFloat(probe, "vcf_reso", resonance);
                probe.setRateAndBufferSizeDetails(sampleRate, 256);
                probe.prepareToPlay(sampleRate, 256);
                juce::MidiBuffer notes;
                for (int note : {48, 52, 55, 60, 64, 67, 72, 76})
                    notes.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(127)), 0);
                double maxPeak = 0.0, sumSquares = 0.0;
                for (int block = 0; block < 80; ++block)
                {
                    juce::AudioBuffer<double> samples(2, 256);
                    probe.processBlock(samples, notes);
                    notes.clear();
                    for (int i = 0; i < 256; ++i)
                    {
                        const double x = samples.getSample(0, i);
                        check(std::isfinite(x), "resonance sweep finite");
                        maxPeak = std::max(maxPeak, std::abs(x));
                        sumSquares += x * x;
                    }
                }
                check(maxPeak < 0.9, "resonance sweep stays below full scale at default master level");
                check(sumSquares > 1.0e-8, "resonance sweep produces an audible signal");
            }

    // Rapid host automation and slope changes must not revive stale states or
    // generate spikes; also exercise the float processing path.
    for (double sampleRate : {44100.0, 96000.0})
    {
        PluginProcessor sweep;
        sweep.setRateAndBufferSizeDetails(sampleRate, 256);
        sweep.prepareToPlay(sampleRate, 256);
        juce::MidiBuffer notes;
        for (int note : {48, 52, 55, 60, 64, 67, 72, 76})
            notes.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(127)), 0);
        double maxPeak = 0.0;
        for (int block = 0; block < 400; ++block)
        {
            setFloat(sweep, "vcf_cutoff", 20.0f * std::pow(1000.0f, static_cast<float>(block % 100) / 99.0f));
            setFloat(sweep, "vcf_reso", (block % 40 < 20) ? 12.0f : 0.5f);
            setChoice(sweep, "vcf_slope", (block / 10) % 2);
            juce::AudioBuffer<float> samples(2, 256);
            sweep.processBlock(samples, notes);
            notes.clear();
            for (int i = 0; i < 256; ++i)
            {
                const float x = samples.getSample(0, i);
                check(std::isfinite(x), "automated resonance sweep stays finite");
                maxPeak = std::max(maxPeak, static_cast<double>(std::abs(x)));
            }
        }
        check(maxPeak < 0.9, "automated resonance and slope changes stay below full scale at default master level");
    }

    // Compare deterministic renders with each control at two settings under
    // a patch that enables its dependent modulation/effect path.
    const char* controlIds[] = {
        "vco_lfo_mod", "vco_env_mod", "vco_mod_sw", "pwm", "pwm_mode",
        "vco1_wave", "vco1_range", "cross_mod", "vco1_level", "vco2_level", "hpf_cutoff",
        "vco2_wave", "vco2_range", "vco2_low", "vco2_sub", "vco2_fine", "vco2_sync",
        "vcf_cutoff", "vcf_reso", "vcf_slope", "vcf_env_mod", "vcf_env_sel", "vcf_lfo_mod", "vcf_key",
        "vca_level", "vca_lfo", "env1_a", "env1_d", "env1_s", "env1_r", "env1_key", "env1_pol",
        "env2_a", "env2_d", "env2_s", "env2_r", "env2_key", "lfo_wave", "lfo_rate", "env2_lfo_delay",
        "chorus", "porta_time", "porta_on", "arp_on", "arp_rate", "arp_range", "arp_mode", "assigner",
        "tune", "volume", "bend_pitch", "bend_filter", "mod_rise", "mod_vco", "mod_vcf",
        "effect_type", "effect_tone", "effect_depth", "delay_type", "delay_time", "delay_level",
        "reverb_type", "reverb_time", "reverb_level"
    };
    for (const char* id : controlIds)
    {
        const auto a = renderControlProbe(id, 0.0f);
        const auto b = renderControlProbe(id, 0.7f);
        double difference = 0.0;
        for (size_t i = 0; i < a.size(); ++i) difference += std::abs(a[i] - b[i]);
        if (!(difference > 1.0e-4)) { ++failures; std::printf("[FAIL] no output change for %s (difference %.9g)\n", id, difference); }
    }

    // Modulation destination must not mute either oscillator, and must only
    // pitch-modulate the selected oscillator.
    for (int oscillator : {1, 2})
    {
        const auto dryOne = renderRoutingProbe(oscillator, 0, 0.0f);
        const auto dryTwo = renderRoutingProbe(oscillator, 2, 0.0f);
        check(difference(dryOne, dryTwo) < 1.0e-6, "modulation routing does not gate oscillator audio");
        const auto selected = renderRoutingProbe(oscillator, oscillator == 1 ? 0 : 2, 0.6f);
        const auto other = renderRoutingProbe(oscillator, oscillator == 1 ? 2 : 0, 0.6f);
        check(difference(selected, other) > 0.1, "modulation routing affects the selected oscillator");
        check(difference(dryOne, other) < 1.0e-6, "unselected oscillator remains unmodulated");
    }

    // Every continuous range should be finite, monotonic, and reversible.
    for (const char* id : controlIds)
    {
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(findParam(proc, id));
        if (!parameter) continue;
        float previous = parameter->convertFrom0to1(0.0f);
        for (int step = 1; step <= 20; ++step)
        {
            const float normalized = static_cast<float>(step) / 20.0f;
            const float value = parameter->convertFrom0to1(normalized);
            check(std::isfinite(value) && value >= previous, "continuous parameter range is finite and monotonic");
            previous = value;
        }
    }
    for (const char* id : {"vcf_cutoff", "hpf_cutoff", "env1_a", "env2_a", "lfo_rate", "delay_time", "reverb_time"})
    {
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(findParam(proc, id));
        check(parameter && parameter->convertFrom0to1(0.5f) <
              (parameter->convertFrom0to1(0.0f) + parameter->convertFrom0to1(1.0f)) * 0.5f,
              "frequency and time controls have a fine low-end taper");
    }

    check(difference(renderEffectProbe(0, 0.0f, 0.5f, 0.0f),
                     renderEffectProbe(6, 0.0f, 0.5f, 0.0f)) < 1.0e-6,
          "phaser at zero depth is dry");
    check(difference(renderEffectProbe(0, 0.0f, 0.0f, 0.8f),
                     renderEffectProbe(0, 0.0f, 1.0f, 0.8f)) < 1.0e-6,
          "effect tone does not change reverb when effect is off");

    // A bend event in the middle of a host block takes effect at that sample.
    {
        PluginProcessor plain, bent;
        plain.setRateAndBufferSizeDetails(44100.0, 512);
        bent.setRateAndBufferSizeDetails(44100.0, 512);
        plain.prepareToPlay(44100.0, 512);
        bent.prepareToPlay(44100.0, 512);
        juce::MidiBuffer a, b;
        a.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
        b.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
        b.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 128);
        juce::AudioBuffer<float> outA(2, 512), outB(2, 512);
        plain.processBlock(outA, a);
        bent.processBlock(outB, b);
        double before = 0.0, after = 0.0;
        for (int i = 0; i < 512; ++i)
        {
            const double d = std::abs(outA.getSample(0, i) - outB.getSample(0, i));
            (i < 128 ? before : after) += d;
        }
        check(before < 1.0e-6 && after > 1.0e-3, "pitch bend is sample-accurate inside a block");
    }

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

    std::printf("J8X safety/effects tests: %s (%d failures)\n",
                failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
