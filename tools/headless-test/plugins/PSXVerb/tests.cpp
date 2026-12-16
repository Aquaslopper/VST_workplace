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

    void setFloat(const std::string& id, float val)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail("missing param: " + id); return; }
        if (auto* pf = dynamic_cast<juce::AudioParameterFloat*>(it->second))
            pf->setValueNotifyingHost(pf->convertTo0to1(juce::jlimit(pf->range.start, pf->range.end, val)));
        else
            fail("not a float param: " + id);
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

    if (h.proc.getActivePreset() == psxspu::kDefaultPresetIndex)
        pass("Default state matches Hall hardware preset (index 4)");
    else
        fail("Default state did not match Hall preset");

    bool allDetected = true;
    for (int i = 0; i < 10; ++i)
    {
        h.proc.loadHardwarePreset(i);
        const auto& pr = psxspu::kReverbPresets[static_cast<size_t>(i)];
        const auto* pfViir = dynamic_cast<juce::AudioParameterFloat*>(h.byId.at("vIIR"));
        const float expectedViir = juce::jlimit(0.05f, 1.0f,
            static_cast<float>(psxspu::regSigned(pr.regs[psxspu::R_vIIR])) / 32768.0f);
        if (h.proc.getActivePreset() != i || !pfViir || std::abs(pfViir->get() - expectedViir) > 0.005f)
        {
            fail("loadHardwarePreset mismatch at " + std::to_string(i));
            allDetected = false;
        }
    }
    if (allDetected)
        pass("All 10 hardware presets load & update active preset + visible reverb regs");

    // Verify internal RAM offsets, comb tap gains, tank trims, and removed controls stay unexposed
    const char* hiddenRegs[] {
        "mBASE", "mLSAME", "mRSAME", "mLCOMB1", "mRCOMB1", "mLCOMB2", "mRCOMB2",
        "dLSAME", "dRSAME", "mLDIFF", "mRDIFF", "mLCOMB3", "mRCOMB3", "mLCOMB4", "mRCOMB4",
        "dLDIFF", "dRDIFF", "mLAPF1", "mRAPF1", "mLAPF2", "mRAPF2",
        "vCOMB1", "vCOMB2", "vCOMB3", "vCOMB4", "vLIN", "vRIN", "vLOUT", "vROUT",
        "adpcm_filter", "rev_iir_bug"
    };
    bool anyExposed = false;
    for (const char* name : hiddenRegs)
    {
        if (h.byId.count(name) != 0)
        {
            fail(std::string("Hidden/removed register exposed: ") + name);
            anyExposed = true;
        }
    }
    if (!anyExposed && h.proc.getParameters().size() == 55
        && h.proc.getParameterTree().getSubgroups(false).size() == 7)
        pass("Internal/removed params stay unexposed; 55 params organized in 7 groups");
    else
        fail("Hidden register exposure or parameter count/group mismatch");

    // Mutate preset + visible regs and round-trip state blob (simulating PresetBar save/load)
    h.proc.loadHardwarePreset(6); // Space Echo
    h.setFloat("vIIR", 0.32f);
    h.setFloat("comb_time1", 123.0f);
    h.setNorm("adpcm_clamp", 0.65f);
    h.setFloat("in_l", 0.5f);
    h.setFloat("out_r", 2.0f);
    h.setNorm("mix", 0.77f);
    h.setBool("rev_freeze", true);
    h.setInt("noise_step", 13);
    h.setBool("noise_ext", true);

    juce::MemoryBlock blob;
    h.proc.getStateInformation(blob);

    Host h2;
    h2.setDefaults();
    h2.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

    if (std::abs(h2.byId["vIIR"]->getValue() - h.byId["vIIR"]->getValue()) < 1e-4f
        && std::abs(h2.byId["comb_time1"]->getValue() - h.byId["comb_time1"]->getValue()) < 1e-4f
        && std::abs(h2.byId["adpcm_clamp"]->getValue() - h.byId["adpcm_clamp"]->getValue()) < 1e-4f
        && std::abs(h2.byId["in_l"]->getValue() - h.byId["in_l"]->getValue()) < 1e-4f
        && std::abs(h2.byId["out_r"]->getValue() - h.byId["out_r"]->getValue()) < 1e-4f
        && std::abs(h2.byId["mix"]->getValue() - h.byId["mix"]->getValue()) < 1e-4f
        && h2.byId["rev_freeze"]->getValue() > 0.5f
        && h2.byId["noise_step"]->getValue() == h.byId["noise_step"]->getValue()
        && h2.proc.getActivePreset() == 6)
        pass("State save/restore preserves active preset & custom register tweaks");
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
    h.setFloat("vIIR", 0.05f);
    h.setNorm("adpcm_clamp", 0.8f);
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

    // Hostile extreme exposed register boundaries across smallest/largest presets at 96 kHz
    h.configure(96000.0, 256, 2);
    for (int presetIdx : { 1, 7, 9 })
    {
        h.proc.loadHardwarePreset(presetIdx);
        h.setFloat("dAPF1", 200.0f);
        h.setFloat("dAPF2", 200.0f);
        h.setFloat("vWALL", -0.88f);
        h.setFloat("vIIR", 0.05f);
        h.setFloat("comb_time1", 800.0f);
        h.setFloat("comb_time2", 0.5f);
        h.setFloat("vAPF1", 0.84f);
        h.setFloat("vAPF2", -0.84f);
        h.setNorm("rev_size", 1.0f);
        h.setChoice("rev_bits", 2, 3);
        h.setBool("rev_wrap_glitch", true);
        h.setNorm("mix", 1.0f);
        juce::AudioBuffer<float> buf;
        h.processImpulse(buf, 8192, 1.0f);
        if (!h.checkFinite(buf, "extreme preset"))
            fail("extreme preset failed finite check");
    }
    pass("Extreme register fuzz across presets (max APF, 8x RAM, float) clean under ASan+UBSan");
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
        (void)filterIdx;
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

    // 3) Individual C1..C4 TIME taps move independently without muting
    auto hallTapBuf = [&](const std::string& id, float msVal) -> std::vector<float>
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        if (!id.empty()) h.setFloat(id, msVal);
        std::vector<float> out;
        for (int b = 0; b < 80; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256); buf.clear();
            if (b == 0) { buf.setSample(0, 0, 0.8f); buf.setSample(1, 0, 0.8f); }
            h.proc.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    auto vecDiff = [](const std::vector<float>& a, const std::vector<float>& b)
    {
        double s = 0.0;
        for (size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
        return std::sqrt(s / static_cast<double>(a.size()));
    };
    const auto baseTap = hallTapBuf("", 0.0f);
    const double d1 = vecDiff(baseTap, hallTapBuf("comb_time1", 120.0f));
    const double d2 = vecDiff(baseTap, hallTapBuf("comb_time2", 80.0f));
    const double d3 = vecDiff(baseTap, hallTapBuf("comb_time3", 200.0f));
    const double d4 = vecDiff(baseTap, hallTapBuf("comb_time4", 60.0f));
    if (d1 > 1e-4 && d2 > 1e-4 && d3 > 1e-4 && d4 > 1e-4)
        pass("All 4 C1..C4 TIME knobs shift reflections independently (diffs="
             + std::to_string(d1) + ", " + std::to_string(d2) + ", " + std::to_string(d3) + ", " + std::to_string(d4) + ")");
    else
        fail("C1..C4 TIME tap check failed");

    // 4) DC blocker keeps output near zero at minimum TANK TONE (5%)
    h.configure(48000.0, 256, 2);
    h.setDefaults();
    h.setNorm("mix", 1.0f);
    h.setFloat("vIIR", 0.05f);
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

    // 1) Sweep dAPF1/dAPF2 + vAPF1/vAPF2 combos including Hall 153.8 ms (0x0350) & max 200 ms / +-84%
    struct Case { const char* label; int preset; float d1; float d2; float v1; float v2; int bits; bool extremeLongEcho; };
    const Case cases[] = {
        { "Hall dAPF1=153.8ms (0x0350)",  4, 153.8f,  56.8f,  0.75f,  0.72f, 0, false },
        { "Hall dAPF1=153.1ms (0x034C)",  4, 153.1f,  56.8f,  0.75f,  0.72f, 2, false },
        { "Hall dAPF1=200ms vAPF1=+84%",  4, 200.0f,  56.8f,  0.84f,  0.72f, 0, true  },
        { "Hall dAPF2=200ms vAPF2=-84%",  4,  76.4f, 200.0f,  0.75f, -0.84f, 0, true  },
        { "Hall max APF in FLOAT",        4, 200.0f, 200.0f, -0.84f,  0.84f, 2, true  },
        { "Hall dAPF1=0 dAPF2=0 (bypass)",4,   0.0f,   0.0f,  0.84f, -0.84f, 0, false },
        { "Room max APF",                 0, 200.0f, 200.0f,  0.84f, -0.84f, 0, true  },
        { "Studio Small max APF",         1, 200.0f, 200.0f,  0.84f, -0.84f, 0, true  },
        { "Space Echo max APF",           6, 200.0f, 200.0f,  0.84f,  0.84f, 2, true  },
    };

    bool apfOk = true;
    for (const auto& c : cases)
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.proc.loadHardwarePreset(c.preset);
        h.setNorm("mix", 1.0f);
        h.setChoice("rev_bits", c.bits, 3);
        h.setFloat("dAPF1", c.d1);
        h.setFloat("dAPF2", c.d2);
        h.setFloat("vAPF1", c.v1);
        h.setFloat("vAPF2", c.v2);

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
        h.setFloat("dAPF1", 153.8f);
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

    // 2) Live click-free switching test across knobs, registers, preset loads & mode buttons.
    // Measure both max|dy| (bounded across louder steady-state phase sums like vAPF1=-6000)
    // and max|d2y| (second difference isolates genuine step/corner clicks from pure 440 Hz slopes).
    auto measureSwitchJump = [&](const char* label, std::function<void()> change) -> std::pair<double, double>
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        double maxJump = 0.0, maxAccel = 0.0, prev = 0.0, prevD = 0.0;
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
            if (b >= 39 && b <= 75)
            {
                for (int i = 0; i < 256; ++i)
                {
                    const double y = buf.getSample(0, i);
                    const double d = y - prev;
                    const double d2 = std::abs(d - prevD);
                    maxJump = std::max(maxJump, std::abs(d));
                    if (b >= 40) maxAccel = std::max(maxAccel, d2);
                    prev = y;
                    prevD = d;
                }
            }
            else
            {
                prev = buf.getSample(0, 255);
                prevD = buf.getSample(0, 255) - buf.getSample(0, 254);
            }
        }
        std::printf("    switch %-26s max|dy|=%.4f max|d2y|=%.4f\n", label, maxJump, maxAccel);
        return { maxJump, maxAccel };
    };

    const auto jDapf   = measureSwitchJump("dAPF1 76 -> 180 ms",      [&] { h.setFloat("dAPF1", 180.0f); });
    const auto jVapf   = measureSwitchJump("vAPF1 +75% -> -75%",      [&] { h.setFloat("vAPF1", -0.75f); });
    const auto jComb   = measureSwitchJump("comb_time1 45 -> 120 ms", [&] { h.setFloat("comb_time1", 120.0f); });
    const auto jLout   = measureSwitchJump("out_l 0 dB -> -inf dB",   [&] { h.setFloat("out_l", 0.0f); });
    const auto jPreset = measureSwitchJump("Preset Hall->Space Echo", [&] { h.proc.loadHardwarePreset(6); });
    const auto jRoom   = measureSwitchJump("Preset Hall->Room",       [&] { h.proc.loadHardwarePreset(0); });
    const auto jClock  = measureSwitchJump("rev_clock 22k -> FULL",   [&] { h.setChoice("rev_clock", 2, 3); });
    const auto jFreeze = measureSwitchJump("rev_freeze OFF -> ON",    [&] { h.setBool("rev_freeze", true); });
    const auto jMono   = measureSwitchJump("mono_tv OFF -> ON",       [&] { h.setBool("mono_tv", true); });
    const auto jAuto   = measureSwitchJump("rev_preset Hall->Space",  [&] { h.setChoice("rev_preset", 6, 10); });

    const double worstDy = std::max({ jDapf.first, jVapf.first, jComb.first, jLout.first, jPreset.first,
                                      jRoom.first, jClock.first, jFreeze.first, jMono.first, jAuto.first });
    const double worstD2 = std::max({ jDapf.second, jVapf.second, jComb.second, jLout.second, jPreset.second,
                                      jRoom.second, jClock.second, jFreeze.second, jMono.second, jAuto.second });
    if (worstDy < 0.030 && worstD2 < 0.015)
        pass("All live knob/preset/mode switches click-free (worst |dy|=" + std::to_string(worstDy)
             + ", |d2y|=" + std::to_string(worstD2) + ")");
    else
        fail("Live switching still shows a click (worst |dy|=" + std::to_string(worstDy)
             + ", |d2y|=" + std::to_string(worstD2) + ")");
}

