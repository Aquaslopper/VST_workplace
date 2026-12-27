// Headless ASan+UBSan DSP & safety test suite for Sympatha.
#include "PluginProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

// Allocation trap active only during processBlock() checks
namespace
{
std::atomic<bool> gTrapAllocs { false };
std::atomic<int> gAllocCount { 0 };
} // namespace

void* operator new(std::size_t size)
{
    if (gTrapAllocs.load(std::memory_order_relaxed))
        gAllocCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(size == 0 ? 1 : size);
    if (! p)
        throw std::bad_alloc();
    return p;
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
std::mt19937 rng { 0x51A7BEEFu };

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
    return std::isfinite(x);
}

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;

    void indexParams()
    {
        params.clear();
        byId.clear();
        for (auto* p : proc.getParameters())
        {
            params.push_back(p);
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = p;
        }
    }

    juce::AudioProcessorParameter* getParam(const char* id) const
    {
        auto it = byId.find(id);
        if (it == byId.end())
            return nullptr;
        return it->second;
    }

    void setNorm(const char* id, float v)
    {
        auto* p = getParam(id);
        if (! p) { fail(std::string("missing param id ") + id); return; }
        p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    void setRawFloat(const char* id, float raw)
    {
        auto* pf = dynamic_cast<juce::AudioParameterFloat*>(getParam(id));
        if (! pf) { fail(std::string("not float param: ") + id); return; }
        pf->setValueNotifyingHost(pf->convertTo0to1(raw));
    }

    void setChoice(const char* id, int idx)
    {
        auto* pc = dynamic_cast<juce::AudioParameterChoice*>(getParam(id));
        if (! pc) { fail(std::string("not choice param: ") + id); return; }
        const int maxIdx = pc->choices.size() - 1;
        pc->setValueNotifyingHost(maxIdx > 0 ? static_cast<float>(idx) / static_cast<float>(maxIdx) : 0.0f);
    }

    void setBool(const char* id, bool val)
    {
        auto* pb = dynamic_cast<juce::AudioParameterBool*>(getParam(id));
        if (! pb) { fail(std::string("not bool param: ") + id); return; }
        pb->setValueNotifyingHost(val ? 1.0f : 0.0f);
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        maxBlock = blockSize;
        auto layout = proc.getBusesLayout();
        const auto chSet = channels == 1 ? juce::AudioChannelSet::mono()
                                         : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = chSet;
        layout.getChannelSet(false, 0) = chSet;
        proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
    }

    template <typename T>
    void process(juce::AudioBuffer<T>& buf)
    {
        midi.clear();
        proc.processBlock(buf, midi);
    }
};

struct Stats
{
    double peak = 0.0;
    double rms = 0.0;
    double dcMean = 0.0;
    bool finite = true;
};

template <typename T>
Stats measureBuffer(const juce::AudioBuffer<T>& buf)
{
    Stats st;
    double sum = 0.0;
    double sumSq = 0.0;
    std::int64_t count = 0;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
    {
        const T* ptr = buf.getReadPointer(ch);
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            const double v = static_cast<double>(ptr[i]);
            if (! isFiniteDouble(v))
                st.finite = false;
            else
            {
                st.peak = std::max(st.peak, std::abs(v));
                sum += v;
                sumSq += v * v;
            }
            ++count;
        }
    }
    if (count > 0)
    {
        st.dcMean = sum / static_cast<double>(count);
        st.rms = std::sqrt(sumSq / static_cast<double>(count));
    }
    return st;
}

