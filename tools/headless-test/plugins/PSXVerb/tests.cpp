// Headless ASan+UBSan test suite for PSXVerb.

#include "PluginProcessor.h"
#include "PsxSpuTables.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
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

void pass(const std::string& msg)
{
    std::printf("  [PASS] %s\n", msg.c_str());
}

inline bool isFiniteDouble(double x) noexcept
{
    const auto bits = std::bit_cast<uint64_t>(x);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int block = 256;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(true, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                      : juce::AudioChannelSet::stereo();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                       : juce::AudioChannelSet::stereo();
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

    void setInt(const std::string& id, int val)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail("missing param: " + id); return; }
        if (auto* pi = dynamic_cast<juce::AudioParameterInt*>(it->second))
            pi->setValueNotifyingHost(pi->convertTo0to1(val));
        else
            fail("not an int param: " + id);
    }

    void setBool(const std::string& id, bool val) { setNorm(id, val ? 1.0f : 0.0f); }
    void setChoice(const std::string& id, int idx, int total)
    {
        setNorm(id, total > 1 ? static_cast<float>(idx) / static_cast<float>(total - 1) : 0.0f);
    }

    void setDefaults()
    {
        for (auto& [k, p] : byId) p->setValueNotifyingHost(p->getDefaultValue());
    }

    template <typename T>
    bool checkFinite(const juce::AudioBuffer<T>& b, const std::string& ctx)
    {
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            const T* d = b.getReadPointer(ch);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                if (!isFiniteDouble(static_cast<double>(d[i])))
                {
                    fail(ctx + ": non-finite sample");
                    return false;
                }
            }
        }
        return true;
    }

    double rmsOf(const juce::AudioBuffer<float>& b, int start, int len)
    {
        double sum = 0.0;
        int cnt = 0;
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            const float* d = b.getReadPointer(ch);
            for (int i = start; i < std::min(b.getNumSamples(), start + len); ++i)
            {
                sum += static_cast<double>(d[i]) * static_cast<double>(d[i]);
                ++cnt;
            }
        }
        return cnt > 0 ? std::sqrt(sum / cnt) : 0.0;
    }

    void processImpulse(juce::AudioBuffer<float>& out, int totalSamples, float amp = 0.7f)
    {
        out.setSize(proc.getTotalNumOutputChannels(), totalSamples);
        out.clear();
        juce::MidiBuffer midi;
        int pos = 0;
        while (pos < totalSamples)
        {
            const int n = std::min(block, totalSamples - pos);
            juce::AudioBuffer<float> tmp(proc.getTotalNumOutputChannels(), n);
            tmp.clear();
            if (pos == 0)
            {
                for (int ch = 0; ch < tmp.getNumChannels(); ++ch)
                    tmp.setSample(ch, 0, amp);
            }
            proc.processBlock(tmp, midi);
            for (int ch = 0; ch < tmp.getNumChannels(); ++ch)
                out.copyFrom(ch, pos, tmp, ch, 0, n);
            pos += n;
        }
    }
};

void suite1_tables()
{
    std::printf("[Suite 1] PS1 SPU hardware tables\n");
    bool gaussOk = true;
    int minSum = 999999, maxSum = -999999;
    for (size_t i = 0; i < 256; ++i)
    {
        const int sum = static_cast<int>(psxspu::kGaussTable[i])
                      + static_cast<int>(psxspu::kGaussTable[0xFF - i])
                      + static_cast<int>(psxspu::kGaussTable[0x100 + i])
                      + static_cast<int>(psxspu::kGaussTable[0x1FF - i]);
        minSum = std::min(minSum, sum);
        maxSum = std::max(maxSum, sum);
        if (sum < 0x7F7F || sum > 0x7F81)
        {
            fail("Gauss quartet " + std::to_string(i) + " sum=" + std::to_string(sum));
            gaussOk = false;
            break;
        }
    }
    if (gaussOk)
        pass("All 256 PS1 Gaussian quartets sum within 0x7F7F..0x7F81 ("
             + std::to_string(minSum) + ".." + std::to_string(maxSum) + ")");

    bool presetMetaOk = true;
    for (size_t i = 0; i < psxspu::kReverbPresets.size(); ++i)
    {
        const auto& p = psxspu::kReverbPresets[i];
        const uint32_t expectedMbase = (0x80000u - p.sizeBytes) / 8u;
        if (p.mBASE != expectedMbase)
        {
            fail(std::string("mBASE mismatch on preset ") + p.name);
            presetMetaOk = false;
        }
    }
    if (presetMetaOk)
        pass("All 10 PSXSPX reverb preset mBASE values match (0x80000 - size)/8");
}

