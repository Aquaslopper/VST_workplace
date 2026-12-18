#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <cstring>

int main()
{
    PluginProcessor processor;
    processor.setRateAndBufferSizeDetails(44100.0, 256);
    processor.prepareToPlay(44100.0, 256);

    auto set = [&processor](const char* wanted, float value)
    {
        for (auto* parameter : processor.getParameters())
            if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                if (std::strcmp(withID->paramID.toRawUTF8(), wanted) == 0)
                {
                    parameter->setValueNotifyingHost(value);
                    return true;
                }
        std::printf("missing parameter: %s\n", wanted);
        return false;
    };

    if (!set("mix", 0.0f))
        return 1;

    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    for (int block = 0; block < 6; ++block)
    {
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            buffer.setSample(0, i, 0.2f * std::sin(float(block * 256 + i) * 0.07f));
            buffer.setSample(1, i, 0.15f * std::cos(float(block * 256 + i) * 0.05f));
        }
        const auto originalLeft = buffer.getSample(0, 40);
        const auto originalRight = buffer.getSample(1, 40);
        processor.processBlock(buffer, midi);
        if (block > 0 && (std::abs(buffer.getSample(0, 40) - originalLeft) > 1.0e-5f
            || std::abs(buffer.getSample(1, 40) - originalRight) > 1.0e-5f))
        {
            std::puts("zero mix is not a clean dry path");
            return 2;
        }
    }

    if (!set("mix", 1.0f))
        return 3;
    buffer.clear();
    buffer.setSample(0, 0, 0.5f);
    buffer.setSample(1, 0, 0.5f);
    processor.processBlock(buffer, midi);

    double wetEnergy = 0.0;
    for (int block = 0; block < 48; ++block)
    {
        buffer.clear();
        processor.processBlock(buffer, midi);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            for (int channel = 0; channel < 2; ++channel)
            {
                const auto value = buffer.getSample(channel, i);
                if (!std::isfinite(value) || std::abs(value) > 2.0f)
                {
                    std::puts("wet output was non-finite or exceeded the safety ceiling");
                    return 4;
                }
                wetEnergy += std::abs(value);
            }
        }
    }
    if (wetEnergy < 0.01)
    {
        std::puts("impulse produced no reverb tail");
        return 5;
    }

    juce::AudioBuffer<double> doubleBuffer(2, 256);
    for (int i = 0; i < doubleBuffer.getNumSamples(); ++i)
    {
        doubleBuffer.setSample(0, i, 0.1 * std::sin(i * 0.03));
        doubleBuffer.setSample(1, i, 0.1 * std::cos(i * 0.02));
    }
    processor.processBlock(doubleBuffer, midi);
    for (int i = 0; i < doubleBuffer.getNumSamples(); ++i)
        if (!std::isfinite(doubleBuffer.getSample(0, i)) || !std::isfinite(doubleBuffer.getSample(1, i)))
            return 6;

    std::puts("OddBloom headless test passed (dry path, audible tail, bounded float/double output).");
    return 0;
}