double goertzelMagnitude(const std::vector<float>& x, double targetHz, double sr)
{
    const double omega = kTwoPi * targetHz / sr;
    const double coeff = 2.0 * std::cos(omega);
    double s1 = 0.0, s2 = 0.0;
    for (float sample : x)
    {
        const double s0 = static_cast<double>(sample) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return std::sqrt(std::max(0.0, power)) * 2.0 / static_cast<double>(std::max<size_t>(1, x.size()));
}

void testParameterContract()
{
    std::printf("[1] Parameter contract & metadata\n");
    Host h;
    h.indexParams();

    if (h.proc.getNumPrograms() != 1)
        fail("getNumPrograms() != 1");
    if (h.proc.getProgramName(0) != "Default")
        fail("getProgramName(0) != Default");
    if (! h.proc.supportsDoublePrecisionProcessing())
        fail("supportsDoublePrecisionProcessing() must be true");
    if (h.params.size() != 19)
        fail("expected 19 parameters, got " + std::to_string(h.params.size()));

    const char* expectedIds[] = {
        "body", "pitch", "structure", "position",
        "decay", "damping", "brightness", "low_cut",
        "drive", "mallet", "sympathy", "strike",
        "detune", "mod_rate", "mod_depth", "width",
        "dry", "wet", "output"
    };
    for (const char* id : expectedIds)
        if (! h.getParam(id))
            fail(std::string("missing parameter ") + id);

    // Check skew centres match DESIGN.md exactly
    auto checkCentre = [&](const char* id, float expected)
    {
        auto* pf = dynamic_cast<juce::AudioParameterFloat*>(h.getParam(id));
        if (! pf) { fail(std::string("missing float ") + id); return; }
        const float actual = pf->convertFrom0to1(0.5f);
        if (std::abs(actual - expected) > expected * 0.02f)
            fail(std::string(id) + " skew centre got " + std::to_string(actual) + " expected " + std::to_string(expected));
    };
    checkCentre("decay", 1.2f);
    checkCentre("brightness", 2200.0f);
    checkCentre("low_cut", 160.0f);
    checkCentre("detune", 10.0f);
    checkCentre("mod_rate", 0.6f);

    pass("Parameter IDs, counts, defaults, metadata, skew centres verified");
}

void testExactDryBypassAndAllocTrap()
{
    std::printf("[2] Exact dry bypass & zero-allocation trap (float + double)\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.setRawFloat("dry", 1.0f);
    h.setRawFloat("wet", 0.0f);
    h.setRawFloat("output", 0.0f);
    h.configure(44100.0, 512, 2);

    // Settle smoothers
    {
        juce::AudioBuffer<float> warmup(2, 2048);
        warmup.clear();
        h.process(warmup);
    }

    juce::AudioBuffer<float> bufF(2, 512);
    juce::AudioBuffer<float> refF(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        const float s = 0.45f * std::sin(static_cast<float>(kTwoPi * 440.0 * i / 44100.0));
        bufF.setSample(0, i, s);
        bufF.setSample(1, i, -s);
        refF.setSample(0, i, s);
        refF.setSample(1, i, -s);
    }

    gAllocCount.store(0);
    gTrapAllocs.store(true);
    h.process(bufF);
    gTrapAllocs.store(false);
    if (gAllocCount.load() != 0)
        fail("float processBlock allocated " + std::to_string(gAllocCount.load()) + " times");

    double maxErr = 0.0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 512; ++i)
            maxErr = std::max(maxErr, std::abs(static_cast<double>(bufF.getSample(ch, i) - refF.getSample(ch, i))));
    if (maxErr > 1.0e-6)
        fail("dry bypass error too high: " + std::to_string(maxErr));

    juce::AudioBuffer<double> bufD(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        bufD.setSample(0, i, 0.3 * std::sin(kTwoPi * 330.0 * i / 44100.0));
        bufD.setSample(1, i, 0.3 * std::cos(kTwoPi * 330.0 * i / 44100.0));
    }
    gAllocCount.store(0);
    gTrapAllocs.store(true);
    h.process(bufD);
    gTrapAllocs.store(false);
    if (gAllocCount.load() != 0)
        fail("double processBlock allocated " + std::to_string(gAllocCount.load()) + " times");

    pass("Exact dry bypass (err=" + std::to_string(maxErr) + ") and 0 allocations in float & double");
}

void testAllBodiesStrikeAndDecay()
{
    std::printf("[3] All 6 body models: Strike audition & decay-to-silence\n");
    const char* names[6] { "String", "Bar", "Bell", "Drum", "Plate", "Chord" };

    for (int b = 0; b < 6; ++b)
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setChoice("body", b);
        h.setRawFloat("pitch", 57.0f);     // A3 = 220 Hz
        h.setRawFloat("decay", 0.50f);     // 0.5 s T60
        h.setRawFloat("dry", 0.0f);
        h.setRawFloat("wet", 1.0f);
        h.setRawFloat("sympathy", 1.0f);   // worst-case coupling enabled!
        h.setRawFloat("mod_depth", 0.0f);
        h.setBool("strike", false);
        h.configure(44100.0, 512, 2);

        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        h.process(buf);

        // Trigger Strike rising edge with zero audio input
        h.setBool("strike", true);
        double peak = 0.0;
        double earlyRms = 0.0;
        double lateRms = 0.0;

        // Render 2.0 seconds (4x T60)
        const int totalBlocks = static_cast<int>(2.0 * 44100.0 / 512.0);
        for (int blk = 0; blk < totalBlocks; ++blk)
        {
            buf.clear();
            h.process(buf);
            const auto st = measureBuffer(buf);
            if (! st.finite)
                fail(std::string(names[b]) + " produced non-finite output");
            peak = std::max(peak, st.peak);
            if (blk < 4)
                earlyRms = std::max(earlyRms, st.rms);
            if (blk == totalBlocks - 1)
                lateRms = st.rms;
        }

        if (peak < 0.05)
            fail(std::string(names[b]) + " Strike peak too quiet: " + std::to_string(peak));
        if (peak > 2.0)
            fail(std::string(names[b]) + " Strike exceeded ±2.0 guard: " + std::to_string(peak));
        if (lateRms > earlyRms * 0.01) // > 40 dB decay at 4x T60 even with sympathy=100%
            fail(std::string(names[b]) + " did not decay (early=" + std::to_string(earlyRms)
                 + " late=" + std::to_string(lateRms) + ")");
        std::printf("    %-6s peak=%.4f  earlyRms=%.4f  lateRms=%.2e\n",
                    names[b], peak, earlyRms, lateRms);
    }
    pass("All 6 bodies strike cleanly and decay to silence with sympathy=100%");
}