void suite2_paramsAndState()
{
    std::printf("[Suite 2] Parameters, presets & XML state round-trip\n");
    Host h;
    if (h.proc.getNumPrograms() == 1 && h.proc.getProgramName(0) == "Default")
        pass("Program contract OK (1 program, Default)");
    else
        fail("Program contract violated");

    std::set<std::string> ids;
    for (auto* p : h.proc.getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            ids.insert(pid->paramID.toStdString());

    if (static_cast<int>(ids.size()) == PluginProcessor::numParams && h.byId.size() == PluginProcessor::numParams)
        pass("All " + std::to_string(PluginProcessor::numParams) + " parameter IDs unique");
    else
        fail("Parameter count/uniqueness mismatch");

    if (h.proc.detectHardwarePreset() == psxspu::kDefaultPresetIndex)
        pass("Default state matches Hall hardware preset (index 4)");
    else
        fail("Default state did not match Hall preset");

    bool allDetected = true;
    for (int i = 0; i < 10; ++i)
    {
        h.proc.loadHardwarePreset(i);
        if (h.proc.detectHardwarePreset() != i)
        {
            fail("loadHardwarePreset/detect mismatch at " + std::to_string(i));
            allDetected = false;
        }
    }
    if (allDetected)
        pass("All 10 hardware presets load & detect accurately");

    // Mutate raw regs and round-trip state blob (simulating PresetBar save/load)
    h.proc.loadHardwarePreset(6); // Space Echo
    h.setInt("vIIR", -12345);
    h.setInt("mLSAME", 0x1234);
    h.setNorm("mix", 0.77f);
    h.setBool("rev_freeze", true);
    h.setInt("noise_step", 13);
    h.setBool("noise_ext", true);

    juce::MemoryBlock blob;
    h.proc.getStateInformation(blob);

    Host h2;
    h2.setDefaults();
    h2.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

    if (h2.byId["vIIR"]->getValue() == h.byId["vIIR"]->getValue()
        && h2.byId["mLSAME"]->getValue() == h.byId["mLSAME"]->getValue()
        && std::abs(h2.byId["mix"]->getValue() - h.byId["mix"]->getValue()) < 1e-4f
        && h2.byId["rev_freeze"]->getValue() > 0.5f
        && h2.byId["noise_step"]->getValue() == h.byId["noise_step"]->getValue()
        && h2.proc.detectHardwarePreset() == -1)
        pass("State save/restore preserves custom raw registers & detects modified preset");
    else
        fail("State round-trip mismatch");
}

void suite3_presetsAndClocks()
{
    std::printf("[Suite 3] All 10 hardware presets, sample rates, clocks & FREEZE\n");
    Host h;
    h.configure(44100.0, 256, 2);

    bool presetsOk = true;
    for (int i = 0; i < 10; ++i)
    {
        h.setDefaults();
        h.proc.loadHardwarePreset(i);
        h.setNorm("mix", 1.0f); // 100% wet to measure pure reverb tail!
        h.setBool("gauss_on", false);
        h.proc.reset();

        juce::AudioBuffer<float> buf;
        h.processImpulse(buf, 44100 * 2, 0.8f);
        if (!h.checkFinite(buf, psxspu::kReverbPresets[static_cast<size_t>(i)].name))
            presetsOk = false;

        const double tailRms = h.rmsOf(buf, 200, 44100 * 2 - 200);
        std::printf("    preset %-14s wet tail RMS = %.5f\n",
                    psxspu::kReverbPresets[static_cast<size_t>(i)].name, tailRms);
        if (i < 9 && tailRms < 1e-4)
        {
            fail(std::string("Preset unexpectedly silent: ") + psxspu::kReverbPresets[static_cast<size_t>(i)].name);
            presetsOk = false;
        }
        if (i == 9 && tailRms > 1e-5)
        {
            fail("Reverb Off preset leaked wet audio");
            presetsOk = false;
        }
    }
    if (presetsOk)
        pass("All 10 presets render finite audio with expected wet tail levels");

    // Sample rates & clocks
    bool ratesOk = true;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (int clk = 0; clk < 3; ++clk)
        {
            for (int bits = 0; bits < 3; ++bits)
            {
                h.configure(sr, 256, 2);
                h.setDefaults();
                h.setChoice("rev_clock", clk, 3);
                h.setChoice("rev_bits", bits, 3);
                h.setNorm("mix", 1.0f);
                juce::AudioBuffer<float> buf;
                h.processImpulse(buf, static_cast<int>(sr * 0.5), 0.7f);
                if (!h.checkFinite(buf, "sr/clk/bits"))
                    ratesOk = false;
                const double rms = h.rmsOf(buf, 50, static_cast<int>(sr * 0.45));
                if (rms < 1e-4)
                {
                    std::printf("    low RMS %.6f at sr=%.0f clk=%d bits=%d\n", rms, sr, clk, bits);
                    ratesOk = false;
                }
            }
        }
    }
    if (ratesOk)
        pass("44.1/48/96/192 kHz x 3 clocks x 3 bit depths all finite & audible");
    else
        fail("Clock/rate/bit matrix check failed");

    // FREEZE check (SPUCNT.bit7 = 0 keeps reading buffer with silent input)
    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 1.0f);
    h.setBool("rev_freeze", false);
    juce::MidiBuffer midi;
    for (int b = 0; b < 40; ++b)
    {
        juce::AudioBuffer<float> tmp(2, 256);
        for (int i = 0; i < 256; ++i)
        {
            const float s = 0.5f * std::sin(2.0f * 3.1415926f * 330.0f * static_cast<float>(b * 256 + i) / 44100.0f);
            tmp.setSample(0, i, s);
            tmp.setSample(1, i, s);
        }
        h.proc.processBlock(tmp, midi);
    }
    h.setBool("rev_freeze", true);
    double frozenRms = 0.0;
    for (int b = 0; b < 200; ++b)
    {
        juce::AudioBuffer<float> tmp(2, 256);
        tmp.clear();
        h.proc.processBlock(tmp, midi);
        if (b >= 150) frozenRms += h.rmsOf(tmp, 0, 256);
    }
    frozenRms /= 50.0;
    if (frozenRms > 1e-3)
        pass("SPUCNT.bit7 FREEZE holds tail indefinitely (RMS=" + std::to_string(frozenRms) + ")");
    else
        fail("FREEZE did not hold tail (RMS=" + std::to_string(frozenRms) + ")");
}

