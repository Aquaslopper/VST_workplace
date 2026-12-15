// Headless ASan+UBSan test suite for StepGate.

#include "PluginProcessor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void pass(const std::string& msg)
{
    std::printf("  [PASS] %s\n", msg.c_str());
}

struct TestPlayHead final : juce::AudioPlayHead
{
    bool playing = true;
    double bpm = 120.0;
    double ppq = 0.0;
    bool hasBpm = true;
    bool hasPpq = true;

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        if (hasBpm) info.setBpm(bpm);
        if (hasPpq) info.setPpqPosition(ppq);
        return info;
    }
};

struct Host
{
    PluginProcessor proc;
    TestPlayHead playHead;
    juce::MidiBuffer midi;
    double sr = 44100.0;
    int block = 512;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        proc.setPlayHead(&playHead);
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }

    ~Host() { proc.setPlayHead(nullptr); }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        if (!proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, block);
        proc.prepareToPlay(sr, block);
    }

    void setNorm(const std::string& id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail("missing param: " + id); return; }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    float norm(const std::string& id) const
    {
        auto it = byId.find(id);
        if (it == byId.end()) return -1.0f;
        return it->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [id, p] : byId)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    bool allFinite(const juce::AudioBuffer<float>& buf)
    {
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int n = 0; n < buf.getNumSamples(); ++n)
                if (!std::isfinite(buf.getSample(c, n)))
                    return false;
        return true;
    }

    bool allFinite(const juce::AudioBuffer<double>& buf)
    {
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int n = 0; n < buf.getNumSamples(); ++n)
                if (!std::isfinite(buf.getSample(c, n)))
                    return false;
        return true;
    }

    void stepPlayHead(int numSamples)
    {
        if (playHead.playing)
            playHead.ppq += (static_cast<double>(numSamples) / sr) * (playHead.bpm / 60.0);
    }
};

void testParametersAndLayoutOrder()
{
    std::printf("[1] Parameters & bottom-left order\n");
    Host h;
    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("program name/count mismatch");
    if (!h.proc.supportsDoublePrecisionProcessing())
        fail("double precision not supported");
    if (std::abs(h.proc.getTailLengthSeconds() - 10.0) > 1e-6)
        fail("tail length expected 10.0s");

    const auto subgroups = h.proc.getParameterTree().getSubgroups(false);
    if (subgroups.size() != 1) { fail("expected 1 top-level group"); return; }
    const auto inner = subgroups[0]->getSubgroups(false);
    if (inner.size() != 3) { fail("expected 3 subgroups"); return; }
    const auto globals = inner[2]->getParameters(false);
    if (globals.size() != 7) { fail("expected 7 global controls"); return; }

    auto* id0 = dynamic_cast<juce::AudioProcessorParameterWithID*>(globals[0]);
    auto* id1 = dynamic_cast<juce::AudioProcessorParameterWithID*>(globals[1]);
    if (!id0 || id0->paramID != "delay" || !id1 || id1->paramID != "delay_tact")
        fail("delay and delay_tact are not first (bottom-left) in Controls group");
    else
        pass("delay & delay_tact placed first (bottom-left) in Controls row");

    if (id1 && id1->getNumSteps() != 18)
        fail("expected 18 delay tact choices, got " + std::to_string(id1->getNumSteps()));
    else
        pass("delay_tact has 18 choices (1/2D..1/64T)");

    // Verify old state compatibility (XML missing delay & delay_tact)
    juce::XmlElement oldXml("stepgate");
    oldXml.setAttribute("rateChoices", 6);
    oldXml.setAttribute("intensity", 0.5);
    oldXml.setAttribute("gate_01", 1.0);
    juce::MemoryBlock block;
    juce::AudioProcessor::copyXmlToBinary(oldXml, block);
    h.setNorm("delay", 0.8f);
    h.setNorm("delay_tact", 0.2f);
    // Reset to defaults then load old XML without delay attrs
    h.setDefaults();
    h.proc.setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    if (std::abs(h.norm("intensity") - 0.5f) > 1e-4f || h.norm("gate_01") < 0.9f || h.norm("delay") != 0.0f)
        fail("old state compatibility failed");
    else
        pass("old state XML restores cleanly with delay defaulting to 0%");

    // Roundtrip new state
    h.setNorm("delay", 0.42f);
    h.setNorm("delay_tact", 10.0f / 17.0f);
    juce::MemoryBlock saved;
    h.proc.getStateInformation(saved);
    h.setDefaults();
    h.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    if (std::abs(h.norm("delay") - 0.42f) > 1e-4f || std::abs(h.norm("delay_tact") - (10.0f / 17.0f)) > 1e-4f)
        fail("new state roundtrip failed");
    else
        pass("new state roundtrip preserves delay & delay_tact");
}