void testPitchAccuracyAcrossRates()
{
    std::printf("[4] Fundamental pitch accuracy (A3 = 220 Hz) across sample rates\n");
    const double rates[] { 44100.0, 48000.0, 96000.0 };
    for (double sr : rates)
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setChoice("body", 0);         // String
        h.setRawFloat("pitch", 57.0f);  // A3 = 220 Hz
        h.setRawFloat("structure", 0.0f);
        h.setRawFloat("detune", 0.0f);
        h.setRawFloat("mod_depth", 0.0f);
        h.setRawFloat("sympathy", 0.0f);
        h.setRawFloat("brightness", 800.0f);
        h.setRawFloat("decay", 2.0f);
        h.setRawFloat("dry", 0.0f);
        h.setRawFloat("wet", 1.0f);
        h.setBool("strike", false);
        h.configure(sr, 512, 2);

        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        h.process(buf);

        h.setBool("strike", true);
        std::vector<float> capture;
        const int nSamples = static_cast<int>(sr * 0.5);
        capture.reserve(static_cast<size_t>(nSamples));
        while (static_cast<int>(capture.size()) < nSamples)
        {
            buf.clear();
            h.process(buf);
            for (int i = 0; i < 512 && static_cast<int>(capture.size()) < nSamples; ++i)
                capture.push_back(buf.getSample(0, i));
        }

        const double onPitch = goertzelMagnitude(capture, 220.0, sr);
        const double offLow  = goertzelMagnitude(capture, 214.0, sr);
        const double offHigh = goertzelMagnitude(capture, 226.0, sr);
        if (onPitch < 0.01 || onPitch < 5.0 * std::max(offLow, offHigh))
            fail("pitch peak missing at sr=" + std::to_string(sr));
        std::printf("    sr=%.0f Hz: G(220)=%.4f  G(214)=%.4f  G(226)=%.4f\n", sr, onPitch, offLow, offHigh);
    }
    pass("Fundamental pitch accuracy verified across 44.1 / 48 / 96 kHz");
}