void suite4_blocksAndFuzz()
{
    std::printf("[Suite 4] ADPCM, VxPitch/PMON, Noise, ADSR/Sweep, raw-reg fuzz & double\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 0.0f); // isolate pre-reverb blocks
    juce::MidiBuffer midi;

    // Noise generator must produce real energy with Follow=0
    h.setNorm("noise_mix", 0.8f);
    h.setNorm("noise_follow", 0.0f);
    h.setBool("noise_to_rev", false);
    h.setInt("noise_shift", 12);
    h.setInt("noise_step", 5);
    juce::AudioBuffer<float> nbuf(2, 4096);
    nbuf.clear();
    h.proc.processBlock(nbuf, midi);
    const double nRms = h.rmsOf(nbuf, 0, 4096);
    if (h.checkFinite(nbuf, "noise") && nRms > 1e-2)
        pass("16-bit LFSR noise active (RMS=" + std::to_string(nRms) + ")");
    else
        fail("Noise generator silent or non-finite");

    // ADPCM crunch + VxPitch + PMON + Sign Glitch + ADSR + Sweep
    h.setDefaults();
    h.setBool("adpcm_on", true);
    h.setNorm("adpcm_amt", 1.0f);
    h.setInt("vx_pitch", 0x0800);
    h.setBool("gauss_on", true);
    h.setNorm("pmon_amt", 0.7f);
    h.setBool("pmon_glitch", true);
    h.setBool("env_on", true);
    h.setBool("env_exp", true);
    h.setBool("env_hold", true);
    h.setNorm("sweep_amt", 0.9f);
    h.setNorm("mix", 0.5f);
    h.setBool("rev_iir_bug", true);
    h.setInt("vIIR", -32768);
    h.setBool("rev_wrap_glitch", true);
    h.setNorm("rev_size", 1.0f);
    h.setBool("mono_tv", true);

    bool fxOk = true;
    for (int chCount : { 1, 2 })
    {
        for (int bs : { 1, 7, 64, 513, 2048 })
        {
            h.configure(48000.0, bs, chCount);
            juce::AudioBuffer<float> bf(chCount, bs);
            for (int c = 0; c < chCount; ++c)
                for (int i = 0; i < bs; ++i)
                    bf.setSample(c, i, 0.5f * std::sin(0.05f * static_cast<float>(i)));
            h.proc.processBlock(bf, midi);
            if (!h.checkFinite(bf, "fx float")) fxOk = false;

            juce::AudioBuffer<double> bd(chCount, bs);
            for (int c = 0; c < chCount; ++c)
                for (int i = 0; i < bs; ++i)
                    bd.setSample(c, i, 0.5 * std::sin(0.05 * static_cast<double>(i)));
            h.proc.processBlock(bd, midi);
            if (!h.checkFinite(bd, "fx double")) fxOk = false;
        }
    }
    if (fxOk)
        pass("All SPU blocks + vIIR bug + wrap glitch clean (mono/stereo, float/double, odd blocks)");

    // Hostile extreme raw register boundaries (mBASE=0, mBASE=0xFFFF, all offsets max, size=3.0x)
    h.configure(96000.0, 256, 2);
    for (int mbaseVal : { 0, 0xFFFF })
    {
        h.setInt("mBASE", mbaseVal);
        h.setInt("dAPF1", 0x0FFF);
        h.setInt("dAPF2", 0x0FFF);
        h.setInt("mLSAME", 0x3FFF);
        h.setInt("mRSAME", 0x3FFF);
        h.setInt("mLCOMB1", 0x3FFF);
        h.setInt("mRCOMB4", 0x3FFF);
        h.setInt("mLAPF2", 0x3FFF);
        h.setInt("vWALL", -32768);
        h.setInt("vIIR", -32768);
        h.setInt("vCOMB1", 32767);
        h.setInt("vCOMB2", -32768);
        h.setInt("vAPF1", 32767);
        h.setInt("vAPF2", -32768);
        h.setNorm("rev_size", 1.0f); // 3.00x!
        h.setChoice("rev_bits", 2, 3); // FLOAT headroom
        h.setBool("rev_iir_bug", true);
        h.setBool("rev_wrap_glitch", true);
        h.setNorm("mix", 1.0f);
        juce::AudioBuffer<float> buf;
        h.processImpulse(buf, 8192, 1.0f);
        if (!h.checkFinite(buf, "extreme mBASE"))
            fail("extreme mBASE failed finite check");
    }
    pass("Extreme raw register fuzz (mBASE=0/FFFF, max offsets, 3.0x RAM, float) clean under ASan+UBSan");
}

void suite5_postSpuShapingAndSpace()
{
    std::printf("[Suite 5] Post-SPU shaping (Pre-Delay, Decay 200%%, Size 8x, LP/HP, Width, Diff, Mod)\n");
    Host h;
    juce::MidiBuffer midi;

    // 1) Pre-Delay = 250 ms shifts wet onset cleanly past 200 ms
    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 1.0f);
    h.setNorm("rev_pre_delay", 1.0f); // 250 ms
    juce::AudioBuffer<float> pdBuf;
    h.processImpulse(pdBuf, 44100, 0.8f);
    const double earlyRms = h.rmsOf(pdBuf, 0, static_cast<int>(0.22 * 44100.0));
    const double lateRms = h.rmsOf(pdBuf, static_cast<int>(0.26 * 44100.0), static_cast<int>(0.45 * 44100.0));
    if (earlyRms < 1e-5 && lateRms > 1e-4)
        pass("Pre-Delay 250 ms cleanly delays wet onset (early=" + std::to_string(earlyRms) + ", late=" + std::to_string(lateRms) + ")");
    else
        fail("Pre-Delay onset check failed (early=" + std::to_string(earlyRms) + ", late=" + std::to_string(lateRms) + ")");

    // 2) Decay 200% turns one-shot Delay (vWALL=0) into looping outer-space echo
    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.proc.loadHardwarePreset(8); // Delay (one-shot!)
    h.setNorm("mix", 1.0f);
    h.setNorm("rev_decay", 0.5f); // 100% (exact one-shot)
    juce::AudioBuffer<float> d100;
    h.processImpulse(d100, 44100 * 3, 0.8f);
    const double oneShotLate = h.rmsOf(d100, static_cast<int>(1.6 * 44100), 44100);

    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.proc.loadHardwarePreset(8);
    h.setNorm("mix", 1.0f);
    h.setNorm("rev_decay", 1.0f); // 200% (beyond HW!)
    juce::AudioBuffer<float> d200;
    h.processImpulse(d200, 44100 * 3, 0.8f);
    const double loopLate = h.rmsOf(d200, static_cast<int>(1.6 * 44100), 44100);
    if (oneShotLate < 1e-5 && loopLate > 1e-4)
        pass("DECAY 200% turns one-shot Delay into endless echo (100%=" + std::to_string(oneShotLate) + ", 200%=" + std::to_string(loopLate) + ")");
    else
        fail("DECAY 200% on Delay failed (100%=" + std::to_string(oneShotLate) + ", 200%=" + std::to_string(loopLate) + ")");

    // 3) Low-Cut & Damping post-reverb EQ
    auto measureWetSine = [&](double freqHz, float lcNorm, float dampNorm) -> double
    {
        h.configure(44100.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        h.setNorm("rev_lowcut", lcNorm);
        h.setNorm("rev_damping", dampNorm);
        double rms = 0.0;
        for (int b = 0; b < 60; ++b)
        {
            juce::AudioBuffer<float> tmp(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.5f * std::sin(2.0f * 3.14159265f * static_cast<float>(freqHz) * static_cast<float>(b * 256 + i) / 44100.0f);
                tmp.setSample(0, i, s);
                tmp.setSample(1, i, s);
            }
            h.proc.processBlock(tmp, midi);
            if (b >= 40) rms += h.rmsOf(tmp, 0, 256);
        }
        return rms / 20.0;
    };
    const double lowOff = measureWetSine(60.0, 0.0f, 1.0f);
    const double lowCut = measureWetSine(60.0, 1.0f, 1.0f); // 600 Hz HPF
    const double hiOff  = measureWetSine(8000.0, 0.0f, 1.0f);
    const double hiCut  = measureWetSine(8000.0, 0.0f, 0.0f); // 800 Hz LPF
    if (lowCut < lowOff * 0.15 && hiCut < hiOff * 0.15)
        pass("Post-reverb Low-Cut & Damping strongly attenuate target bands");
    else
        fail("Post-reverb EQ weak (low " + std::to_string(lowCut) + "/" + std::to_string(lowOff)
             + ", hi " + std::to_string(hiCut) + "/" + std::to_string(hiOff) + ")");

    // 4) Width 0% collapses stereo wet tail to mono; Width 200% widens it
    auto measureStereoDiff = [&](float widthNorm) -> double
    {
        h.configure(44100.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        h.setNorm("rev_width", widthNorm);
        h.setNorm("rev_skew", 0.7f);
        double diff = 0.0;
        for (int b = 0; b < 50; ++b)
        {
            juce::AudioBuffer<float> tmp(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                tmp.setSample(0, i, b == 0 && i == 0 ? 0.8f : 0.0f);
                tmp.setSample(1, i, 0.0f);
            }
            h.proc.processBlock(tmp, midi);
            for (int i = 0; i < 256; ++i)
                diff += std::abs(tmp.getSample(0, i) - tmp.getSample(1, i));
        }
        return diff;
    };
    const double w0 = measureStereoDiff(0.0f);
    const double w1 = measureStereoDiff(0.5f);
    const double w2 = measureStereoDiff(1.0f);
    if (w0 < 1e-4 && w1 > 0.1 && w2 > w1 * 1.95)
        pass("Post-reverb M/S Width collapses to mono at 0% and widens cleanly at 200%");
    else
        fail("Width check failed (w0=" + std::to_string(w0) + ", w1=" + std::to_string(w1) + ", w2=" + std::to_string(w2) + ")");

    // 5) Outer-space stress: SIZE=8.0x + DECAY=200% + DIFFUSION=100% + MOD=100% across 44.1..192 kHz
    bool spaceOk = true;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        h.configure(sr, 256, 2);
        h.setDefaults();
        h.proc.loadHardwarePreset(6); // Space Echo
        h.setNorm("rev_size", 1.0f);      // 8.00x!
        h.setNorm("rev_decay", 1.0f);     // 200%!
        h.setNorm("rev_diffusion", 1.0f);
        h.setNorm("rev_mod_rate", 1.0f);  // 5 Hz
        h.setNorm("rev_mod_depth", 1.0f);
        h.setNorm("rev_lowcut", 0.35f);
        h.setNorm("rev_damping", 0.65f);
        h.setNorm("rev_width", 0.9f);
        h.setNorm("mix", 1.0f);
        juce::AudioBuffer<float> buf;
        h.processImpulse(buf, 8192, 0.8f);
        if (!h.checkFinite(buf, "outer-space 8x")) spaceOk = false;
    }
    if (spaceOk)
        pass("Outer-space stress (8.0x RAM, 200% Decay, 100% Diff/Mod, 44.1..192 kHz) clean under ASan+UBSan");
}

void suite6_flStudioFixes()
{
    std::printf("[Suite 6] FL Studio fixes (ADPCM crunch & headroom, musical ADSR/Retrig, vCOMB1..4, size smooth, DC block)\n");
    Host h;
    juce::MidiBuffer midi;

    // 1) ADPCM ON with default AMT=100% must audibly change signal; CR 0..12 must never mute!
    auto runAdpcm = [&](bool on, int shiftIdx, int filterIdx, double& outRms, double& diffRms)
    {
        h.configure(44100.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 0.0f);
        h.setBool("gauss_on", false);
        h.setBool("adpcm_on", on);
        if (shiftIdx >= 0) h.setInt("adpcm_shift", shiftIdx);
        if (filterIdx >= 0) h.setChoice("adpcm_filter", filterIdx, 6);
        double so = 0.0, sd = 0.0;
        int cnt = 0;
        for (int b = 0; b < 40; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float t = static_cast<float>(b * 256 + i) / 44100.0f;
                const float s = 0.35f * std::sin(2.0f * 3.14159265f * 440.0f * t)
                              + 0.20f * std::sin(2.0f * 3.14159265f * 1730.0f * t);
                buf.setSample(0, i, s);
                buf.setSample(1, i, s);
            }
            juce::AudioBuffer<float> dry;
            dry.makeCopyOf(buf);
            h.proc.processBlock(buf, midi);
            if (b >= 10)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const double y = buf.getSample(0, i);
                    const double d = y - dry.getSample(0, i);
                    so += y * y;
                    sd += d * d;
                    ++cnt;
                }
            }
        }
        outRms = std::sqrt(so / cnt);
        diffRms = std::sqrt(sd / cnt);
    };

    double rmsOff = 0, diffOff = 0, rmsAuto = 0, diffAuto = 0, rmsCr6 = 0, diffCr6 = 0, rmsCr12 = 0, diffCr12 = 0;
    runAdpcm(false, 0, 0, rmsOff, diffOff);
    runAdpcm(true, 0, 0, rmsAuto, diffAuto);
    runAdpcm(true, 7, 1, rmsCr6, diffCr6);   // CR 6, F0
    runAdpcm(true, 13, 1, rmsCr12, diffCr12); // CR 12, F0
    if (diffOff < 1e-6 && diffAuto > 0.001 && diffCr6 > diffAuto && diffCr12 > diffCr6
        && rmsCr6 > 0.15 && rmsCr12 > 0.15)
    {
        pass("ADPCM default AMT=100% active & CR 0..12 monotonically crunch without muting (diff auto="
             + std::to_string(diffAuto) + ", cr6=" + std::to_string(diffCr6)
             + ", cr12=" + std::to_string(diffCr12) + ", rms12=" + std::to_string(rmsCr12) + ")");
    }
    else
    {
        fail("ADPCM check failed (diffOff=" + std::to_string(diffOff) + ", diffAuto=" + std::to_string(diffAuto)
             + ", diffCr6=" + std::to_string(diffCr6) + ", diffCr12=" + std::to_string(diffCr12)
             + ", rmsCr6=" + std::to_string(rmsCr6) + ", rmsCr12=" + std::to_string(rmsCr12) + ")");
    }

    // 2) ENV musical timing (default ATK=8 ramps visibly over ~80 ms) + transient retrigger
    h.configure(44100.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 0.0f);
    h.setBool("gauss_on", false);
    h.setBool("env_on", true);
    h.setInt("env_atk", 8);  // ~86 ms
    h.setInt("env_dec", 5);  // ~275 ms
    h.setInt("env_sus", 6);  // ~44%
    h.setInt("env_rel", 12); // ~425 ms
    double earlyEnv = 0.0, midEnv = 0.0, lateEnv = 0.0;
    for (int b = 0; b < 120; ++b)
    {
        juce::AudioBuffer<float> buf(2, 256);
        for (int i = 0; i < 256; ++i)
        {
            const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 44100.0f);
            buf.setSample(0, i, s);
            buf.setSample(1, i, s);
        }
        h.proc.processBlock(buf, midi);
        const double r = h.rmsOf(buf, 0, 256);
        if (b == 2) earlyEnv = r;   // ~12 ms into attack
        if (b == 16) midEnv = r;    // ~93 ms near peak
        if (b == 110) lateEnv = r;  // ~640 ms settled near sustain
    }
    if (earlyEnv < midEnv * 0.45 && midEnv > lateEnv * 1.4 && lateEnv > 0.10)
    {
        pass("ADSR musical Attack->Decay->Sustain confirmed (early=" + std::to_string(earlyEnv)
             + ", peak=" + std::to_string(midEnv) + ", sus=" + std::to_string(lateEnv) + ")");
    }
    else
    {
        fail("ADSR timing check failed (early=" + std::to_string(earlyEnv)
             + ", peak=" + std::to_string(midEnv) + ", sus=" + std::to_string(lateEnv) + ")");
    }

    // 2b) Transient retrigger during continuous audio
    double preRetrig = 0.0, postRetrig = 0.0;
    for (int b = 0; b < 40; ++b)
    {
        juce::AudioBuffer<float> buf(2, 256);
        const float amp = (b == 10) ? 0.95f : 0.25f; // sharp drum-like accent on continuous bed
        for (int i = 0; i < 256; ++i)
        {
            const float s = amp * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 44100.0f);
            buf.setSample(0, i, s);
            buf.setSample(1, i, s);
        }
        h.proc.processBlock(buf, midi);
        const double r = h.rmsOf(buf, 0, 256);
        if (b == 8) preRetrig = r;
        if (b == 24) postRetrig = r; // after attack ramp back up from sustain
    }
    if (postRetrig > preRetrig * 1.3)
        pass("ADSR transient retrigger animates on continuous audio (pre=" + std::to_string(preRetrig)
             + ", post=" + std::to_string(postRetrig) + ")");
    else
        fail("ADSR transient retrigger weak (pre=" + std::to_string(preRetrig)
             + ", post=" + std::to_string(postRetrig) + ")");

    // 3) Individual vCOMB1..4 verification + all zero = silence
    auto hallNoiseRms = [&](const std::string& zeroId) -> double
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        if (zeroId == "ALL") { h.setInt("vCOMB1", 0); h.setInt("vCOMB2", 0); h.setInt("vCOMB3", 0); h.setInt("vCOMB4", 0); }
        else if (!zeroId.empty()) h.setInt(zeroId, 0);
        uint32_t seed = 0xCAFEBABEu;
        double sum = 0.0;
        int cnt = 0;
        for (int b = 0; b < 220; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
                const float s = (static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f) * 0.25f;
                buf.setSample(0, i, s);
                buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 140)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const double y = buf.getSample(0, i);
                    sum += y * y;
                    ++cnt;
                }
            }
        }
        return std::sqrt(sum / cnt);
    };
    const double hallBase = hallNoiseRms("");
    const double c1 = hallNoiseRms("vCOMB1");
    const double c2 = hallNoiseRms("vCOMB2");
    const double c3 = hallNoiseRms("vCOMB3");
    const double c4 = hallNoiseRms("vCOMB4");
    const double cAll = hallNoiseRms("ALL");
    if (c1 < hallBase && c2 < hallBase && c3 < hallBase && c4 < hallBase && cAll < 1e-6)
        pass("All 4 vCOMB taps contribute independently and mute cleanly when all zeroed (base="
             + std::to_string(hallBase) + ", all0=" + std::to_string(cAll) + ")");
    else
        fail("vCOMB tap check failed");

    // 4) DC blocker stops vIIR=-32768 (bug off) from pinning DC offset
    h.configure(48000.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 1.0f);
    h.setInt("vIIR", -32768);
    h.setBool("rev_iir_bug", false);
    double dcSum = 0.0; int dcCnt = 0;
    for (int b = 0; b < 350; ++b)
    {
        juce::AudioBuffer<float> buf(2, 256);
        buf.clear();
        if (b < 10) for (int i = 0; i < 256; ++i)
        {
            const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
            buf.setSample(0, i, s); buf.setSample(1, i, s);
        }
        h.proc.processBlock(buf, midi);
        if (b >= 100) for (int i = 0; i < 256; ++i) { dcSum += buf.getSample(0, i); ++dcCnt; }
    }
    const double avgDc = std::abs(dcSum / dcCnt);
    if (avgDc < 0.01)
        pass("Post-tank DC blocker keeps vIIR=-8000h DC near zero (|DC|=" + std::to_string(avgDc) + ")");
    else
        fail("Post-tank DC blocker weak (|DC|=" + std::to_string(avgDc) + ")");

    // 5) Live rev_size sweep stays finite & smooth
    h.configure(48000.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 1.0f);
    double maxDelta = 0.0, prev = 0.0;
    bool sweepFinite = true;
    for (int b = 0; b < 200; ++b)
    {
        h.setNorm("rev_size", static_cast<float>(b) / 199.0f);
        juce::AudioBuffer<float> buf(2, 256);
        for (int i = 0; i < 256; ++i)
        {
            const float s = 0.4f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
            buf.setSample(0, i, s); buf.setSample(1, i, s);
        }
        h.proc.processBlock(buf, midi);
        if (!h.checkFinite(buf, "size sweep")) sweepFinite = false;
        for (int i = 0; i < 256; ++i)
        {
            const double y = buf.getSample(0, i);
            maxDelta = std::max(maxDelta, std::abs(y - prev));
            prev = y;
        }
    }
    if (sweepFinite && maxDelta < 0.35)
        pass("Live rev_size sweep 0.1x->8.0x smooth & finite (maxDelta=" + std::to_string(maxDelta) + ")");
    else
        fail("Live rev_size sweep unstable or clicky (maxDelta=" + std::to_string(maxDelta) + ")");

    // 6) Musical band-limited chord wet RMS consistency across 44.1 / 48 / 96 kHz
    auto hallChordAtSr = [&](double sr) -> double
    {
        h.configure(sr, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        double sum = 0.0; int cnt = 0;
        const int blocks = static_cast<int>(sr * 1.5 / 256.0);
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const double t = static_cast<double>(b * 256 + i) / sr;
                const float s = static_cast<float>(
                    0.12 * std::sin(2.0 * 3.1415926535 * 220.0 * t)
                    + 0.12 * std::sin(2.0 * 3.1415926535 * 440.0 * t)
                    + 0.10 * std::sin(2.0 * 3.1415926535 * 880.0 * t)
                    + 0.08 * std::sin(2.0 * 3.1415926535 * 1760.0 * t));
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= blocks * 2 / 3) for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); sum += y * y; ++cnt; }
        }
        return std::sqrt(sum / cnt);
    };
    const double r44 = hallChordAtSr(44100.0);
    const double r48 = hallChordAtSr(48000.0);
    const double r96 = hallChordAtSr(96000.0);
    if (std::abs(r48 - r44) < r44 * 0.25 && std::abs(r96 - r44) < r44 * 0.25)
        pass("Musical Hall wet level consistent across 44.1/48/96 kHz (44.1="
             + std::to_string(r44) + ", 48=" + std::to_string(r48) + ", 96=" + std::to_string(r96) + ")");
    else
        fail("Sample rate Hall wet mismatch (44.1=" + std::to_string(r44)
             + ", 48=" + std::to_string(r48) + ", 96=" + std::to_string(r96) + ")");
}