void suite8_hearingSafetyAndControls()
{
    std::printf("[Suite 8] Hearing safety ceiling, VxPitch/PMON/SIGN!, NOISE FOLLOW, SWEEP & 11 LEDs\n");
    Host h;
    juce::MidiBuffer midi;

    // 1) All 10 presets under normal (0.25) / hot (0.90) chord and resonant 0.80 sine bursts
    bool safeOk = true;
    double globalMax = 0.0;
    for (int pi = 0; pi < 10; ++pi)
    {
        double worstPresetPk = 0.0;
        double chaosTail8s = 0.0;
        for (float amp : { 0.25f, 0.90f })
        {
            h.configure(48000.0, 256, 2);
            h.setDefaults();
            h.proc.loadHardwarePreset(pi);
            h.setNorm("mix", 1.0f);
            for (int b = 0; b < 48000 * 9 / 256; ++b)
            {
                juce::AudioBuffer<float> buf(2, 256); buf.clear();
                if (b < 48000 / 2 / 256)
                {
                    for (int i = 0; i < 256; ++i)
                    {
                        const double t = static_cast<double>(b * 256 + i) / 48000.0;
                        const float s = amp * 0.25f * static_cast<float>(
                            std::sin(2.0 * 3.1415926535 * 220.0 * t)
                            + std::sin(2.0 * 3.1415926535 * 277.18 * t)
                            + std::sin(2.0 * 3.1415926535 * 329.63 * t)
                            + std::sin(2.0 * 3.1415926535 * 440.0 * t));
                        buf.setSample(0, i, s); buf.setSample(1, i, s);
                    }
                }
                h.proc.processBlock(buf, midi);
                h.checkFinite(buf, "preset safety chord");
                for (int i = 0; i < 256; ++i)
                {
                    const double v = std::max(std::abs(static_cast<double>(buf.getSample(0, i))),
                                              std::abs(static_cast<double>(buf.getSample(1, i))));
                    worstPresetPk = std::max(worstPresetPk, v);
                    if (pi == 7 && amp < 0.5f && b >= 48000 * 8 / 256)
                        chaosTail8s = std::max(chaosTail8s, v);
                }
            }
        }
        for (int freq : { 100, 220, 440, 880, 1760 })
        {
            h.configure(48000.0, 256, 2);
            h.setDefaults();
            h.proc.loadHardwarePreset(pi);
            h.setNorm("mix", 1.0f);
            for (int b = 0; b < 48000 * 2 / 256; ++b)
            {
                juce::AudioBuffer<float> buf(2, 256); buf.clear();
                if (b < 48000 / 256)
                    for (int i = 0; i < 256; ++i)
                    {
                        const float s = 0.80f * std::sin(2.0f * 3.14159265f * static_cast<float>(freq)
                                                         * static_cast<float>(b * 256 + i) / 48000.0f);
                        buf.setSample(0, i, s); buf.setSample(1, i, s);
                    }
                h.proc.processBlock(buf, midi);
                for (int i = 0; i < 256; ++i)
                    worstPresetPk = std::max(worstPresetPk,
                                             std::max(std::abs(static_cast<double>(buf.getSample(0, i))),
                                                      std::abs(static_cast<double>(buf.getSample(1, i)))));
            }
        }
        globalMax = std::max(globalMax, worstPresetPk);
        if (worstPresetPk > 0.951) { fail(std::string("Preset exceeds -0.45 dBFS ceiling: ") + psxspu::kReverbPresets[pi].name); safeOk = false; }
        if (pi == 7 && chaosTail8s > 0.02) { fail("Chaos Echo fails to decay cleanly (tail@8s=" + std::to_string(chaosTail8s) + ")"); safeOk = false; }
    }
    // Extreme stress: DECAY=200%, OUT=+6dB, WRAP GLT ON, hot 0.95 input
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.proc.loadHardwarePreset(5); // Half Echo
        h.setNorm("mix", 1.0f);
        h.setNorm("rev_decay", 1.0f);
        h.setNorm("out_gain", 1.0f);
        h.setBool("rev_wrap_glitch", true);
        h.setFloat("dAPF1", 153.8f);
        double stressPk = 0.0;
        for (int b = 0; b < 48000 * 2 / 256; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.95f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            h.checkFinite(buf, "extreme stress");
            for (int i = 0; i < 256; ++i)
                stressPk = std::max(stressPk, std::max(std::abs(static_cast<double>(buf.getSample(0, i))),
                                                       std::abs(static_cast<double>(buf.getSample(1, i)))));
        }
        globalMax = std::max(globalMax, stressPk);
        if (stressPk > 0.951) { fail("Extreme stress exceeds ceiling: " + std::to_string(stressPk)); safeOk = false; }
    }
    if (safeOk)
        pass("All 10 presets + extreme stress bounded <= 0.95 (-0.45 dBFS) and Chaos Echo decays (maxPk=" + std::to_string(globalMax) + ")");

    // 2) VxPITCH shifts pitch across 0000h..4000h without muting
    bool pitchOk = true;
    struct PitchCase { int vp; double expHz; };
    const PitchCase pitchCases[] = { { 0x0000, 110.0 }, { 0x0800, 220.0 }, { 0x1000, 440.0 }, { 0x2000, 880.0 }, { 0x4000, 1760.0 } };
    for (const auto& pc : pitchCases)
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 0.0f);
        h.setInt("vx_pitch", pc.vp);
        int zc = 0, cnt = 0; float prev = 0.0f; double rms = 0.0;
        for (int b = 0; b < 180; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 60)
                for (int i = 0; i < 256; ++i)
                {
                    const float y = buf.getSample(0, i);
                    if (prev <= 0.0f && y > 0.0f) ++zc;
                    prev = y; rms += static_cast<double>(y) * y; ++cnt;
                }
        }
        const double estHz = static_cast<double>(zc) / (static_cast<double>(cnt) / 48000.0);
        if (std::sqrt(rms / cnt) < 0.08 || std::abs(estHz - pc.expHz) > pc.expHz * 0.08)
        {
            fail("VxPitch mismatch at " + std::to_string(pc.vp) + " estHz=" + std::to_string(estHz));
            pitchOk = false;
        }
    }
    if (pitchOk) pass("VxPITCH cleanly shifts 440 Hz across 0000h(110Hz)..4000h(1760Hz) without muting");

    // 3) PMON & SIGN! strongly modulate and wrap polarity
    auto runPmon = [&](float amt, bool sign) -> std::vector<float>
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 0.0f);
        h.setNorm("pmon_amt", amt);
        h.setBool("pmon_glitch", sign);
        std::vector<float> out;
        for (int b = 0; b < 120; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const double t = static_cast<double>(b * 256 + i) / 48000.0;
                const float sL = 0.25f * static_cast<float>(std::sin(2.0 * 3.1415926535 * 220.0 * t));
                const float sR = 0.25f * static_cast<float>(std::sin(2.0 * 3.1415926535 * 440.0 * t));
                buf.setSample(0, i, sL); buf.setSample(1, i, sR);
            }
            h.proc.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i) out.push_back(buf.getSample(0, i));
        }
        return out;
    };
    const auto pm0 = runPmon(0.0f, false);
    const auto pm1 = runPmon(1.0f, false);
    const auto pm2 = runPmon(1.0f, true);
    auto vecDiff = [](const std::vector<float>& a, const std::vector<float>& b) {
        double s = 0.0;
        for (size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
        return std::sqrt(s / a.size());
    };
    if (vecDiff(pm0, pm1) > 0.03 && vecDiff(pm1, pm2) > 0.03)
        pass("PMON & SIGN! strongly modulate and wrap (pmonDiff=" + std::to_string(vecDiff(pm0, pm1))
             + ", signDiff=" + std::to_string(vecDiff(pm1, pm2)) + ")");
    else
        fail("PMON or SIGN! too weak");

    // 4) NOISE FOLLOW dynamic contrast & safe max level (compare noise_mix=0.7 vs 0.0 to match Gauss latency)
    auto runNoiseRms = [&](float amp) -> double
    {
        Host hN, hD;
        hN.configure(48000.0, 256, 2); hN.setDefaults();
        hN.setNorm("mix", 0.0f); hN.setNorm("noise_mix", 0.7f);
        hN.setBool("noise_to_rev", false); hN.setNorm("noise_follow", 1.0f);
        hD.configure(48000.0, 256, 2); hD.setDefaults();
        hD.setNorm("mix", 0.0f); hD.setNorm("noise_mix", 0.0f);
        double s = 0.0; int n = 0;
        for (int b = 0; b < 100; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256), dryBuf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float x = amp * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, x); buf.setSample(1, i, x);
                dryBuf.setSample(0, i, x); dryBuf.setSample(1, i, x);
            }
            hN.proc.processBlock(buf, midi);
            hD.proc.processBlock(dryBuf, midi);
            for (int i = 0; i < 256; ++i)
            {
                const double y = static_cast<double>(buf.getSample(0, i)) - dryBuf.getSample(0, i);
                s += y * y; ++n;
            }
        }
        return std::sqrt(s / n);
    };
    const double nfSil = runNoiseRms(0.0f), nfQuiet = runNoiseRms(0.08f), nfLoud = runNoiseRms(0.40f);
    if (nfSil < 1e-4 && nfQuiet < nfLoud * 0.4 && nfLoud < 0.15)
        pass("NOISE FOLLOW tracks dynamics cleanly (sil=" + std::to_string(nfSil)
             + ", quiet=" + std::to_string(nfQuiet) + ", loud=" + std::to_string(nfLoud) + ")");
    else
        fail("NOISE FOLLOW tracking/scaling invalid (sil=" + std::to_string(nfSil)
             + ", quiet=" + std::to_string(nfQuiet) + ", loud=" + std::to_string(nfLoud) + ")");

    // 5) SWEEP PAN / PHASE genuine auto-pan (+) and polarity inversion (-) at both mix=0% and 100%
    auto sweepStats = [&](float sw, float mx) -> std::pair<double, double>
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", mx);
        h.setNorm("sweep_amt", (sw + 1.0f) * 0.5f);
        double minCorr = 1.0, maxLR = 0.0;
        for (int b = 0; b < 220; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 40)
            {
                double dot = 0.0, nl = 0.0, nr = 0.0, diff = 0.0;
                for (int i = 0; i < 256; ++i)
                {
                    const double l = buf.getSample(0, i), r = buf.getSample(1, i);
                    dot += l * r; nl += l * l; nr += r * r; diff += (l - r) * (l - r);
                }
                const double corr = (nl > 1e-9 && nr > 1e-9) ? dot / std::sqrt(nl * nr) : 1.0;
                minCorr = std::min(minCorr, corr);
                maxLR = std::max(maxLR, std::sqrt(diff / 256.0));
            }
        }
        return { minCorr, maxLR };
    };
    const auto swNegDry = sweepStats(-1.0f, 0.0f);
    const auto swNegWet = sweepStats(-1.0f, 1.0f);
    const auto swPosDry = sweepStats(+1.0f, 0.0f);
    if (swNegDry.first < -0.95 && swNegWet.first < -0.95 && swPosDry.second > 0.15)
        pass("SWEEP auto-pans (+) and inverts R polarity (-) at both dry & wet");
    else
        fail("SWEEP pan/phase effect missing");

    // 6) env_rel genuinely shapes quiet release tail below gate threshold
    auto runRel = [&](float rel) -> double
    {
        h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 0.0f);
        h.setBool("env_on", true);
        h.setNorm("env_atk", 0.0f);
        h.setNorm("env_rel", rel);
        double s = 0.0; int n = 0;
        for (int b = 0; b < 200; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            const float amp = (b < 60) ? 0.30f : 0.010f;
            for (int i = 0; i < 256; ++i)
            {
                const float x = amp * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, x); buf.setSample(1, i, x);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 65 && b < 180)
                for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); s += y * y; ++n; }
        }
        return std::sqrt(s / n);
    };
    const double rel0 = runRel(0.0f), rel1 = runRel(1.0f);
    if (rel1 > rel0 * 1.2)
        pass("env_rel controls gate release decay (fast=" + std::to_string(rel0) + ", slow=" + std::to_string(rel1) + ")");
    else
        fail("env_rel has insufficient effect");
}