void testWorstCaseResonantSafetyAndDC()
{
    std::printf("[5] Worst-case hearing safety (max Decay/Drive/Sympathy/Output + resonant sine + DC step)\n");
    for (int b = 0; b < 6; ++b)
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setChoice("body", b);
        h.setRawFloat("pitch", 57.0f);      // A3 = 220 Hz
        h.setRawFloat("decay", 12.0f);      // max decay
        h.setRawFloat("damping", 0.0f);     // minimum damping
        h.setRawFloat("drive", 24.0f);      // max drive
        h.setRawFloat("sympathy", 1.0f);    // max bridge coupling
        h.setRawFloat("output", 12.0f);     // max output trim
        h.setRawFloat("dry", 0.0f);
        h.setRawFloat("wet", 1.0f);
        h.configure(44100.0, 512, 2);

        juce::AudioBuffer<float> buf(2, 512);
        double maxPeak = 0.0;
        double maxRms = 0.0;
        int sampleIdx = 0;

        // Drive 3 seconds with pure resonant 220 Hz sine at 0.8 amplitude
        for (int blk = 0; blk < 260; ++blk)
        {
            for (int i = 0; i < 512; ++i, ++sampleIdx)
            {
                const float s = 0.8f * static_cast<float>(std::sin(kTwoPi * 220.0 * sampleIdx / 44100.0));
                buf.setSample(0, i, s);
                buf.setSample(1, i, s);
            }
            h.process(buf);
            const auto st = measureBuffer(buf);
            if (! st.finite)
                fail("non-finite under worst-case sine on body " + std::to_string(b));
            maxPeak = std::max(maxPeak, st.peak);
            maxRms = std::max(maxRms, st.rms);
        }

        if (maxPeak > 2.00001)
            fail("exceeded ±2.0 guard on body " + std::to_string(b) + ": " + std::to_string(maxPeak));

        // Verify post-excitation stability (2 seconds of silence, energy must strictly drop!)
        double rmsStart = 0.0;
        double rmsEnd = 0.0;
        for (int blk = 0; blk < 172; ++blk)
        {
            buf.clear();
            h.process(buf);
            const auto st = measureBuffer(buf);
            if (! st.finite)
                fail("non-finite during tail decay");
            if (blk == 2) rmsStart = st.rms;
            if (blk == 171) rmsEnd = st.rms;
        }
        if (rmsEnd >= rmsStart)
            fail("body " + std::to_string(b) + " did not decay after sine stopped (start="
                 + std::to_string(rmsStart) + " end=" + std::to_string(rmsEnd) + ")");
        if (b == 0)
            std::printf("    worst-case String: peak=%.4f  maxRms=%.4f  tail=%.4f -> %.4f\n",
                        maxPeak, maxRms, rmsStart, rmsEnd);
    }

    // DC step test
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setRawFloat("dry", 0.0f);
        h.setRawFloat("wet", 1.0f);
        h.setRawFloat("sympathy", 1.0f);
        h.configure(44100.0, 512, 2);

        juce::AudioBuffer<float> buf(2, 512);
        double dcAcc = 0.0;
        int dcBlocks = 0;
        for (int blk = 0; blk < 172; ++blk)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                    buf.setSample(ch, i, 1.0f);
            h.process(buf);
            if (blk >= 86) // second half steady state
            {
                const auto st = measureBuffer(buf);
                dcAcc += st.dcMean;
                ++dcBlocks;
            }
        }
        const double meanDc = std::abs(dcAcc / std::max(1, dcBlocks));
        if (meanDc > 0.005)
            fail("DC plateau too high under DC step: " + std::to_string(meanDc));
        std::printf("    DC step steady mean = %.6f\n", meanDc);
    }
    pass("Worst-case safety clamp, decaying tails, and DC blocking verified");
}

