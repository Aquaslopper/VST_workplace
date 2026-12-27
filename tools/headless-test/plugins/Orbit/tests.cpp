#include "PluginProcessor.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}

juce::AudioProcessorParameterWithID& param(PluginProcessor& p, const char* id)
{
    for (auto* raw : p.getParameters())
        if (auto* item = dynamic_cast<juce::AudioProcessorParameterWithID*>(raw))
            if (item->paramID == id) return *item;
    std::fprintf(stderr, "missing parameter %s\n", id); std::exit(1);
}
void set(PluginProcessor& p, const char* id, float normalized)
{
    param(p, id).setValueNotifyingHost(normalized);
}
void prepare(PluginProcessor& p, int channels, double sr)
{
    auto layout = p.getBusesLayout();
    auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    layout.getChannelSet(true, 0) = set;
    layout.getChannelSet(false, 0) = set;
    require(p.setBusesLayout(layout), "layout accepted");
    p.setRateAndBufferSizeDetails(sr, 64);
    p.prepareToPlay(sr, 64);
}

template<typename T> void testAudio()
{
    juce::MidiBuffer midi;
    for (double sr : { 44100.0, 96000.0 })
    {
        PluginProcessor p;
        set(p, "depth", 0.0f);
        prepare(p, 2, sr);
        juce::AudioBuffer<T> b(2, 1000); // larger than the declared block size
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(ch, i, T(0.4));
        p.processBlock(b, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
                require(b.getSample(ch, i) == T(0.4), "zero depth is transparent");

        set(p, "depth", 1.0f); set(p, "spread", 1.0f); set(p, "rate", 1.0f);
        prepare(p, 2, sr);
        bool moved = false;
        for (int block = 0; block < 50; ++block)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(ch, i, T(0.8));
            p.processBlock(b, midi);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                double l = b.getSample(0, i), r = b.getSample(1, i);
                require(std::isfinite(l) && std::isfinite(r) && l >= 0 && l <= 0.801 && r >= 0 && r <= 0.801, "bounded stereo output");
                require(std::abs(l + r - 0.8) < 1.0e-5, "opposing modulation sums to unity");
                moved |= std::abs(l - r) > 0.1;
            }
        }
        require(moved, "stereo modulation moves");

        set(p, "spread", 0.0f); prepare(p, 2, sr);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(ch, i, T(0.6));
        p.processBlock(b, midi);
        for (int i = 0; i < b.getNumSamples(); ++i)
            require(b.getSample(0, i) == b.getSample(1, i), "zero spread is shared tremolo");

        prepare(p, 1, sr);
        juce::AudioBuffer<T> monoMotion(1, 1000);
        for (int i = 0; i < monoMotion.getNumSamples(); ++i) monoMotion.setSample(0, i, T(0.6));
        p.processBlock(monoMotion, midi);
        require(std::abs(static_cast<double>(monoMotion.getSample(0, 100)) - 0.6) > 0.001,
                "mono tremolo modulates audio");
        juce::AudioBuffer<T> mono(1, 4);
        mono.setSample(0, 0, std::numeric_limits<T>::quiet_NaN());
        mono.setSample(0, 1, std::numeric_limits<T>::infinity());
        mono.setSample(0, 2, T(100));
        mono.setSample(0, 3, T(-100));
        p.processBlock(mono, midi);
        require(mono.getSample(0, 0) == T(0) && mono.getSample(0, 1) == T(0), "nonfinite sanitized");
        require(std::abs(mono.getSample(0, 2)) <= T(2) && std::abs(mono.getSample(0, 3)) <= T(2), "safety clamp");
        juce::AudioBuffer<T> empty(1, 0); p.processBlock(empty, midi);
    }
}
}

int main()
{
    PluginProcessor p;
    require(p.getParameters().size() == 3, "three parameters");
    auto& rate = dynamic_cast<juce::AudioParameterFloat&>(param(p, "rate"));
    require(std::abs(rate.get() - 0.5f) < 0.001f, "rate default");
    require(std::abs(rate.convertFrom0to1(0.5f) - 0.5f) < 0.011f, "rate skew centre");
    require(std::abs(rate.convertFrom0to1(0.0f) - 0.05f) < 0.001f, "rate minimum");
    require(std::abs(rate.convertFrom0to1(1.0f) - 5.0f) < 0.001f, "rate maximum");
    set(p, "rate", 0.8f); set(p, "depth", 0.2f); set(p, "spread", 0.4f);
    juce::MemoryBlock state; p.getStateInformation(state);
    PluginProcessor restored; restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    for (const char* id : { "rate", "depth", "spread" })
        require(std::abs(param(p, id).getValue() - param(restored, id).getValue()) < 0.0001f, "state round-trip");
    // The oscillator and ramps must be independent of host block partitioning.
    PluginProcessor whole, split;
    set(whole, "rate", 0.7f); set(split, "rate", 0.7f);
    set(whole, "depth", 1.0f); set(split, "depth", 1.0f);
    prepare(whole, 2, 48000.0); prepare(split, 2, 48000.0);
    set(whole, "depth", 0.2f); set(split, "depth", 0.2f);
    set(whole, "spread", 0.1f); set(split, "spread", 0.1f);
    juce::AudioBuffer<float> full(2, 4096), part(2, 64);
    juce::MidiBuffer midi;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < full.getNumSamples(); ++i) full.setSample(ch, i, 0.5f);
    whole.processBlock(full, midi);
    for (int offset = 0; offset < 4096; offset += 64)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 64; ++i) part.setSample(ch, i, 0.5f);
        split.processBlock(part, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 64; ++i)
                require(std::abs(full.getSample(ch, offset + i) - part.getSample(ch, i)) < 1.0e-6f,
                        "block partition independence");
    }
    testAudio<float>(); testAudio<double>();
    std::puts("Orbit tests passed");
}
