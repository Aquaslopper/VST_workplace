#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>

namespace
{
constexpr double kPi = 3.14159265358979323846;

bool setParameter(PluginProcessor& processor, const char* wantedId, float actualValue)
{
    for (auto* parameter : processor.getParameters())
    {
        auto* identified = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        if (identified == nullptr || identified->paramID != wantedId)
            continue;
        if (auto* floating = dynamic_cast<juce::AudioParameterFloat*>(parameter))
            parameter->setValueNotifyingHost(floating->convertTo0to1(actualValue));
        else if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(parameter))
            parameter->setValueNotifyingHost(choice->convertTo0to1(actualValue));
        else
            return false;
        return true;
    }
    return false;
}

struct TestHost
{
    PluginProcessor processor;
    juce::MidiBuffer midi;
    double phase = 0.0;
    double sidePhase = 0.0;
    int failures = 0;

    bool prepare(bool externalSidechain)
    {
        auto layout = processor.getBusesLayout();
        layout.getChannelSet(true, 1) = externalSidechain
            ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
        const bool accepted = processor.setBusesLayout(layout);
        processor.setRateAndBufferSizeDetails(48000.0, 512);
        processor.prepareToPlay(48000.0, 512);
        return accepted;
    }

    double run(float mainAmplitude, float sideAmplitude, int blocks = 90,
               double mainFrequency = 1000.0, double sideFrequency = 1000.0)
    {
        juce::AudioBuffer<float> buffer(4, 512);
        double sumSquares = 0.0;
        int count = 0;
        for (int block = 0; block < blocks; ++block)
        {
            for (int sample = 0; sample < 512; ++sample)
            {
                phase += mainFrequency / 48000.0;
                sidePhase += sideFrequency / 48000.0;
                if (phase >= 1.0) phase -= 1.0;
                if (sidePhase >= 1.0) sidePhase -= 1.0;
                const float main = mainAmplitude * static_cast<float>(std::sin(2.0 * kPi * phase));
                const float side = sideAmplitude * static_cast<float>(std::sin(2.0 * kPi * sidePhase));
                buffer.setSample(0, sample, main);
                buffer.setSample(1, sample, main);
                buffer.setSample(2, sample, side);
                buffer.setSample(3, sample, side);
            }
            processor.processBlock(buffer, midi);
            if (block >= blocks - 10)
                for (int channel = 0; channel < 2; ++channel)
                    for (int sample = 0; sample < 512; ++sample)
                    {
                        const double value = buffer.getSample(channel, sample);
                        if (!std::isfinite(value) || std::abs(value) > 2.000001)
                            ++failures;
                        sumSquares += value * value;
                        ++count;
                    }
        }
        return count > 0 ? std::sqrt(sumSquares / count) : 0.0;
    }

    void check(bool condition, const char* message)
    {
        if (condition)
            std::printf("  [PASS] %s\n", message);
        else
        {
            std::printf("  [FAIL] %s\n", message);
            ++failures;
        }
    }
};
} // namespace