void suite9_round3BugFixes()
{
    std::printf("[Suite 9] WRAP+SKEW spikes, vIIR BUG, rev_size/rev_bits, dAPF/vAPF, VU/LIM, tail, CLR RAM, DSP units\n");
    juce::MidiBuffer midi;

    // 1) Hall WRAP GLT + skew=+0.10 single impulse must NOT explode into pink-noise spikes
    {
        Host h; h.configure(48000.0, 256, 2);
        h.proc.loadHardwarePreset(4);
        h.setNorm("mix", 1.0f);
        h.setBool("rev_wrap_glitch", true);
        h.setNorm("rev_skew", 0.55f); // +0.10
        double maxPk = 0.0, maxJ = 0.0, prev = 0.0;
        int jumps = 0;
        for (int b = 0; b < 400; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            buf.clear();
            if (b == 0) { buf.setSample(0, 0, 0.5f); buf.setSample(1, 0, 0.5f); }
            h.proc.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i)
            {
                const double y = buf.getSample(0, i);
                maxPk = std::max(maxPk, std::abs(y));
                const double j = std::abs(y - prev);
                maxJ = std::max(maxJ, j);
                if (j > 0.1) ++jumps;
                prev = y;
            }
        }
        if (maxPk <= 0.55 && maxJ <= 0.10 && jumps == 0)
            pass("Hall WRAP+skew=+0.10 impulse spike eliminated (pk=" + std::to_string(maxPk) + ", maxJ=" + std::to_string(maxJ) + ")");
        else
            fail("Hall WRAP+skew=+0.10 impulse still spikes (pk=" + std::to_string(maxPk) + ", maxJ=" + std::to_string(maxJ) + ", jumps=" + std::to_string(jumps) + ")");
    }

    // 2) Sweep STEREO SKEW -1..+1 with WRAP GLT ON across all 9 active presets
    {
        double worstPk = 0.0, worstJ = 0.0;
        int worstP = -1;
        for (int p = 0; p < 9; ++p)
        {
            Host h; h.configure(48000.0, 256, 2);
            h.proc.loadHardwarePreset(p);
            h.setNorm("mix", 1.0f);
            h.setBool("rev_wrap_glitch", true);
            double prev = 0.0;
            for (int b = 0; b < 220; ++b)
            {
                const float sk = -1.0f + 2.0f * (static_cast<float>(b) / 219.0f);
                h.setNorm("rev_skew", (sk + 1.0f) * 0.5f);
                juce::AudioBuffer<float> buf(2, 256);
                for (int i = 0; i < 256; ++i)
                {
                    const float s = (b < 80) ? 0.35f * std::sin(2.0f * 3.14159265f * 330.0f * static_cast<float>(b * 256 + i) / 48000.0f) : 0.0f;
                    buf.setSample(0, i, s); buf.setSample(1, i, s);
                }
                h.proc.processBlock(buf, midi);
                for (int i = 0; i < 256; ++i)
                {
                    const double y = buf.getSample(0, i);
                    const double j = std::abs(y - prev);
                    prev = y;
                    if (std::abs(y) > worstPk) { worstPk = std::abs(y); worstP = p; }
                    if (j > worstJ) { worstJ = j; worstP = p; }
                }
            }
        }
        if (worstPk <= 0.65 && worstJ <= 0.14)
            pass("All 9 presets WRAP+SKEW sweep safe (worstPk=" + std::to_string(worstPk) + ", worstJ=" + std::to_string(worstJ) + ")");
        else
            fail("WRAP+SKEW sweep spike preset=" + std::to_string(worstP) + " pk=" + std::to_string(worstPk) + " maxJ=" + std::to_string(worstJ));
    }

    // 3) TANK TONE (vIIR) stays strictly positive (5%..100%), darker at 5%, never mutes at 50%
    {
        auto measureViir = [&](float v) -> double
        {
            Host h; h.configure(48000.0, 256, 2);
            h.proc.loadHardwarePreset(4);
            h.setNorm("mix", 1.0f);
            h.setFloat("vIIR", v);
            double s = 0.0; int n = 0;
            for (int b = 0; b < 140; ++b)
            {
                juce::AudioBuffer<float> buf(2, 256);
                for (int i = 0; i < 256; ++i)
                {
                    const float x = (b < 80) ? 0.35f * std::sin(2.0f * 3.14159265f * 3500.0f * static_cast<float>(b * 256 + i) / 48000.0f) : 0.0f;
                    buf.setSample(0, i, x); buf.setSample(1, i, x);
                }
                h.proc.processBlock(buf, midi);
                if (b >= 30 && b < 80)
                    for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); s += y * y; ++n; }
            }
            return std::sqrt(s / n);
        };
        const double r05 = measureViir(0.05f);
        const double r50 = measureViir(0.50f);
        const double r100 = measureViir(1.00f);
        if (r05 > 1e-4 && r50 > r05 && r100 > r50)
            pass("TANK TONE (vIIR) monotonic & never dead-mutes (5%=" + std::to_string(r05)
                 + ", 50%=" + std::to_string(r50) + ", 100%=" + std::to_string(r100) + ")");
        else
            fail("TANK TONE monotonicity failed (5%=" + std::to_string(r05)
                 + ", 50%=" + std::to_string(r50) + ", 100%=" + std::to_string(r100) + ")");
    }

    // 4) Delay rev_size abrupt shrink de-clicked & rev_bits rapid automation stays alive
    {
        Host h; h.configure(48000.0, 256, 2);
        h.proc.loadHardwarePreset(8);
        h.setNorm("mix", 1.0f);
        double prev = 0.0, maxJ = 0.0;
        for (int b = 0; b < 120; ++b)
        {
            if (b == 40) h.setNorm("rev_size", 0.15f);
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.25f * std::sin(2.0f * 3.14159265f * 330.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 35)
                for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); maxJ = std::max(maxJ, std::abs(y - prev)); prev = y; }
            else prev = buf.getSample(0, 255);
        }
        if (maxJ <= 0.06)
            pass("Delay rev_size abrupt shrink de-clicked (maxJ=" + std::to_string(maxJ) + ")");
        else
            fail("Delay rev_size shrink crackled (maxJ=" + std::to_string(maxJ) + ")");

        Host h2; h2.configure(48000.0, 256, 2);
        h2.proc.loadHardwarePreset(4);
        h2.setNorm("mix", 1.0f);
        double sumSq = 0.0; int cnt = 0;
        for (int b = 0; b < 120; ++b)
        {
            h2.setChoice("rev_bits", b % 3, 3);
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.25f * std::sin(2.0f * 3.14159265f * 330.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h2.proc.processBlock(buf, midi);
            if (b >= 40)
                for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); sumSq += y * y; ++cnt; }
        }
        const double rms = std::sqrt(sumSq / cnt);
        if (rms > 0.02)
            pass("Rapid rev_bits automation produces uninterrupted tail (rms=" + std::to_string(rms) + ")");
        else
            fail("Rapid rev_bits automation muted tank (rms=" + std::to_string(rms) + ")");
    }

    // 5) Peak/LIM LED lights when limiter clamps & VU reaches >0.90 near ceiling
    {
        Host h; h.configure(48000.0, 512, 2);
        h.setDefaults();
        h.setNorm("mix", 0.0f);
        h.setNorm("out_gain", 1.0f); // 2.0 (+6 dB)
        for (int b = 0; b < 80; ++b)
        {
            juce::AudioBuffer<float> buf(2, 512);
            for (int i = 0; i < 512; ++i)
            {
                const float s = 0.90f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 512 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
        }
        const float vu = h.proc.getVuLevel();
        const float pk = h.proc.getPeakFlag();
        if (vu > 0.85f && pk > 0.5f)
            pass("VU meter & LIM LED calibrated (vu=" + std::to_string(vu) + ", lim=" + std::to_string(pk) + ")");
        else
            fail("VU meter or LIM LED dead (vu=" + std::to_string(vu) + ", lim=" + std::to_string(pk) + ")");
    }

    // 6) getTailLengthSeconds() reports infinity while FREEZE is ON
    {
        Host h; h.configure(48000.0, 256, 2);
        h.setBool("rev_freeze", false);
        const double normalTail = h.proc.getTailLengthSeconds();
        h.setBool("rev_freeze", true);
        const double freezeTail = h.proc.getTailLengthSeconds();
        if (normalTail == 12.0 && std::isinf(freezeTail) && freezeTail > 0.0)
            pass("getTailLengthSeconds() returns 12.0s normally and +inf on FREEZE");
        else
            fail("getTailLengthSeconds() wrong (normal=" + std::to_string(normalTail) + ", freeze=" + std::to_string(freezeTail) + ")");
    }

    // 7) CLR RAM manual hold wipes active reverb cleanly even on live signal
    {
        Host h; h.configure(48000.0, 256, 2);
        h.proc.loadHardwarePreset(4);
        h.setNorm("mix", 1.0f);
        auto pushTone = [&]() -> double
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            return h.rmsOf(buf, 0, 256);
        };
        for (int b = 0; b < 60; ++b) pushTone();
        h.proc.requestClearReverbBuffer(true);
        double minMidRms = 1.0;
        for (int b = 0; b < 14; ++b) minMidRms = std::min(minMidRms, pushTone());
        if (minMidRms < 1e-4)
            pass("CLR RAM manual flush produces audible silence gap (minRms=" + std::to_string(minMidRms) + ")");
        else
            fail("CLR RAM failed to flush live signal (minRms=" + std::to_string(minMidRms) + ")");
    }

    // 8) dAPF1/2 & vAPF1/2 active headroom (75% vs 84% max) & DSP unit formatting
    {
        Host h; h.configure(48000.0, 256, 2);
        h.proc.loadHardwarePreset(4);
        h.setNorm("mix", 1.0f);
        h.setFloat("vAPF1", 0.75f); h.setFloat("vAPF2", 0.75f);
        double s75 = 0.0; int n75 = 0;
        for (int b = 0; b < 240; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256); buf.clear();
            if (b == 0) { buf.setSample(0, 0, 0.5f); buf.setSample(1, 0, 0.5f); }
            h.proc.processBlock(buf, midi);
            if (b >= 60 && b < 180)
                for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); s75 += y * y; ++n75; }
        }
        const double r75 = std::sqrt(s75 / n75);

        Host hMax; hMax.configure(48000.0, 256, 2); hMax.proc.loadHardwarePreset(4); hMax.setNorm("mix", 1.0f);
        hMax.setFloat("vAPF1", 0.84f); hMax.setFloat("vAPF2", 0.84f);
        double sM = 0.0; int nM = 0;
        for (int b = 0; b < 240; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256); buf.clear();
            if (b == 0) { buf.setSample(0, 0, 0.5f); buf.setSample(1, 0, 0.5f); }
            hMax.proc.processBlock(buf, midi);
            if (b >= 60 && b < 180)
                for (int i = 0; i < 256; ++i) { const double y = buf.getSample(0, i); sM += y * y; ++nM; }
        }
        const double rMax = std::sqrt(sM / nM);
        const auto gainStr = h.byId.at("out_gain")->getCurrentValueAsText();
        const auto apfStr = h.byId.at("dAPF1")->getCurrentValueAsText();
        const auto combStr = h.byId.at("comb_time1")->getCurrentValueAsText();
        const auto inLStr = h.byId.at("in_l")->getCurrentValueAsText();
        const auto dampStr = h.byId.at("rev_damping")->getCurrentValueAsText();
        const auto clockStr = h.byId.at("rev_clock")->getCurrentValueAsText();
        const bool unitsOk = gainStr.contains("dB") && inLStr.contains("dB")
                          && apfStr.contains("ms") && combStr.contains("ms")
                          && clockStr.contains("Hz") && dampStr == "OFF";
        const double relDiff = std::abs(rMax - r75) / std::max(1e-9, r75);
        if (relDiff > 0.03 && unitsOk)
            pass("vAPF headroom active (75%=" + std::to_string(r75) + ", 84%=" + std::to_string(rMax) + ", diff=" + std::to_string(relDiff * 100.0) + "%) & DSP units OK (" + gainStr.toStdString() + ", " + apfStr.toStdString() + ")");
        else
            fail("vAPF headroom or DSP units failed (75%=" + std::to_string(r75) + ", 84%=" + std::to_string(rMax) + ", units=" + gainStr.toStdString() + "|" + apfStr.toStdString() + "|" + clockStr.toStdString() + ")");
    }
}

