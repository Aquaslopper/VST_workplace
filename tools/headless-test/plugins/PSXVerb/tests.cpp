#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

int main()
{
    PluginProcessor proc;
    proc.setRateAndBufferSizeDetails(44100.0, 256);
    proc.prepareToPlay(44100.0, 256);

    auto set = [&proc](const char* wanted, float value)
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                if (std::strcmp(id->paramID.toRawUTF8(), wanted) == 0)
                {
                    p->setValueNotifyingHost(value);
                    return true;
                }
        std::printf("missing parameter: %s\n", wanted);
        return false;
    };

    if (!set("dry_level", 1.0f) || !set("wet_level", 0.0f) ||
        !set("out_gain", 0.75f) || !set("mono_tv", 0.0f))
        return 1;

    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    double error = 0.0;
    for (int block = 0; block < 8; ++block)
    {
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float left = 0.25f * std::sin(float(block * 256 + i) * 0.031f);
            const float right = 0.2f * std::cos(float(block * 256 + i) * 0.023f);
            buffer.setSample(0, i, left);
            buffer.setSample(1, i, right);
        }
        // Output gain at normalized midpoint is 0 dB for this parameter's range.
        proc.processBlock(buffer, midi);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            if (!std::isfinite(buffer.getSample(0, i)) || !std::isfinite(buffer.getSample(1, i)))
                return 2;
        }
        if (block == 7)
        {
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float left = 0.25f * std::sin(float(block * 256 + i) * 0.031f);
                const float right = 0.2f * std::cos(float(block * 256 + i) * 0.023f);
                error += std::abs(buffer.getSample(0, i) - left);
                error += std::abs(buffer.getSample(1, i) - right);
            }
        }
    }

    if (error > 0.02)
    {
        std::printf("dry-only path differs from clean input: error=%f\n", error);
        return 3;
    }

    if (!set("mono_tv", 1.0f)) return 4;
    for (int block = 0; block < 128; ++block)
    {
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            buffer.setSample(0, i, 0.2f);
            buffer.setSample(1, i, 0.4f);
        }
        proc.processBlock(buffer, midi);
    }
    for (int i = 0; i < buffer.getNumSamples(); ++i)
        if (std::abs(buffer.getSample(0, i) - 0.3f) > 1.0e-4f ||
            std::abs(buffer.getSample(1, i) - 0.3f) > 1.0e-4f)
        {
            std::printf("mono-at-100 should produce equal stereo channels: L=%f R=%f\n",
                        buffer.getSample(0, i), buffer.getSample(1, i));
            return 5;
        }
    std::printf("PSXVerb headless routing smoke test passed (clean dry, finite output, mono blend).\n");
    return 0;
}