void suite7_apfSafetyAndSmoothSwitching()
{
    std::printf("[Suite 7] APF isolation (no runaway RAM loop) & click-free switching\n");
    Host h;
    juce::MidiBuffer midi;

    // 1) Sweep dangerous dAPF1/dAPF2 + vAPF1/vAPF2 combos including the exact Hall dAPF1=0x0350 killer case!
    struct Case { const char* label; int preset; int d1; int d2; int v1; int v2; int bits; bool extremeLongEcho; };
    const Case cases[] = {
        { "Hall dAPF1=0x0350 (old loop!)",  4, 0x0350, 0x0139,  0x6000,  0x5C00, 0, false },
        { "Hall dAPF1=0x034C (exact hit!)", 4, 0x034C, 0x0139,  0x6000,  0x5C00, 2, false },
        { "Hall dAPF1=0x0FFF vAPF1=+32767", 4, 0x0FFF, 0x0139,  32767,   0x5C00, 0, true  },
        { "Hall dAPF2=0x0FFF vAPF2=-32768", 4, 0x01A5, 0x0FFF,  0x6000, -32768,  0, true  },
        { "Hall max APF in FLOAT",          4, 0x0FFF, 0x0FFF, -32768,   32767,  2, true  },
        { "Hall dAPF1=0 dAPF2=0 (bypass)",  4, 0x0000, 0x0000,  32767,  -32768,  0, false },
        { "Room max APF",                   0, 0x0FFF, 0x0FFF,  32767,  -32768,  0, true  },
        { "Studio Small max APF",           1, 0x0FFF, 0x0FFF,  32767,  -32768,  0, true  },
        { "Space Echo max APF",             6, 0x0FFF, 0x0FFF,  32767,   32767,  2, true  },
    };

    bool apfOk = true;
    for (const auto& c : cases)
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.proc.loadHardwarePreset(c.preset);
        h.setNorm("mix", 1.0f);
        h.setChoice("rev_bits", c.bits, 3);
        h.setInt("dAPF1", c.d1);
        h.setInt("dAPF2", c.d2);
        h.setInt("vAPF1", c.v1);
        h.setInt("vAPF2", c.v2);

        const int secs = c.extremeLongEcho ? 20 : 6;
        const int total = 48000 * secs / 256;
        double maxPk = 0.0, wEarly = 0.0, wMid = 0.0, wLate = 0.0;
        for (int b = 0; b < total; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            buf.clear();
            if (b < 20)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                    buf.setSample(0, i, s);
                    buf.setSample(1, i, s);
                }
            }
            h.proc.processBlock(buf, midi);
            if (!h.checkFinite(buf, c.label)) apfOk = false;
            double bp = 0.0;
            for (int i = 0; i < 256; ++i)
                bp = std::max(bp, static_cast<double>(std::abs(buf.getSample(0, i))));
            maxPk = std::max(maxPk, bp);
            const double t = static_cast<double>(b * 256) / 48000.0;
            if (!c.extremeLongEcho)
            {
                if (t >= 5.5) wLate = std::max(wLate, bp);
            }
            else
            {
                if (t >= 0.5 && t < 9.0) wEarly = std::max(wEarly, bp);
                if (t >= 9.0 && t < 14.0) wMid = std::max(wMid, bp);
                if (t >= 14.0) wLate = std::max(wLate, bp);
            }
        }
        if (maxPk > 1.5)
        {
            fail(std::string("APF blow-up in ") + c.label + " (max=" + std::to_string(maxPk) + ")");
            apfOk = false;
        }
        else if (!c.extremeLongEcho && wLate > 0.005)
        {
            fail(std::string("APF runaway loop in ") + c.label + " (tail@6s=" + std::to_string(wLate) + ")");
            apfOk = false;
        }
        else if (c.extremeLongEcho && !(wLate < wMid * 0.85 && wLate < wEarly * 0.35))
        {
            fail(std::string("APF max-delay not decaying cleanly in ") + c.label
                 + " (0.5-9s=" + std::to_string(wEarly) + ", 9-14s=" + std::to_string(wMid)
                 + ", 14-20s=" + std::to_string(wLate) + ")");
            apfOk = false;
        }
    }
    if (apfOk)
        pass("All 9 extreme dAPF1/2 & vAPF1/2 cases (incl. Hall dAPF1=0x0350/0x034C FLOAT & 0x0FFF echoes) stay bounded & decay cleanly");

    // Verify WRAP GLT intentionally restores shared-RAM glitch behavior (stays finite & nonzero)
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.proc.loadHardwarePreset(4);
        h.setNorm("mix", 1.0f);
        h.setBool("rev_wrap_glitch", true);
        h.setInt("dAPF1", 0x0350);
        double latePk = 0.0;
        for (int b = 0; b < 48000 * 3 / 256; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256); buf.clear();
            if (b < 20)
                for (int i = 0; i < 256; ++i)
                {
                    const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                    buf.setSample(0, i, s); buf.setSample(1, i, s);
                }
            h.proc.processBlock(buf, midi);
            h.checkFinite(buf, "WRAP GLT Hall 0x0350");
            if (b >= 48000 * 2 / 256)
                for (int i = 0; i < 256; ++i)
                    latePk = std::max(latePk, static_cast<double>(std::abs(buf.getSample(0, i))));
        }
        if (latePk > 0.05)
            pass("WRAP GLT intentionally preserves raw shared-RAM APF collision glitch (tail@2-3s=" + std::to_string(latePk) + ")");
        else
            fail("WRAP GLT lost raw shared-RAM collision behavior (tail=" + std::to_string(latePk) + ")");
    }

    // 2) Live click-free switching test across knobs, registers, preset loads & mode buttons
    auto measureSwitchJump = [&](const char* label, std::function<void()> change) -> double
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        double maxJump = 0.0, prev = 0.0;
        for (int b = 0; b < 80; ++b)
        {
            if (b == 40) change();
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s);
                buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 39 && b <= 45)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const double y = buf.getSample(0, i);
                    maxJump = std::max(maxJump, std::abs(y - prev));
                    prev = y;
                }
            }
            else
            {
                prev = buf.getSample(0, 255);
            }
        }
        std::printf("    switch %-26s maxJump=%.4f\n", label, maxJump);
        return maxJump;
    };

    const double jDapf   = measureSwitchJump("dAPF1 1A5 -> 800",        [&] { h.setInt("dAPF1", 0x0800); });
    const double jVapf   = measureSwitchJump("vAPF1 6000 -> -6000",     [&] { h.setInt("vAPF1", -0x6000); });
    const double jComb   = measureSwitchJump("vCOMB1 5000 -> 0",        [&] { h.setInt("vCOMB1", 0); });
    const double jLout   = measureSwitchJump("vLOUT 6000 -> 0",         [&] { h.setInt("vLOUT", 0); });
    const double jPreset = measureSwitchJump("Preset Hall->Space Echo", [&] { h.proc.loadHardwarePreset(6); });
    const double jRoom   = measureSwitchJump("Preset Hall->Room",       [&] { h.proc.loadHardwarePreset(0); });
    const double jClock  = measureSwitchJump("rev_clock 22k -> FULL",   [&] { h.setChoice("rev_clock", 2, 3); });
    const double jFreeze = measureSwitchJump("rev_freeze OFF -> ON",    [&] { h.setBool("rev_freeze", true); });
    const double jMono   = measureSwitchJump("mono_tv OFF -> ON",       [&] { h.setBool("mono_tv", true); });
    const double jOffset = measureSwitchJump("mLSAME 11C0 -> 0800",     [&] { h.setInt("mLSAME", 0x0800); });

    const double worst = std::max({ jDapf, jVapf, jComb, jLout, jPreset, jRoom, jClock, jFreeze, jMono, jOffset });
    if (worst < 0.025)
        pass("All live knob/preset/mode switches click-free (worst sample jump=" + std::to_string(worst) + ")");
    else
        fail("Live switching still shows a click (worst jump=" + std::to_string(worst) + ")");
}

} // namespace

int main()
{
    std::printf("=== PSXVerb Headless ASan+UBSan Test Suite ===\n");
    suite1_tables();
    suite2_paramsAndState();
    suite3_presetsAndClocks();
    suite4_blocksAndFuzz();
    suite5_postSpuShapingAndSpace();
    suite6_flStudioFixes();
    suite7_apfSafetyAndSmoothSwitching();
    std::printf("=== Result: %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