void suite10_busSafetyAndPrePrepare()
{
    std::printf("[Suite 10] Disabled bus, short buffer & pre-prepareToPlay safety\n");
    juce::MidiBuffer midi;

    // Pre-prepareToPlay calls must not crash or emit non-finite samples
    {
        Host h;
        juce::AudioBuffer<float> bf(2, 64);
        bf.clear();
        bf.setSample(0, 0, 0.5f);
        h.proc.processBlock(bf, midi);
        if (h.checkFinite(bf, "pre-prepare float"))
            pass("processBlock before prepareToPlay is finite & safe");
    }

    // Short/empty buffers must clear output without OOB; unsupported layouts must be rejected
    {
        Host h;
        h.configure(48000.0, 128, 2);

        juce::AudioProcessor::BusesLayout badMismatch;
        badMismatch.inputBuses.add(juce::AudioChannelSet::mono());
        badMismatch.outputBuses.add(juce::AudioChannelSet::stereo());
        juce::AudioProcessor::BusesLayout badDisabledIn;
        badDisabledIn.inputBuses.add(juce::AudioChannelSet::disabled());
        badDisabledIn.outputBuses.add(juce::AudioChannelSet::stereo());
        const bool rejectedBad = !h.proc.isBusesLayoutSupported(badMismatch)
                              && !h.proc.isBusesLayoutSupported(badDisabledIn)
                              && !h.proc.getBus(true, 0)->enable(false);

        juce::AudioBuffer<float> shortF(1, 128);
        for (int i = 0; i < 128; ++i) shortF.setSample(0, i, 0.4f);
        h.proc.processBlock(shortF, midi);

        juce::AudioBuffer<double> shortD(1, 128);
        for (int i = 0; i < 128; ++i) shortD.setSample(0, i, 0.4);
        h.proc.processBlock(shortD, midi);

        juce::AudioBuffer<float> emptyF(0, 0);
        juce::AudioBuffer<double> emptyD(0, 64);
        h.proc.processBlock(emptyF, midi);
        h.proc.processBlock(emptyD, midi);

        double maxResidual = 0.0;
        for (int i = 0; i < 128; ++i)
        {
            maxResidual = std::max(maxResidual, std::abs(static_cast<double>(shortF.getSample(0, i))));
            maxResidual = std::max(maxResidual, std::abs(shortD.getSample(0, i)));
        }
        if (rejectedBad && maxResidual == 0.0)
            pass("Unsupported bus layouts rejected; short/empty buffers cleared safely (float + double)");
        else
            fail("Bus layout / short buffer safety failed (rejected="
                 + std::to_string(rejectedBad) + ", max=" + std::to_string(maxResidual) + ")");
    }
}

