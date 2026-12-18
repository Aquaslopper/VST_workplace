#include "PluginProcessor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace
{
bool setParameter(PluginProcessor& processor, const char* wanted, float actual)
{
    for (auto* parameter : processor.getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (withId == nullptr || std::strcmp(withId->paramID.toRawUTF8(), wanted) != 0) continue;
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(parameter))
        {
            const int index = juce::jlimit(0, choice->choices.size() - 1, juce::roundToInt(actual));
            parameter->setValueNotifyingHost(choice->getNormalisableRange().convertTo0to1(static_cast<float>(index)));
        }
        else if (auto* value = dynamic_cast<juce::AudioParameterFloat*>(parameter))
            parameter->setValueNotifyingHost(value->getNormalisableRange().convertTo0to1(actual));
        else
            return false;
        return true;
    }
    std::printf("missing parameter: %s\n", wanted);
    return false;
}

bool finiteBlock(const juce::AudioBuffer<float>& buffer)
{
    for (int c = 0; c < buffer.getNumChannels(); ++c)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float x = buffer.getSample(c, i);
            if (!std::isfinite(x) || std::abs(x) > 2.0001f) return false;
        }
    return true;
}
}

int main()
{
    PluginProcessor processor;
    processor.setRateAndBufferSizeDetails(44100.0, 256);
    processor.prepareToPlay(44100.0, 256);
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;

    // Quiet state must stay finite and free of denormal-sized output.
    for (int block = 0; block < 64; ++block)
    {
        buffer.clear();
        processor.processBlock(buffer, midi);
        if (!finiteBlock(buffer)) return 1;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                if (buffer.getSample(c, i) != 0.0f && std::abs(buffer.getSample(c, i)) < 1.0e-20f)
                {
                    std::puts("silence produced a denormal-sized output");
                    return 2;
                }
    }

    // Isolate head 1 and verify a clear delayed impulse.
    if (!setParameter(processor, "mode", 0) || !setParameter(processor, "repeat_rate", 300.0f)
        || !setParameter(processor, "intensity", 0.35f) || !setParameter(processor, "echo_volume", 1.0f)
        || !setParameter(processor, "reverb_volume", 0.0f)) return 3;
    processor.prepareToPlay(44100.0, 256);
    float firstEchoPeak = 0.0f;
    float secondEchoPeak = 0.0f;
    for (int block = 0; block < 110; ++block)
    {
        buffer.clear();
        if (block == 0) { buffer.setSample(0, 0, 1.0f); buffer.setSample(1, 0, 1.0f); }
        processor.processBlock(buffer, midi);
        if (!finiteBlock(buffer)) return 4;
        const int firstSample = block * 256;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const int absoluteSample = firstSample + i;
            const float level = std::abs(buffer.getSample(0, i));
            if (absoluteSample > 12000 && absoluteSample < 14500)
                firstEchoPeak = std::max(firstEchoPeak, level);
            if (absoluteSample > 25000 && absoluteSample < 27500)
                secondEchoPeak = std::max(secondEchoPeak, level);
        }
    }
    if (firstEchoPeak < 0.01f || secondEchoPeak < 0.005f || secondEchoPeak >= firstEchoPeak)
    {
        std::printf("impulse tail did not decay: first=%.4f second=%.4f\n", firstEchoPeak, secondEchoPeak);
        return 5;
    }

    // >100% intensity is intentionally possible, but output stays within the mandated clamp.
    if (!setParameter(processor, "intensity", 1.1f) || !setParameter(processor, "mode", 10)) return 6;
    for (int block = 0; block < 200; ++block)
    {
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            buffer.setSample(0, i, 0.65f);
            buffer.setSample(1, i, -0.65f);
        }
        processor.processBlock(buffer, midi);
        if (!finiteBlock(buffer)) { std::puts("safety clamp failed under high feedback"); return 7; }
    }

    // Rate changes glide via the tape motor rather than jumping the read position.
    if (!setParameter(processor, "intensity", 0.2f) || !setParameter(processor, "mode", 0)
        || !setParameter(processor, "repeat_rate", 900.0f)) return 8;
    processor.prepareToPlay(44100.0, 256);
    double maxStep = 0.0;
    float previous = 0.0f;
    for (int block = 0; block < 150; ++block)
    {
        if (block == 30 && !setParameter(processor, "repeat_rate", 55.0f)) return 9;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const double t = (block * 256 + i) / 44100.0;
            const float input = static_cast<float>(0.12 * std::sin(2.0 * 3.141592653589793 * 330.0 * t));
            buffer.setSample(0, i, input);
            buffer.setSample(1, i, input);
        }
        processor.processBlock(buffer, midi);
        if (!finiteBlock(buffer)) return 10;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float current = buffer.getSample(0, i);
            maxStep = std::max(maxStep, std::abs(static_cast<double>(current - previous)));
            previous = current;
        }
    }
    if (maxStep > 0.25) { std::printf("rate change click/jump detected, max sample step %.4f\n", maxStep); return 11; }

    std::puts("SpaceEcho201 headless tests passed: silence, impulse echo, feedback safety, motor glide.");
    return 0;
}