int main()
{
    int failures = 0;
    std::printf("[test] GoodComp compressor + external sidechain\n");

    {
        TestHost host;
        host.check(host.prepare(false), "accepts standard stereo layout without external sidechain");
        setParameter(host.processor, "threshold", -60.0f);
        setParameter(host.processor, "ratio", 1.0f);
        const double rms = host.run(0.2f, 0.0f);
        host.check(std::abs(rms - (0.2 / std::sqrt(2.0))) < 0.002,
                   "1:1 below-knee path stays transparent");
        failures += host.failures;
    }

    {
        TestHost host;
        host.check(host.prepare(false), "prepares internal detector layout");
        setParameter(host.processor, "threshold", -30.0f);
        setParameter(host.processor, "ratio", 8.0f);
        setParameter(host.processor, "attack", 0.1f);
        setParameter(host.processor, "release", 80.0f);
        const double rms = host.run(0.5f, 0.0f);
        host.check(rms < 0.22, "threshold, ratio and attack produce clear gain reduction");
        failures += host.failures;
    }

    {
        TestHost host;
        host.check(host.prepare(true), "accepts an enabled stereo external sidechain bus");
        setParameter(host.processor, "threshold", -30.0f);
        setParameter(host.processor, "ratio", 8.0f);
        setParameter(host.processor, "attack", 0.1f);
        setParameter(host.processor, "release", 80.0f);
        setParameter(host.processor, "sc_blend", 100.0f);
        const double noKey = host.run(0.25f, 0.0f);
        const double keyed = host.run(0.25f, 0.8f);
        host.check(keyed < noKey * 0.55, "external key signal drives compression independently of program audio");
        host.check(host.failures == 0, "sidechain processing remains finite and within the safety ceiling");
        failures += host.failures;
    }

    {
        TestHost withoutFilter;
        TestHost withFilter;
        withoutFilter.prepare(true);
        withFilter.prepare(true);
        for (auto* host : { &withoutFilter, &withFilter })
        {
            setParameter(host->processor, "threshold", -30.0f);
            setParameter(host->processor, "ratio", 8.0f);
            setParameter(host->processor, "attack", 0.1f);
            setParameter(host->processor, "sc_blend", 100.0f);
        }
        setParameter(withoutFilter.processor, "sc_hpf", 0.0f);
        setParameter(withFilter.processor, "sc_hpf", 5.0f);
        const double unfiltered = withoutFilter.run(0.1f, 0.8f, 90, 1000.0, 40.0);
        const double filtered = withFilter.run(0.1f, 0.8f, 90, 1000.0, 40.0);
        withoutFilter.check(filtered > unfiltered * 2.0,
                            "sidechain HPF reduces low-frequency keying without filtering program audio");
        failures += withoutFilter.failures + withFilter.failures;
    }

    {
        TestHost host;
        host.check(host.prepare(false), "prepares output safety test");
        setParameter(host.processor, "threshold", 0.0f);
        setParameter(host.processor, "ratio", 1.0f);
        setParameter(host.processor, "makeup", 24.0f);
        host.run(1.0f, 0.0f, 2);
        host.check(host.failures == 0, "output protection keeps boosted output finite and below +6 dBFS");
        failures += host.failures;
    }

    {
        TestHost host;
        host.check(host.prepare(false), "prepares double-precision path");
        setParameter(host.processor, "threshold", -60.0f);
        setParameter(host.processor, "ratio", 1.0f);
        juce::AudioBuffer<double> buffer(2, 512);
        double sumSquares = 0.0;
        for (int block = 0; block < 4; ++block)
        {
            for (int sample = 0; sample < 512; ++sample)
            {
                const double input = 0.2 * std::sin(2.0 * kPi * 1000.0 * (block * 512 + sample) / 48000.0);
                buffer.setSample(0, sample, input);
                buffer.setSample(1, sample, input);
            }
            host.processor.processBlock(buffer, host.midi);
        }
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < 512; ++sample)
            {
                const double value = buffer.getSample(channel, sample);
                if (!std::isfinite(value)) ++host.failures;
                sumSquares += value * value;
            }
        host.check(host.failures == 0 && sumSquares > 0.0, "double-precision processing produces finite audio");
        failures += host.failures;
    }

    {
        TestHost host;
        host.check(host.prepare(false), "prepares parameter-state test");
        setParameter(host.processor, "threshold", -37.0f);
        juce::MemoryBlock state;
        host.processor.getStateInformation(state);
        PluginProcessor restored;
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        float originalValue = -1.0f;
        float restoredValue = -1.0f;
        for (auto* parameter : host.processor.getParameters())
            if (auto* identified = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
                identified != nullptr && identified->paramID == "threshold")
                originalValue = parameter->getValue();
        for (auto* parameter : restored.getParameters())
            if (auto* identified = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
                identified != nullptr && identified->paramID == "threshold")
                restoredValue = parameter->getValue();
        host.check(originalValue >= 0.0f && std::abs(restoredValue - originalValue) < 1.0e-5f,
                   "parameter state restores the saved threshold");
        failures += host.failures;
    }

    std::printf("%s (%d failure(s))\n", failures == 0 ? "GoodComp tests passed" : "GoodComp tests FAILED", failures);
    return failures == 0 ? 0 : 1;
}