void testLpIndependentOfGateButtons()
{
    std::printf("[2] LP sliders independent of gate buttons\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.playHead.playing = true;
    h.playHead.bpm = 120.0;
    h.playHead.ppq = 0.0;
    h.setNorm("rate", 0.0f); // 1/2 note per step so step 0 lasts 2 seconds
    h.setNorm("gate_01", 0.0f); // step 0 gate OFF!
    h.setNorm("intensity", 1.0f);
    h.setNorm("attack", 0.0f);
    h.setNorm("release", 0.0f);

    // Measure 5 kHz sine with cutoff_01 at Open (1.0)
    auto measureRms = [&](float cutoffNorm)
    {
        h.proc.reset();
        h.playHead.ppq = 0.0;
        h.setNorm("cutoff_01", cutoffNorm);
        double sumSq = 0.0;
        int count = 0;
        double ph = 0.0;
        for (int b = 0; b < 20; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int n = 0; n < 256; ++n)
            {
                const float s = 0.5f * static_cast<float>(std::sin(ph));
                ph += kTwoPi * 5000.0 / 44100.0;
                buf.setSample(0, n, s);
                buf.setSample(1, n, s);
            }
            h.proc.processBlock(buf, h.midi);
            h.stepPlayHead(256);
            if (b >= 10)
            {
                for (int n = 0; n < 256; ++n)
                {
                    const double y = buf.getSample(0, n);
                    sumSq += y * y;
                    ++count;
                }
            }
        }
        return std::sqrt(sumSq / count);
    };

    const double openRms = measureRms(1.0f);
    const double lpRms = measureRms(0.2f); // very low LP cutoff while gate button is OFF
    const double attenDb = 20.0 * std::log10(lpRms / openRms);
    std::printf("       openRms=%.4f lpRms=%.4f attenuation=%.1f dB\n", openRms, lpRms, attenDb);
    if (attenDb > -12.0)
        fail("LP slider had little/no effect when gate button was OFF");
    else
        pass("LP slider actively filters even when gate button is OFF");

    // Also test a 100 Hz sine stays loud when LP is 400 Hz (gate OFF => no volume gating!)
    h.proc.reset();
    h.playHead.ppq = 0.0;
    h.setNorm("cutoff_01", 0.35f);
    double sumSq = 0.0;
    int count = 0;
    double ph = 0.0;
    for (int b = 0; b < 20; ++b)
    {
        juce::AudioBuffer<float> buf(2, 256);
        for (int n = 0; n < 256; ++n)
        {
            const float s = 0.5f * static_cast<float>(std::sin(ph));
            ph += kTwoPi * 100.0 / 44100.0;
            buf.setSample(0, n, s);
            buf.setSample(1, n, s);
        }
        h.proc.processBlock(buf, h.midi);
        h.stepPlayHead(256);
        if (b >= 10)
        {
            for (int n = 0; n < 256; ++n)
            {
                const double y = buf.getSample(0, n);
                sumSq += y * y;
                ++count;
            }
        }
    }
    const double lowRms = std::sqrt(sumSq / count);
    if (lowRms < 0.25)
        fail("100 Hz signal attenuated unexpectedly when gate OFF: rms=" + std::to_string(lowRms));
    else
        pass("low frequencies pass un-gated while LP slider operates independently");
}

