#include "PluginProcessor.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

static void set(PluginProcessor& p, const char* id, float value)
{
    for (auto* param : p.getParameters())
        if (auto* named = dynamic_cast<juce::AudioProcessorParameterWithID*>(param); named && named->paramID == id)
        {
            param->setValueNotifyingHost(value);
            return;
        }
    std::fprintf(stderr, "Missing parameter %s\n", id);
    std::abort();
}

template<typename T> static void block(PluginProcessor& p, int count, double& phase)
{
    juce::AudioBuffer<T> b(2, count);
    juce::MidiBuffer midi;
    for (int i = 0; i < count; ++i)
    {
        b.setSample(0, i, static_cast<T>(0.5 * std::sin(phase)));
        b.setSample(1, i, static_cast<T>(0.4 * std::cos(phase)));
        phase += 0.071;
    }
    p.processBlock(b, midi);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < count; ++i)
            if (!std::isfinite(b.getSample(c, i)) || std::abs(b.getSample(c, i)) > 2.0)
                std::abort();
}

static int testAutomation()
{
    PluginProcessor p;
    if (p.getParameters().size() != 55) return 1;
    p.setStateInformation(nullptr, 0);
    double phase = 0;
    for (double sr : { 22050.0, 44100.0, 96000.0 })
    {
        p.setRateAndBufferSizeDetails(sr, 256);
        p.prepareToPlay(sr, 256);
        for (int preset = 0; preset < 10; ++preset)
        {
            p.loadHardwarePreset(preset);
            if (p.getActivePreset() != preset) return 2;
            set(p, "rev_clock", static_cast<float>(preset % 3) * 0.5f);
            set(p, "rev_bits", (preset & 1) ? 1.0f : 0.0f);
            for (int i = 0; i < 20; ++i)
            {
                float x = (i & 1) ? 1.0f : 0.0f;
                set(p, "adpcm_on", x);
                set(p, "adpcm_clamp", x);
                set(p, "rev_pre_delay", x);
                set(p, "rev_freeze", (i % 4 < 2) ? 1.0f : 0.0f);
                set(p, "rev_size", x);
                set(p, "rev_lowcut", x);
                set(p, "rev_damping", 1.0f - x);
                set(p, "vWALL", x);
                block<float>(p, 256, phase);
                block<double>(p, 127, phase);
            }
        }
        p.releaseResources();
    }
    std::puts("PSXVerb preset, freeze, ADPCM and automation tests passed");
    return 0;
}

#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static int testRouting()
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

static int testWetOutput()
{
    for (float clock : { 0.0f, 0.5f, 1.0f })
    {
        PluginProcessor p;
        p.setRateAndBufferSizeDetails(44100.0, 256);
        p.prepareToPlay(44100.0, 256);
        set(p, "dry_level", 0.0f);
        set(p, "wet_level", 1.0f);
        set(p, "rev_clock", clock);
        juce::AudioBuffer<float> buffer(2, 256);
        juce::MidiBuffer midi;
        double peak = 0.0;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < 256; ++i)
            {
                const auto input = b < 100 ? 0.4f * std::sin((b * 256 + i) * 0.071f) : 0.0f;
                buffer.setSample(0, i, input);
                buffer.setSample(1, i, input);
            }
            p.processBlock(buffer, midi);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                {
                    const auto sample = buffer.getSample(c, i);
                    if (!std::isfinite(sample) || std::abs(sample) > 2.0f) return 6;
                    peak = std::max(peak, std::abs(static_cast<double>(sample)));
                }
        }
        if (peak < 1.0e-4)
        {
            std::printf("Wet output is silent at clock %f (peak %g)\n", clock, peak);
            return 7;
        }
    }
    std::puts("PSXVerb wet-only output is audible at all clock settings.");
    return 0;
}

int main()
{
    if (const int result = testRouting()) return result;
    if (const int result = testWetOutput()) return result;
    return testAutomation();
}