void suite11_redesignFixes()
{
    std::printf("[Suite 11] ADPCM CLAMP, WRAP GLT limiter, C1-C4 TIME onset & real DAW stereo I/O\n");
    juce::MidiBuffer midi;

    // 1) ADPCM CLAMP: OFF (0%) -> -18 dBFS (50%) -> -36 dBFS (100%) envelope brickwall limiter
    {
        auto measurePeak = [&](float clampAmt, float inAmp) -> double
        {
            Host h; h.configure(48000.0, 256, 2);
            h.setDefaults();
            h.setNorm("mix", 0.0f);
            h.setBool("gauss_on", false);
            h.setBool("adpcm_on", false);
            h.setNorm("adpcm_clamp", clampAmt);
            double pk = 0.0;
            for (int b = 0; b < 40; ++b)
            {
                juce::AudioBuffer<float> buf(2, 256);
                for (int i = 0; i < 256; ++i)
                {
                    const float s = inAmp * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                    buf.setSample(0, i, s); buf.setSample(1, i, s);
                }
                h.proc.processBlock(buf, midi);
                if (b >= 30)
                    for (int i = 0; i < 256; ++i)
                        pk = std::max(pk, static_cast<double>(std::abs(buf.getSample(0, i))));
            }
            return pk;
        };
        const double pk0 = measurePeak(0.0f, 0.5f);
        const double pk50 = measurePeak(0.5f, 0.9f);
        const double pk100a = measurePeak(1.0f, 0.9f);
        const double pk100b = measurePeak(1.0f, 0.25f);
        const double pk100low = measurePeak(1.0f, 0.008f); // -42 dBFS, below -36 dBFS
        const double expected18 = std::pow(10.0, -18.0 / 20.0);
        const double expected36 = std::pow(10.0, -36.0 / 20.0);
        Host hTxt; hTxt.setDefaults();
        const bool txtOff = (hTxt.byId.at("adpcm_clamp")->getCurrentValueAsText() == "OFF");
        hTxt.setNorm("adpcm_clamp", 0.5f);
        const bool txtMid = hTxt.byId.at("adpcm_clamp")->getCurrentValueAsText().contains("-18.0 dB");
        hTxt.setNorm("adpcm_clamp", 1.0f);
        const bool txtMax = hTxt.byId.at("adpcm_clamp")->getCurrentValueAsText().contains("-36.0 dB");
        if (std::abs(pk0 - 0.5) < 1e-4
            && std::abs(pk50 - expected18) < 0.002
            && std::abs(pk100a - expected36) < 0.001
            && std::abs(pk100b - expected36) < 0.001
            && std::abs(pk100low - 0.008) < 2e-4
            && txtOff && txtMid && txtMax)
            pass("ADPCM CLAMP OFF -> -18 dBFS -> -36 dBFS envelope brickwall & dB readout OK (pk0="
                 + std::to_string(pk0) + ", pk50=" + std::to_string(pk50) + ", pk100=" + std::to_string(pk100a) + ")");
        else
            fail("ADPCM CLAMP curve/text mismatch (pk0=" + std::to_string(pk0)
                 + ", pk50=" + std::to_string(pk50) + ", pk100a=" + std::to_string(pk100a)
                 + ", pk100b=" + std::to_string(pk100b) + ", low=" + std::to_string(pk100low) + ")");
    }

    // 1b) Pink & brown noise: CLAMP catches peaks + attenuates >6 kHz HF, no downstream peak leak, no ADPCM overshoot
    {
        struct Stats { double inPk = 0, outPk = 0, hiRms = 0, hiPk = 0; float lim = 0; };
        auto runNoise = [&](bool brown, double amp, float clampNorm, bool hotDownstream, int shiftIdx) -> Stats
        {
            Host h; h.configure(48000.0, 256, 2);
            h.setDefaults();
            h.proc.loadHardwarePreset(0); // Room
            h.setBool("adpcm_on", true);
            h.setNorm("adpcm_amt", 1.0f);
            h.setInt("adpcm_shift", shiftIdx);
            h.setNorm("adpcm_clamp", clampNorm);
            h.setBool("gauss_on", false);
            if (hotDownstream)
            {
                h.setNorm("mix", 0.65f);
                h.setNorm("rev_decay", 1.0f);
                h.setNorm("rev_width", 1.0f);
                h.setNorm("noise_mix", 1.0f);
                h.setBool("noise_to_rev", false);
                h.setNorm("sweep_amt", 1.0f);
                h.setNorm("out_gain", 1.0f);
                h.setFloat("out_l", 4.0f);
                h.setFloat("out_r", 4.0f);
            }
            else
            {
                h.setNorm("mix", 0.0f);
            }
            uint32_t sL = 0x12345678u, sR = 0xDEADBEEFu;
            double bL[7]{}, bR[7]{}, vL = 0.0, vR = 0.0;
            auto next = [&](uint32_t& st, double* b, double& v) -> double
            {
                st ^= st << 13; st ^= st >> 17; st ^= st << 5;
                const double w = static_cast<double>(static_cast<int32_t>(st)) / 2147483648.0;
                if (brown) { v = juce::jlimit(-1.0, 1.0, v * 0.995 + w * 0.06); return v; }
                b[0] = 0.99886 * b[0] + w * 0.0555179;
                b[1] = 0.99332 * b[1] + w * 0.0750759;
                b[2] = 0.96900 * b[2] + w * 0.1538520;
                b[3] = 0.86650 * b[3] + w * 0.3104856;
                b[4] = 0.55000 * b[4] + w * 0.5329522;
                b[5] = -0.7616 * b[5] - w * 0.0168980;
                const double p = (b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362) * 0.25;
                b[6] = w * 0.115926;
                return p;
            };
            Stats st;
            const double rH = std::exp(-2.0 * 3.14159265358979 * 6000.0 / 48000.0);
            double hpX = 0.0, hpY = 0.0, hiSq = 0.0; int cnt = 0;
            for (int blk = 0; blk < 100; ++blk)
            {
                juce::AudioBuffer<float> buf(2, 256);
                for (int i = 0; i < 256; ++i)
                {
                    const float xL = static_cast<float>(juce::jlimit(-1.0, 1.0, next(sL, bL, vL) * amp));
                    const float xR = static_cast<float>(juce::jlimit(-1.0, 1.0, next(sR, bR, vR) * amp));
                    buf.setSample(0, i, xL); buf.setSample(1, i, xR);
                    if (blk >= 30) st.inPk = std::max(st.inPk, static_cast<double>(std::max(std::abs(xL), std::abs(xR))));
                }
                h.proc.processBlock(buf, midi);
                if (blk >= 30)
                {
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < 256; ++i)
                            st.outPk = std::max(st.outPk, static_cast<double>(std::abs(buf.getSample(ch, i))));
                    for (int i = 0; i < 256; ++i)
                    {
                        const double y = buf.getSample(0, i);
                        hpY = rH * (hpY + y - hpX); hpX = y;
                        hiSq += hpY * hpY;
                        st.hiPk = std::max(st.hiPk, std::abs(hpY));
                        ++cnt;
                    }
                    st.lim = std::max(st.lim, h.proc.getPeakFlag());
                }
            }
            st.hiRms = std::sqrt(hiSq / std::max(1, cnt));
            return st;
        };

        const double ceil18 = std::pow(10.0, -18.0 / 20.0);
        const double ceil36 = std::pow(10.0, -36.0 / 20.0);
        const auto pOpen  = runNoise(false, 0.28, 0.0f, false, 13); // ~-18 dBFS RMS pink, SHIFT 12
        const auto p50    = runNoise(false, 0.28, 0.5f, false, 13);
        const auto p100   = runNoise(false, 0.28, 1.0f, false, 13);
        const auto pHot50 = runNoise(false, 1.00, 0.5f, true,  13); // worst-case downstream path!
        const auto pSafe  = runNoise(false, 1.00, 0.0f, true,  13); // always-on -1.0 dBFS ceiling
        const auto bOpen  = runNoise(true,  0.25, 0.0f, false, 13); // -12 dBFS peak brown, SHIFT 12
        const auto b100   = runNoise(true,  0.25, 1.0f, false, 13);
        const bool ok = pOpen.outPk <= pOpen.inPk * 1.02
                     && bOpen.outPk <= bOpen.inPk * 1.02
                     && p50.outPk <= ceil18 + 1e-4 && p50.hiRms < pOpen.hiRms * 0.70
                     && p100.outPk <= ceil36 + 1e-4 && p100.hiRms < pOpen.hiRms * 0.15 && p100.hiPk < pOpen.hiPk * 0.15
                     && b100.outPk <= ceil36 + 1e-4 && b100.hiRms < bOpen.hiRms * 0.15
                     && pHot50.outPk <= ceil18 + 1e-4 && pHot50.lim > 0.5f
                     && pSafe.outPk <= 0.892 && pSafe.lim > 0.5f;
        if (ok)
            pass("Pink/brown noise clamped cleanly across full chain & >6 kHz HF (pHot50="
                 + std::to_string(pHot50.outPk) + ", pSafe=" + std::to_string(pSafe.outPk)
                 + ", p100Hi=" + std::to_string(p100.hiRms) + "/" + std::to_string(pOpen.hiRms) + ")");
        else
            fail("Pink/brown noise clamp check failed (pOpen=" + std::to_string(pOpen.outPk) + "/" + std::to_string(pOpen.inPk)
                 + ", p50=" + std::to_string(p50.outPk) + ", p50Hi=" + std::to_string(p50.hiRms) + "/" + std::to_string(pOpen.hiRms)
                 + ", p100=" + std::to_string(p100.outPk) + ", pHot50=" + std::to_string(pHot50.outPk)
                 + ", pSafe=" + std::to_string(pSafe.outPk) + ", bOpen=" + std::to_string(bOpen.outPk) + "/" + std::to_string(bOpen.inPk)
                 + ", b100Hi=" + std::to_string(b100.hiRms) + "/" + std::to_string(bOpen.hiRms) + ")");
    }

    // 2) WRAP GLT hard brickwall limiter holds <= 0.30 (-10.5 dBFS) at unity OUT even with WIDTH=200% & DECAY=200%
    {
        Host h; h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.proc.loadHardwarePreset(1); // Studio Small
        h.setNorm("mix", 1.0f);
        h.setNorm("rev_decay", 1.0f);
        h.setNorm("rev_width", 1.0f);
        h.setBool("rev_wrap_glitch", true);
        double maxPk = 0.0;
        for (int b = 0; b < 48000 * 2 / 256; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = (b % 3 == 0) ? 0.95f : -0.95f;
                buf.setSample(0, i, s); buf.setSample(1, i, -s);
            }
            h.proc.processBlock(buf, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 256; ++i)
                    maxPk = std::max(maxPk, static_cast<double>(std::abs(buf.getSample(ch, i))));
        }
        if (maxPk <= 0.301 && maxPk > 0.01)
            pass("WRAP GLT dedicated hard limiter clamps peaks <= 0.30 (maxPk=" + std::to_string(maxPk) + ")");
        else
            fail("WRAP GLT hard limiter failed (maxPk=" + std::to_string(maxPk) + ")");
    }

    // 3) C1 TIME visibly shifts Delay echo onset (742 ms -> 100 ms)
    {
        auto firstEchoMs = [&](float c1Ms) -> double
        {
            Host h; h.configure(44100.0, 256, 2);
            h.proc.loadHardwarePreset(8); // Delay
            h.setNorm("mix", 1.0f);
            h.setFloat("comb_time1", c1Ms);
            for (int b = 0; b < 200; ++b)
            {
                juce::AudioBuffer<float> buf(2, 256); buf.clear();
                if (b == 0) { buf.setSample(0, 0, 0.9f); buf.setSample(1, 0, 0.9f); }
                h.proc.processBlock(buf, midi);
                for (int i = 0; i < 256; ++i)
                    if (std::abs(buf.getSample(0, i)) > 0.02f)
                        return static_cast<double>(b * 256 + i) * 1000.0 / 44100.0;
            }
            return -1.0;
        };
        const double tDef = firstEchoMs(742.0f);
        const double t100 = firstEchoMs(100.0f);
        if (tDef > 700.0 && t100 > 85.0 && t100 < 120.0)
            pass("C1 TIME accurately shifts Delay echo onset (742ms->" + std::to_string(tDef)
                 + "ms, 100ms->" + std::to_string(t100) + "ms)");
        else
            fail("C1 TIME onset mismatch (tDef=" + std::to_string(tDef) + ", t100=" + std::to_string(t100) + ")");
    }

    // 3b) C1 TIME 45 -> 180 ms jump in FLOAT mode stays click-free across the 45 ms dual-tap crossfade
    {
        Host h; h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setNorm("mix", 1.0f);
        h.setChoice("rev_bits", 2, 3); // FLOAT isolates crossfade smoothness from 16-bit tank clipping
        double prev = 0.0, prevD = 0.0, maxD2 = 0.0;
        for (int b = 0; b < 60; ++b)
        {
            if (b == 40) h.setFloat("comb_time1", 180.0f);
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            for (int i = 0; i < 256; ++i)
            {
                const double y = buf.getSample(0, i), d = y - prev;
                if (b >= 40) maxD2 = std::max(maxD2, std::abs(d - prevD));
                prev = y; prevD = d;
            }
        }
        if (maxD2 < 0.015)
            pass("C1 TIME 45 -> 180 ms crossfade click-free in FLOAT (max|d2y|=" + std::to_string(maxD2) + ")");
        else
            fail("C1 TIME 45 -> 180 ms crossfade click in FLOAT (max|d2y|=" + std::to_string(maxD2) + ")");
    }

    // 3c) Inactive C1..C4 TIME taps report OFF (or RAM under WRAP GLT) & C2..C4 cap at 250 ms
    {
        Host h; h.configure(48000.0, 256, 2);
        h.proc.loadHardwarePreset(0); // Room: C1/C2 active, C3/C4 off
        const bool roomOk = h.proc.isCombTapActive(0) && h.proc.isCombTapActive(1)
                         && !h.proc.isCombTapActive(2) && !h.proc.isCombTapActive(3)
                         && h.byId.at("comb_time1")->getCurrentValueAsText().contains("ms")
                         && h.byId.at("comb_time3")->getCurrentValueAsText() == "OFF"
                         && h.byId.at("comb_time4")->getCurrentValueAsText() == "OFF";
        h.proc.loadHardwarePreset(8); // Delay: C1 active only
        const bool delayOk = h.proc.isCombTapActive(0) && !h.proc.isCombTapActive(1)
                          && !h.proc.isCombTapActive(2) && !h.proc.isCombTapActive(3)
                          && h.byId.at("comb_time2")->getCurrentValueAsText() == "OFF";
        h.proc.loadHardwarePreset(4); // Hall: all 4 active
        const bool hallOk = h.proc.isCombTapActive(0) && h.proc.isCombTapActive(1)
                         && h.proc.isCombTapActive(2) && h.proc.isCombTapActive(3)
                         && h.byId.at("comb_time3")->getCurrentValueAsText().contains("ms");
        h.setBool("rev_wrap_glitch", true);
        const bool wrapOk = !h.proc.isCombTapActive(0) && !h.proc.isCombTapActive(3)
                         && h.byId.at("comb_time1")->getCurrentValueAsText() == "RAM";
        const auto* pf1 = dynamic_cast<juce::AudioParameterFloat*>(h.byId.at("comb_time1"));
        const auto* pf2 = dynamic_cast<juce::AudioParameterFloat*>(h.byId.at("comb_time2"));
        const bool rangeOk = pf1 && pf2 && pf1->range.end == 800.0f && pf2->range.end == 250.0f;
        if (roomOk && delayOk && hallOk && wrapOk && rangeOk)
            pass("C1..C4 active/OFF/RAM states & 800/250 ms ranges verified across presets");
        else
            fail("C1..C4 active/OFF/RAM or range check failed");
    }

    // 4) Real DAW stereo I/O (IN L/R pre-chain, OUT L/R post-chain, never overwritten by presets)
    {
        Host h; h.configure(48000.0, 256, 2);
        h.setDefaults();
        h.setFloat("in_l", 0.0f);
        h.setFloat("in_r", 1.0f);
        h.setNorm("mix", 0.0f);
        h.setBool("gauss_on", false);
        h.proc.loadHardwarePreset(1); // must NOT overwrite in_l/in_r/out_l/out_r
        const auto* pfInL = dynamic_cast<juce::AudioParameterFloat*>(h.byId.at("in_l"));
        const bool preserved = pfInL && pfInL->get() == 0.0f;
        double pkInMutedL = 0.0, pkInLiveR = 0.0;
        for (int b = 0; b < 40; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.4f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, midi);
            if (b >= 30)
                for (int i = 0; i < 256; ++i)
                {
                    pkInMutedL = std::max(pkInMutedL, static_cast<double>(std::abs(buf.getSample(0, i))));
                    pkInLiveR = std::max(pkInLiveR, static_cast<double>(std::abs(buf.getSample(1, i))));
                }
        }

        Host hOut; hOut.configure(48000.0, 256, 2);
        hOut.setDefaults();
        hOut.setNorm("mix", 0.5f);
        hOut.setNorm("rev_xfeed", 1.0f);
        hOut.setFloat("out_l", 0.0f);
        hOut.setFloat("out_r", 1.0f);
        double pkOutMutedL = 0.0, pkOutLiveR = 0.0;
        for (int b = 0; b < 40; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.4f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(b * 256 + i) / 48000.0f);
                buf.setSample(0, i, s); buf.setSample(1, i, s);
            }
            hOut.proc.processBlock(buf, midi);
            if (b >= 30)
                for (int i = 0; i < 256; ++i)
                {
                    pkOutMutedL = std::max(pkOutMutedL, static_cast<double>(std::abs(buf.getSample(0, i))));
                    pkOutLiveR = std::max(pkOutLiveR, static_cast<double>(std::abs(buf.getSample(1, i))));
                }
        }
        if (preserved && pkInMutedL < 1e-4 && pkInLiveR > 0.35 && pkOutMutedL < 1e-4 && pkOutLiveR > 0.15)
            pass("Real DAW stereo IN L/R & OUT L/R work pre/post-chain and survive preset changes");
        else
            fail("Real DAW stereo I/O check failed (preserved=" + std::to_string(preserved)
                 + ", inL=" + std::to_string(pkInMutedL) + ", inR=" + std::to_string(pkInLiveR)
                 + ", outL=" + std::to_string(pkOutMutedL) + ", outR=" + std::to_string(pkOutLiveR) + ")");
    }
}

} // namespace

int main(int, char**)
{
    std::printf("=== PSXVerb Headless ASan+UBSan Test Suite ===\n");
    suite1_tables();
    suite2_paramsAndState();
    suite3_presetsAndClocks();
    suite4_blocksAndFuzz();
    suite5_postSpuShapingAndSpace();
    suite6_flStudioFixes();
    suite7_apfSafetyAndSmoothSwitching();
    suite8_hearingSafetyAndControls();
    suite9_round3BugFixes();
    suite10_busSafetyAndPrePrepare();
    suite11_redesignFixes();
    std::printf("=== Result: %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