void testZeroCrossingNoClick()
{
    std::printf("[3] Zero-crossing click-free switching at 0%% attack/release (0.1 ms)\n");
    const double freqs[] { 55.0, 100.0, 220.0, 440.0, 1000.0 };
    for (double f : freqs)
    {
        Host h;
        h.configure(44100.0, 128, 2);
        h.setDefaults();
        h.playHead.playing = true;
        h.playHead.bpm = 120.0;
        h.playHead.ppq = 0.0;
        h.setNorm("rate", 3.0f / 5.0f); // 1/16 steps
        h.setNorm("attack", 0.0f);      // 0.1 ms (0%)
        h.setNorm("release", 0.0f);     // 0.1 ms (0%)
        h.setNorm("intensity", 1.0f);   // full mute on gated steps
        // Alternate ON/OFF on every step so we hit many transitions
        for (int i = 0; i < 16; ++i)
        {
            char id[16];
            std::snprintf(id, sizeof(id), "gate_%02d", i + 1);
            h.setNorm(id, (i % 2) ? 1.0f : 0.0f);
        }

        const double maxNaturalDelta = 0.8 * kTwoPi * f / 44100.0;
        double maxDeltaL = 0.0, maxDeltaR = 0.0;
        double prevL = 0.0, prevR = 0.0;
        double phL = 0.37, phR = 1.91; // deliberately out of phase & non-zero start
        int transitionsSeen = 0;
        bool wasSilent = false;
        int silenceRun = 0;

        for (int b = 0; b < 400; ++b)
        {
            juce::AudioBuffer<float> buf(2, 128);
            for (int n = 0; n < 128; ++n)
            {
                buf.setSample(0, n, static_cast<float>(0.8 * std::sin(phL)));
                buf.setSample(1, n, static_cast<float>(0.8 * std::sin(phR)));
                phL += kTwoPi * f / 44100.0;
                phR += kTwoPi * f / 44100.0;
            }
            h.proc.processBlock(buf, h.midi);
            h.stepPlayHead(128);
            for (int n = 0; n < 128; ++n)
            {
                const double yL = buf.getSample(0, n);
                const double yR = buf.getSample(1, n);
                if (b > 2)
                {
                    maxDeltaL = std::max(maxDeltaL, std::abs(yL - prevL));
                    maxDeltaR = std::max(maxDeltaR, std::abs(yR - prevR));
                    if (std::abs(yL) < 1e-4) ++silenceRun;
                    else
                    {
                        if (wasSilent) ++transitionsSeen;
                        silenceRun = 0;
                        wasSilent = false;
                    }
                    if (silenceRun > 500) wasSilent = true;
                }
                prevL = yL;
                prevR = yR;
            }
        }
        const double maxJump = std::max(maxDeltaL, maxDeltaR);
        std::printf("       f=%6.1f Hz  max|dy|=%.5f  naturalMax=%.5f  ratio=%.2f  gates=%d\n",
                    f, maxJump, maxNaturalDelta, maxJump / maxNaturalDelta, transitionsSeen);
        if (transitionsSeen < 3)
            fail("gate did not toggle at " + std::to_string(f) + " Hz");
        // Without zero-crossing switching, ratio at 55-100 Hz is 50x-100x+!
        if (maxJump > maxNaturalDelta * 2.5)
            fail("step discontinuity detected at " + std::to_string(f) + " Hz: maxJump=" + std::to_string(maxJump));
    }
    pass("zero-crossing switching eliminates step discontinuities across 55-1000 Hz out-of-phase stereo");

    // Verify DC fallback does not hang forever
    Host hDc;
    hDc.configure(44100.0, 256, 2);
    hDc.setDefaults();
    hDc.playHead.playing = true;
    hDc.playHead.bpm = 120.0;
    hDc.setNorm("rate", 0.0f);
    hDc.setNorm("gate_01", 1.0f);
    hDc.setNorm("intensity", 1.0f);
    hDc.setNorm("attack", 0.0f);
    float lastSample = 1.0f;
    for (int b = 0; b < 30; ++b)
    {
        juce::AudioBuffer<float> buf(2, 256);
        buf.clear();
        for (int n = 0; n < 256; ++n) { buf.setSample(0, n, 0.5f); buf.setSample(1, n, 0.5f); }
        hDc.proc.processBlock(buf, hDc.midi);
        hDc.stepPlayHead(256);
        lastSample = buf.getSample(0, 255);
    }
    if (std::abs(lastSample) > 1e-4f)
        fail("DC fallback failed to engage gate: last=" + std::to_string(lastSample));
    else
        pass("DC signal triggers safety timeout fallback and gates cleanly");

    // Verify LP filter opening (pole 0.98 -> 0.0) at 0% release has no huge discontinuity
    Host hLp;
    hLp.configure(44100.0, 128, 2);
    hLp.setDefaults();
    hLp.playHead.playing = true;
    hLp.playHead.bpm = 120.0;
    hLp.setNorm("rate", 3.0f / 5.0f);
    hLp.setNorm("attack", 0.0f);
    hLp.setNorm("release", 0.0f);
    for (int i = 0; i < 16; ++i)
    {
        char id[16];
        std::snprintf(id, sizeof(id), "cutoff_%02d", i + 1);
        hLp.setNorm(id, (i % 2) ? 0.15f : 1.0f);
    }
    double maxLpJump = 0.0, prev = 0.0, ph = 0.2;
    const double lpFreq = 440.0;
    const double lpNat = 0.8 * kTwoPi * lpFreq / 44100.0;
    for (int b = 0; b < 200; ++b)
    {
        juce::AudioBuffer<float> buf(2, 128);
        for (int n = 0; n < 128; ++n)
        {
            const float s = static_cast<float>(0.8 * std::sin(ph));
            ph += kTwoPi * lpFreq / 44100.0;
            buf.setSample(0, n, s);
            buf.setSample(1, n, s);
        }
        hLp.proc.processBlock(buf, hLp.midi);
        hLp.stepPlayHead(128);
        for (int n = 0; n < 128; ++n)
        {
            const double y = buf.getSample(0, n);
            if (b > 2) maxLpJump = std::max(maxLpJump, std::abs(y - prev));
            prev = y;
        }
    }
    std::printf("       LP switch 440 Hz  max|dy|=%.5f  naturalMax=%.5f  ratio=%.2f\n",
                maxLpJump, lpNat, maxLpJump / lpNat);
    if (maxLpJump > lpNat * 2.5)
        fail("LP opening jump too large: " + std::to_string(maxLpJump));
    else
        pass("LP step transitions stay click-free at 0% attack/release");
}

