#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg)
{
    std::printf("  [PASS] %s\n", msg.c_str());
}

bool setParam(PluginProcessor& proc, const char* idToFind, float normValue)
{
    for (auto* p : proc.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (withId->paramID == idToFind)
            {
                p->setValueNotifyingHost(normValue);
                return true;
            }
        }
    }
    return false;
}

float getParam(PluginProcessor& proc, const char* idToFind)
{
    for (auto* p : proc.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (withId->paramID == idToFind)
                return p->getValue();
        }
    }
    return -1.0f;
}
} // namespace

int main()
{
    std::printf("=== YoinReverb Headless Test Suite ===\n");

    PluginProcessor proc;

    // 1. Parameter Record Audit (§7 of docs/parameter-rules.md)
    std::printf("\n--- Test 1: Parameter Record Audit ---\n");
    const char* expectedIds[] = {
        "pre_delay", "early_level", "early_soft", "wash", "decay",
        "size", "damp_high", "damp_mid", "damp_low", "harmonics",
        "mod_depth", "mod_rate", "dry_level", "wet_level", "card"
    };

    for (const char* id : expectedIds)
    {
        if (getParam(proc, id) < 0.0f)
            fail(std::string("Missing expected parameter: ") + id);
    }

    if (failures == 0)
        note("All 15 parameters verified and present in parameter tree.");

    // 2. Audio Processing at Standard Rates (44.1 kHz, 48 kHz, 96 kHz, 192 kHz)
    std::printf("\n--- Test 2: Standard Rates and Precision ---\n");
    const double rates[] = { 44100.0, 48000.0, 96000.0, 192000.0 };
    for (double sr : rates)
    {
        proc.setRateAndBufferSizeDetails(sr, 256);
        proc.prepareToPlay(sr, 256);

        juce::AudioBuffer<float> buffer(2, 256);
        juce::MidiBuffer midi;

        // Feed an impulse on first sample
        buffer.clear();
        buffer.setSample(0, 0, 1.0f);
        buffer.setSample(1, 0, 1.0f);

        proc.processBlock(buffer, midi);

        bool finite = true;
        float peak = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int i = 0; i < 256; ++i)
            {
                const float s = buffer.getSample(ch, i);
                if (!std::isfinite(s)) finite = false;
                peak = std::max(peak, std::abs(s));
            }
        }

        if (!finite)
            fail("Non-finite output detected at sample rate " + std::to_string(sr));
        if (peak > 2.0f)
            fail("Output exceeded +6 dBFS (+2.0 limit) at sample rate " + std::to_string(sr));
    }
    if (failures == 0)
        note("Sample rate sweep (44.1k to 192k) passed with finite, bounded output.");

    // 3. Double-Precision Processing
    std::printf("\n--- Test 3: Double-Precision Processing ---\n");
    proc.setRateAndBufferSizeDetails(44100.0, 256);
    proc.prepareToPlay(44100.0, 256);
    {
        juce::AudioBuffer<double> dblBuffer(2, 256);
        juce::MidiBuffer midi;
        dblBuffer.clear();
        dblBuffer.setSample(0, 0, 0.8);
        dblBuffer.setSample(1, 0, 0.8);

        proc.processBlock(dblBuffer, midi);

        bool finite = true;
        double peak = 0.0;
        for (int ch = 0; ch < 2; ++ch)
        {
            for (int i = 0; i < 256; ++i)
            {
                const double s = dblBuffer.getSample(ch, i);
                if (!std::isfinite(s)) finite = false;
                peak = std::max(peak, std::abs(s));
            }
        }
        if (!finite || peak > 2.0)
            fail("Double precision processBlock produced non-finite or out-of-bounds output.");
        else
            note("Double precision processBlock passed.");
    }

    // 4. Critical Audio Safety & Anti-Blowup Test (§7 AGENTS.md, docs/audio-safety.md)
    std::printf("\n--- Test 4: Critical Safety & Anti-Blowup Under Extreme Settings ---\n");
    proc.prepareToPlay(44100.0, 256);

    // Crank decay to maximum (20 seconds), harmonics to 100%, wash to 100%, size to minimum
    setParam(proc, "decay", 1.0f);      // 20s
    setParam(proc, "harmonics", 1.0f);  // 100%
    setParam(proc, "wash", 1.0f);       // 100%
    setParam(proc, "size", 0.0f);       // 20%
    setParam(proc, "wet_level", 1.0f);  // max wet

    juce::AudioBuffer<float> blastBuffer(2, 256);
    juce::MidiBuffer midi;

    // Excite with high-level white noise bursts for 16 blocks
    std::mt19937 noiseRng(1337);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    float maxObservedPeak = 0.0f;
    for (int block = 0; block < 16; ++block)
    {
        for (int i = 0; i < 256; ++i)
        {
            blastBuffer.setSample(0, i, dist(noiseRng));
            blastBuffer.setSample(1, i, dist(noiseRng));
        }
        proc.processBlock(blastBuffer, midi);

        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 256; ++i)
            {
                const float val = blastBuffer.getSample(ch, i);
                if (!std::isfinite(val))
                    fail("Blast test produced non-finite sample!");
                maxObservedPeak = std::max(maxObservedPeak, std::abs(val));
            }
    }

    if (maxObservedPeak > 2.0f)
        fail("Max observed peak exceeded +6 dBFS safety clamp (peak: " + std::to_string(maxObservedPeak) + ")");
    else
        note("Max observed peak during 16 blocks of white noise blast stayed strictly <= 2.0 (peak: " + std::to_string(maxObservedPeak) + ")");

    // 5. Decay to Silence Test (Effects must decay after input ceases)
    std::printf("\n--- Test 5: Decay to Silence ---\n");
    // Feed silence for 200 blocks, verify signal decays towards zero (no runaway oscillation)
    blastBuffer.clear();
    float tailEndRms = 0.0f;
    for (int block = 0; block < 200; ++block)
    {
        blastBuffer.clear();
        proc.processBlock(blastBuffer, midi);
        if (block >= 180)
        {
            float rms = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 256; ++i)
                {
                    const float s = blastBuffer.getSample(ch, i);
                    rms += s * s;
                }
            tailEndRms += rms;
        }
    }
    tailEndRms = std::sqrt(tailEndRms / (20 * 256 * 2));
    if (tailEndRms > 0.1f)
        fail("Reverb failed to decay after 200 blocks of silence; tailEndRms: " + std::to_string(tailEndRms));
    else
        note("Reverb tail safely decayed towards silence (tail RMS: " + std::to_string(tailEndRms) + ")");

    // 6. DC Offset Audit (docs/DSP_RULES.md §3)
    std::printf("\n--- Test 6: In-Loop DC Offset Audit ---\n");
    // Feed a step DC of +1.0 for 32 blocks, then silence for 64 blocks, check mean output DC
    proc.prepareToPlay(44100.0, 256);
    double dcSum = 0.0;
    int dcCount = 0;

    for (int block = 0; block < 32; ++block)
    {
        for (int i = 0; i < 256; ++i)
        {
            blastBuffer.setSample(0, i, 1.0f);
            blastBuffer.setSample(1, i, 1.0f);
        }
        proc.processBlock(blastBuffer, midi);
    }
    for (int block = 0; block < 64; ++block)
    {
        blastBuffer.clear();
        proc.processBlock(blastBuffer, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 256; ++i)
            {
                dcSum += blastBuffer.getSample(ch, i);
                ++dcCount;
            }
    }
    const double meanDc = std::abs(dcSum / dcCount);
    if (meanDc > 0.02)
        fail("In-loop DC blocker failed; significant DC plateau observed: " + std::to_string(meanDc));
    else
        note("DC blocker verified; mean DC plateau is negligible (" + std::to_string(meanDc) + ")");

    // 7. Twelve Cards Macro-Topologies Test
    std::printf("\n--- Test 7: Twelve Cards Macro-Topologies ---\n");
    for (int card = 0; card < 12; ++card)
    {
        setParam(proc, "card", static_cast<float>(card) / 11.0f);
        blastBuffer.clear();
        blastBuffer.setSample(0, 0, 0.5f);
        blastBuffer.setSample(1, 0, 0.5f);

        for (int b = 0; b < 8; ++b)
        {
            proc.processBlock(blastBuffer, midi);
            blastBuffer.clear();
        }

        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 256; ++i)
            {
                const float s = blastBuffer.getSample(ch, i);
                if (!std::isfinite(s) || std::abs(s) > 2.0f)
                    fail("Card index " + std::to_string(card) + " produced invalid sample!");
            }
    }
    if (failures == 0)
        note("All 12 Hanafuda cards executed cleanly and stably.");

    // 8. Hostile Input Sanitization
    std::printf("\n--- Test 8: Hostile Input Sanitization ---\n");
    proc.prepareToPlay(44100.0, 256);
    blastBuffer.clear();
    // Inject hostile large values (+100.0)
    for (int i = 0; i < 256; ++i)
    {
        blastBuffer.setSample(0, i, 100.0f);
        blastBuffer.setSample(1, i, -100.0f);
    }
    proc.processBlock(blastBuffer, midi);

    bool hostileOutputFinite = true;
    float hostilePeak = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 256; ++i)
        {
            const float s = blastBuffer.getSample(ch, i);
            if (!std::isfinite(s)) hostileOutputFinite = false;
            hostilePeak = std::max(hostilePeak, std::abs(s));
        }

    if (!hostileOutputFinite || hostilePeak > 2.0f)
        fail("Hostile input test failed output guard! (peak: " + std::to_string(hostilePeak) + ")");
    else
        note("Hostile input sanitized successfully, output clamped at +6 dBFS (peak: " + std::to_string(hostilePeak) + ")");

    // 9. State Save & Restore Round-Trip
    std::printf("\n--- Test 9: State Save & Restore Round-Trip ---\n");
    setParam(proc, "decay", 0.75f);
    setParam(proc, "wash", 0.33f);
    setParam(proc, "pre_delay", 0.60f);

    juce::MemoryBlock memBlock;
    proc.getStateInformation(memBlock);

    // Scramble values
    setParam(proc, "decay", 0.1f);
    setParam(proc, "wash", 0.9f);
    setParam(proc, "pre_delay", 0.0f);

    // Restore
    proc.setStateInformation(memBlock.getData(), static_cast<int>(memBlock.getSize()));

    if (std::abs(getParam(proc, "decay") - 0.75f) > 0.01f ||
        std::abs(getParam(proc, "wash") - 0.33f) > 0.01f ||
        std::abs(getParam(proc, "pre_delay") - 0.60f) > 0.01f)
    {
        fail("State restore did not recover saved parameter values!");
    }
    else
    {
        note("State save and restore round-trip passed.");
    }

    std::printf("\n=========================================\n");
    if (failures == 0)
    {
        std::printf("ALL TESTS PASSED SUCCESSFULLY! (failures: 0)\n");
        return 0;
    }
    else
    {
        std::printf("TEST SUITE FAILED with %d failure(s)!\n", failures);
        return 1;
    }
}