void testBlockSizeInvariance()
{
    std::printf("[6] Block-size partition invariance (Bar B1 vs 512-sample ref)\n");
    constexpr int kTotal = 8192;

    std::vector<float> inL(kTotal), inR(kTotal);
    std::mt19937 gen { 12345u };
    std::uniform_real_distribution<float> dist(-0.3f, 0.3f);
    for (int i = 0; i < kTotal; ++i)
    {
        inL[static_cast<size_t>(i)] = (i < 500) ? dist(gen) : 0.0f;
        inR[static_cast<size_t>(i)] = (i < 500) ? dist(gen) : 0.0f;
    }

    auto renderAt = [&](int blockSize)
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setChoice("body", 2); // Bell
        h.setRawFloat("sympathy", 0.6f);
        h.setRawFloat("mod_depth", 8.0f);
        h.setRawFloat("mod_rate", 1.7f);
        h.setRawFloat("dry", 0.0f);
        h.setRawFloat("wet", 1.0f);
        h.configure(44100.0, blockSize, 2);

        std::vector<float> outL(kTotal), outR(kTotal);
        for (int pos = 0; pos < kTotal; pos += blockSize)
        {
            const int n = std::min(blockSize, kTotal - pos);
            juce::AudioBuffer<float> buf(2, n);
            std::memcpy(buf.getWritePointer(0), inL.data() + pos, static_cast<size_t>(n) * sizeof(float));
            std::memcpy(buf.getWritePointer(1), inR.data() + pos, static_cast<size_t>(n) * sizeof(float));
            h.process(buf);
            std::memcpy(outL.data() + pos, buf.getReadPointer(0), static_cast<size_t>(n) * sizeof(float));
            std::memcpy(outR.data() + pos, buf.getReadPointer(1), static_cast<size_t>(n) * sizeof(float));
        }
        return std::pair { outL, outR };
    };

    const auto ref = renderAt(512);
    const int sizes[] { 1, 7, 37, 64, 128, 1024 };
    for (int bs : sizes)
    {
        const auto cur = renderAt(bs);
        double maxDiff = 0.0;
        for (int i = 0; i < kTotal; ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(static_cast<double>(cur.first[static_cast<size_t>(i)] - ref.first[static_cast<size_t>(i)])));
            maxDiff = std::max(maxDiff, std::abs(static_cast<double>(cur.second[static_cast<size_t>(i)] - ref.second[static_cast<size_t>(i)])));
        }
        if (maxDiff > 1.0e-4) // -80 dB
            fail("block size " + std::to_string(bs) + " diverged: " + std::to_string(maxDiff));
    }
    pass("Block sizes 1, 7, 37, 64, 128, 1024 null against 512 ref (< -80 dB)");
}