void testDelayBehaviorAndTacts()
{
    std::printf("[4] Post-gate delay, wet+feedback scaling, and all 18 tacts\n");
    constexpr double sr = 44100.0;
    constexpr std::array<double, 18> kBeats {
        3.0, 2.0, 4.0 / 3.0,
        1.5, 1.0, 2.0 / 3.0,
        0.75, 0.5, 1.0 / 3.0,
        0.375, 0.25, 1.0 / 6.0,
        0.1875, 0.125, 1.0 / 12.0,
        0.09375, 0.0625, 1.0 / 24.0
    };

    // Bit-exact dry bypass when delay == 0%, gate off, LP open
    {
        Host h;
        h.configure(sr, 256, 2);
        h.setDefaults();
        h.playHead.playing = false;
        juce::AudioBuffer<float> buf(2, 256);
        for (int n = 0; n < 256; ++n)
        {
            const float s = static_cast<float>(0.3 * std::sin(n * 0.1));
            buf.setSample(0, n, s);
            buf.setSample(1, n, -s);
        }
        auto copy = buf;
        h.proc.processBlock(buf, h.midi);
        bool identical = true;
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 256; ++n)
                if (buf.getSample(c, n) != copy.getSample(c, n)) identical = false;
        if (!identical) fail("delay=0% dry bypass not bit-exact");
        else pass("delay=0% is bit-exact transparent");
    }

    // Wet + feedback impulse test at 120 BPM, 1/8 (idx 7 = 0.5 beats = 11025 samples), delay=50%
    {
        Host h;
        h.configure(sr, 256, 2);
        h.setDefaults();
        h.playHead.playing = true;
        h.playHead.bpm = 120.0;
        h.playHead.ppq = 0.0;
        h.setNorm("rate", 3.0f / 5.0f);
        h.setNorm("gate_01", 0.0f); // open during impulse
        h.setNorm("gate_02", 1.0f); // closed during echoes -> proves post-gate!
        h.setNorm("gate_03", 1.0f);
        h.setNorm("intensity", 1.0f);
        h.setNorm("delay", 0.5f);
        h.setNorm("delay_tact", 7.0f / 17.0f); // 1/8

        // Run one block to settle delayAmount at 0.5
        juce::AudioBuffer<float> warm(2, 256);
        warm.clear();
        h.proc.processBlock(warm, h.midi);
        h.playHead.ppq = 0.0;

        const int total = 40000;
        std::vector<float> out(static_cast<size_t>(total), 0.0f);
        for (int pos = 0; pos < total; pos += 256)
        {
            const int n = std::min(256, total - pos);
            juce::AudioBuffer<float> buf(2, n);
            buf.clear();
            if (pos == 0) { buf.setSample(0, 0, 1.0f); buf.setSample(1, 0, 1.0f); }
            h.proc.processBlock(buf, h.midi);
            h.stepPlayHead(n);
            for (int i = 0; i < n; ++i) out[static_cast<size_t>(pos + i)] = buf.getSample(0, i);
        }
        const int d1 = 11025;
        const double expected1 = 0.5;
        const double expected2 = 0.5 * (0.5 * 0.65);
        const double expected3 = expected2 * (0.5 * 0.65);
        const double err0 = std::abs(out[0] - 1.0);
        const double err1 = std::abs(out[static_cast<size_t>(d1)] - expected1);
        const double err2 = std::abs(out[static_cast<size_t>(d1 * 2)] - expected2);
        const double err3 = std::abs(out[static_cast<size_t>(d1 * 3)] - expected3);
        std::printf("       impulse=%.4f echo1=%.4f(exp %.4f) echo2=%.4f(exp %.4f) echo3=%.4f(exp %.4f)\n",
                    out[0], out[static_cast<size_t>(d1)], expected1,
                    out[static_cast<size_t>(d1 * 2)], expected2,
                    out[static_cast<size_t>(d1 * 3)], expected3);
        if (err0 > 1e-4 || err1 > 1e-4 || err2 > 1e-4 || err3 > 1e-4)
            fail("delay impulse/feedback mismatch");
        else
            pass("post-gate delay rings through gated steps with exact wet+feedback scaling");
    }

    // All 18 tacts at 120 BPM (even when transport stopped -> uses 120 BPM)
    {
        bool ok = true;
        for (size_t idx = 0; idx < kBeats.size(); ++idx)
        {
            Host h;
            h.configure(sr, 512, 2);
            h.setDefaults();
            h.playHead.playing = false;
            h.playHead.hasBpm = false; // forces 120 BPM fallback
            h.setNorm("delay", 0.5f);
            h.setNorm("delay_tact", static_cast<float>(idx) / 17.0f);
            juce::AudioBuffer<float> warm(2, 512);
            warm.clear();
            h.proc.processBlock(warm, h.midi);

            const int expected = static_cast<int>(std::llround(kBeats[idx] * 0.5 * sr));
            const int total = expected + 64;
            int found = -1;
            float peak = 0.0f;
            for (int pos = 0; pos < total; pos += 512)
            {
                const int n = std::min(512, total - pos);
                juce::AudioBuffer<float> buf(2, n);
                buf.clear();
                if (pos == 0) { buf.setSample(0, 0, 1.0f); buf.setSample(1, 0, 1.0f); }
                h.proc.processBlock(buf, h.midi);
                for (int i = 0; i < n; ++i)
                {
                    const int s = pos + i;
                    if (s > 10 && std::abs(buf.getSample(0, i)) > peak)
                    {
                        peak = std::abs(buf.getSample(0, i));
                        found = s;
                    }
                }
            }
            if (std::abs(found - expected) > 1 || std::abs(peak - 0.5f) > 0.25f)
            {
                fail("tact idx " + std::to_string(idx) + " expected @" + std::to_string(expected)
                     + " got @" + std::to_string(found) + " peak=" + std::to_string(peak));
                ok = false;
            }
        }
        if (ok) pass("all 18 delay tacts hit exact sample positions (120 BPM fallback while stopped)");
    }
}

