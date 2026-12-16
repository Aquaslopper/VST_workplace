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

} // namespace

int main()
{
    std::printf("=== PSXVerb Headless ASan+UBSan Test Suite ===\n");
    suite1_tables();
    suite2_paramsAndState();
    suite3_presetsAndClocks();
    suite4_blocksAndFuzz();
    std::printf("=== Result: %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