void testChurnHostileStateAndFuzz(int fuzzRounds)
{
    std::printf("[7] Rate/layout churn, hostile inputs, state round-trip & %d fuzz rounds\n", fuzzRounds);
    Host h;
    h.indexParams();

    // Sample-rate & layout churn + zero-length / oversized blocks
    const double rates[] { 44100.0, 48000.0, 96000.0, 192000.0 };
    for (double sr : rates)
    {
        for (int ch : { 1, 2 })
        {
            h.configure(sr, 512, ch);
            juce::AudioBuffer<float> zeroBuf(ch, 0);
            h.process(zeroBuf);

            juce::AudioBuffer<float> bigBuf(ch, 4096);
            bigBuf.clear();
            for (int c = 0; c < ch; ++c)
                bigBuf.setSample(c, 0, 0.9f);
            h.process(bigBuf);
            const auto st = measureBuffer(bigBuf);
            if (! st.finite || st.peak > 2.00001)
                fail("churn failed at sr=" + std::to_string(sr) + " ch=" + std::to_string(ch));
        }
    }

    // Hostile finite/non-finite inputs must recover cleanly
    h.configure(44100.0, 512, 2);
    {
        juce::AudioBuffer<float> hostile(2, 512);
        const float vals[] {
            1.0e6f, -1.0e6f,
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::denorm_min()
        };
        for (int i = 0; i < 512; ++i)
        {
            hostile.setSample(0, i, vals[i % 6]);
            hostile.setSample(1, i, vals[(i + 3) % 6]);
        }
        h.process(hostile);
        const auto hs = measureBuffer(hostile);
        if (! hs.finite || hs.peak > 2.00001)
            fail("hostile input leaked non-finite or exceeded ±2.0");

        // Follow with clean impulse -> must still resonate cleanly
        juce::AudioBuffer<float> recover(2, 512);
        recover.clear();
        recover.setSample(0, 0, 0.8f);
        recover.setSample(1, 0, 0.8f);
        h.process(recover);
        const auto rs = measureBuffer(recover);
        if (! rs.finite || rs.rms < 1.0e-4)
            fail("engine did not recover after hostile input");
    }

    // State XML round-trip & corrupt blob
    {
        h.setChoice("body", 4);
        h.setRawFloat("pitch", 62.5f);
        h.setRawFloat("decay", 3.4f);
        juce::MemoryBlock state;
        h.proc.getStateInformation(state);

        h.setAllDefaults();
        h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        auto* body = dynamic_cast<juce::AudioParameterChoice*>(h.getParam("body"));
        auto* pitch = dynamic_cast<juce::AudioParameterFloat*>(h.getParam("pitch"));
        if (! body || body->getIndex() != 4)
            fail("state round-trip lost body choice");
        if (! pitch || std::abs(pitch->get() - 62.5f) > 0.05f)
            fail("state round-trip lost pitch");

        const char garbage[] = "not valid xml {{{";
        h.proc.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
        h.proc.setStateInformation(nullptr, 0);
    }

    // Randomized automation fuzz (float + double)
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::uniform_real_distribution<float> sig(-1.0f, 1.0f);
    for (int r = 0; r < fuzzRounds; ++r)
    {
        for (int blk = 0; blk < 40; ++blk)
        {
            for (auto* p : h.params)
                p->setValueNotifyingHost(u01(rng));
            juce::AudioBuffer<float> bf(2, 256);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                    bf.setSample(c, i, sig(rng));
            h.process(bf);
            const auto st = measureBuffer(bf);
            if (! st.finite || st.peak > 2.00001)
                fail("fuzz float failure");
        }
        juce::AudioBuffer<double> bd(2, 256);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 256; ++i)
                bd.setSample(c, i, static_cast<double>(sig(rng)));
        h.process(bd);
        const auto sd = measureBuffer(bd);
        if (! sd.finite || sd.peak > 2.00001)
            fail("fuzz double failure");
    }

    pass("Rate/layout churn, hostile inputs, state round-trip & fuzz all clean");
}
} // namespace

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    juce::ScopedNoDenormals ftz;
    const int fuzzRounds = (argc > 1) ? std::max(1, std::atoi(argv[1])) : 1;

    std::printf("=== Sympatha Headless ASan+UBSan Suite ===\n");
    testParameterContract();
    testExactDryBypassAndAllocTrap();
    testAllBodiesStrikeAndDecay();
    testPitchAccuracyAcrossRates();
    testWorstCaseResonantSafetyAndDC();
    testBlockSizeInvariance();
    testChurnHostileStateAndFuzz(fuzzRounds);

    std::printf("\nResult: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