void testSanitizerStress()
{
    std::printf("[5] Sanitizer stress: mono/stereo, float/double, rates, hostile inputs, tact glide\n");
    std::mt19937 rng(0xC0FFEEu);
    const double rates[] { 44100.0, 48000.0, 96000.0, 192000.0 };
    for (double sr : rates)
    {
        for (int ch : { 1, 2 })
        {
            Host h;
            h.configure(sr, 256, ch);
            h.setDefaults();
            h.playHead.playing = true;
            h.playHead.bpm = 138.0;
            h.setNorm("delay", 0.9f);
            h.setNorm("attack", 0.0f);
            h.setNorm("release", 0.0f);
            h.setNorm("intensity", 1.0f);
            for (int b = 0; b < 40; ++b)
            {
                h.setNorm("delay_tact", static_cast<float>(rng() % 18) / 17.0f);
                h.setNorm("rate", static_cast<float>(rng() % 6) / 5.0f);
                if (b % 2 == 0)
                {
                    juce::AudioBuffer<float> buf(ch, 256);
                    for (int c = 0; c < ch; ++c)
                        for (int n = 0; n < 256; ++n)
                            buf.setSample(c, n, static_cast<float>((rng() % 2000) / 1000.0 - 1.0));
                    if (b == 10)
                    {
                        buf.setSample(0, 5, std::numeric_limits<float>::quiet_NaN());
                        buf.setSample(0, 6, std::numeric_limits<float>::infinity());
                        buf.setSample(0, 7, -std::numeric_limits<float>::infinity());
                        buf.setSample(0, 8, 1e-40f);
                    }
                    h.proc.processBlock(buf, h.midi);
                    if (!h.allFinite(buf)) fail("non-finite float output at sr=" + std::to_string(sr));
                }
                else
                {
                    juce::AudioBuffer<double> buf(ch, 256);
                    for (int c = 0; c < ch; ++c)
                        for (int n = 0; n < 256; ++n)
                            buf.setSample(c, n, (rng() % 2000) / 1000.0 - 1.0);
                    if (b == 11)
                    {
                        buf.setSample(0, 5, std::numeric_limits<double>::quiet_NaN());
                        buf.setSample(0, 6, 1e200);
                    }
                    h.proc.processBlock(buf, h.midi);
                    if (!h.allFinite(buf)) fail("non-finite double output at sr=" + std::to_string(sr));
                }
                h.stepPlayHead(256);
            }
            // Zero-length block check
            juce::AudioBuffer<float> empty(ch, 0);
            h.proc.processBlock(empty, h.midi);
            h.proc.releaseResources();
        }
    }
    // Extreme BPM edge cases
    {
        Host h;
        h.configure(44100.0, 128, 2);
        h.setDefaults();
        h.setNorm("delay", 1.0f);
        h.setNorm("delay_tact", 0.0f); // 1/2D
        h.playHead.playing = true;
        h.playHead.bpm = 10.0; // clamps delayBpm to 24, maxDelaySeconds = 10s
        juce::AudioBuffer<float> buf(2, 128);
        buf.clear();
        buf.setSample(0, 0, 0.5f);
        h.proc.processBlock(buf, h.midi);
        h.playHead.bpm = 99999.0;
        h.proc.processBlock(buf, h.midi);
        h.playHead.bpm = std::numeric_limits<double>::quiet_NaN();
        h.proc.processBlock(buf, h.midi);
        if (!h.allFinite(buf)) fail("extreme BPM produced non-finite output");
    }
    pass("stress tests clean across 44.1-192 kHz, mono/stereo, float/double, hostile inputs");
}
} // namespace

int main()
{
    std::printf("=== StepGate headless ASan+UBSan suite ===\n");
    testParametersAndLayoutOrder();
    testLpIndependentOfGateButtons();
    testZeroCrossingNoClick();
    testDelayBehaviorAndTacts();
    testSanitizerStress();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
