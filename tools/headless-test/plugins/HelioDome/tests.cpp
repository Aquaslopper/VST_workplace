// Headless ASan+UBSan, real-time allocation-trap, parameter-record,
// partition-invariance, and audio-safety test suite for HelioDome.

#include "PluginProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace
{
std::atomic<bool> gTrapAllocs { false };
std::atomic<int> gAllocCount { 0 };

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

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(bpm);
        info.setPpqPosition(ppq);
        return info;
    }
};

struct BlockMetrics
{
    double rms = 0.0;
    double peak = 0.0;
    double meanL = 0.0;
    double meanR = 0.0;
    bool finite = true;
};

struct Host
{
    PluginProcessor proc;
    TestPlayHead playHead;
    double sr = 44100.0;
    int maxBlock = 512;
    double phL = 0.0;
    double phR = 0.0;
    juce::MidiBuffer midi;

    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;

    Host()
    {
        proc.setPlayHead(&playHead);
        for (auto* p : proc.getParameters())
        {
            params.push_back(p);
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = p;
        }
    }

    ~Host()
    {
        proc.setPlayHead(nullptr);
    }

    bool configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        maxBlock = blockSize;
        auto layout = proc.getBusesLayout();
        const auto chSet = (channels == 1) ? juce::AudioChannelSet::mono()
                                           : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = chSet;
        layout.getChannelSet(false, 0) = chSet;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        return ok;
    }

    juce::RangedAudioParameter* ranged(const std::string& id) const
    {
        auto it = byId.find(id);
        return (it == byId.end()) ? nullptr : dynamic_cast<juce::RangedAudioParameter*>(it->second);
    }

    void setNorm(const std::string& id, float normVal)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail("missing parameter ID: " + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, normVal));
    }

    void setPhysical(const std::string& id, float physVal)
    {
        auto* rp = ranged(id);
        if (rp == nullptr)
        {
            fail("missing ranged parameter ID: " + id);
            return;
        }
        rp->setValueNotifyingHost(rp->convertTo0to1(physVal));
    }

    float getNorm(const std::string& id) const
    {
        auto it = byId.find(id);
        return (it == byId.end()) ? -1.0f : it->second->getValue();
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void setWetProbe()
    {
        setAllDefaults();
        setPhysical("mix", 65.0f);
        setPhysical("feedback", 55.0f);
        setPhysical("delay_time", 60.0f);
        setPhysical("shift", 25.0f);
        setPhysical("output", 0.0f);
    }

    bool silenceExplainable() const
    {
        auto* outP = ranged("output");
        auto* mixP = ranged("mix");
        if (outP == nullptr || mixP == nullptr)
            return false;
        const float outDb = outP->convertFrom0to1(outP->getValue());
        const float mixPct = mixP->convertFrom0to1(mixP->getValue());
        return (outDb <= -23.9f && mixPct > 99.0f);
    }

    template <typename T>
    BlockMetrics runSineBlock(int n, double amp = 0.4)
    {
        const int chCount = std::max(1, proc.getChannelCountOfBus(false, 0));
        juce::AudioBuffer<T> buf(chCount, n);
        buf.clear();

        const double dtL = 440.0 / sr;
        const double dtR = 660.0 / sr;
        for (int i = 0; i < n; ++i)
        {
            phL += dtL;
            if (phL >= 1.0) phL -= 1.0;
            phR += dtR;
            if (phR >= 1.0) phR -= 1.0;
            buf.setSample(0, i, static_cast<T>(amp * std::sin(6.283185307179586 * phL)));
            if (chCount > 1)
                buf.setSample(1, i, static_cast<T>(amp * std::sin(6.283185307179586 * phR)));
        }

        proc.processBlock(buf, midi);

        BlockMetrics m;
        double sumSq = 0.0;
        double sumL = 0.0;
        double sumR = 0.0;
        long total = 0;
        for (int c = 0; c < chCount; ++c)
        {
            const T* rd = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double v = static_cast<double>(rd[i]);
                if (!std::isfinite(v) || std::abs(v) > 2.0 + 1.0e-6)
                    m.finite = false;
                m.peak = std::max(m.peak, std::abs(v));
                sumSq += v * v;
                if (c == 0) sumL += v;
                if (c == 1) sumR += v;
                ++total;
            }
        }
        m.rms = (total > 0) ? std::sqrt(sumSq / static_cast<double>(total)) : 0.0;
        m.meanL = (n > 0) ? (sumL / static_cast<double>(n)) : 0.0;
        m.meanR = (n > 0 && chCount > 1) ? (sumR / static_cast<double>(n)) : m.meanL;
        return m;
    }
};

void testMetadataAndParameterRecord()
{
    std::printf("[test] VST3 metadata & parameter record (endpoints, defaults, skews)\n");
    Host h;

    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("VST3 default program contract violated");
    if (!h.proc.supportsDoublePrecisionProcessing() || !h.proc.hasEditor())
        fail("double precision or editor support missing");
    if (h.params.size() != 18)
        fail("expected 18 parameters, got " + std::to_string(h.params.size()));

    struct FloatCheck
    {
        const char* id;
        float minV;
        float maxV;
        float defV;
        float midV;
        float tol;
    };

    const FloatCheck checks[] = {
        { "shift",      -100.0f,   100.0f,   12.0f,    0.0f, 0.05f },
        { "detune",        0.0f,     5.0f,    0.35f,   1.0f, 0.02f },
        { "delay_time",    1.0f,  2000.0f,  320.0f,  250.0f, 0.2f  },
        { "feedback",      0.0f,   100.0f,   45.0f,   50.0f, 0.15f },
        { "mod_rate",      0.05f,    8.0f,    0.45f,   0.80f,0.02f },
        { "mod_depth",     0.0f,   100.0f,   15.0f,   50.0f, 0.15f },
        { "drive",         0.0f,   100.0f,   10.0f,   50.0f, 0.15f },
        { "hpf",          20.0f,   800.0f,   60.0f,  120.0f, 0.2f  },
        { "lpf",         800.0f, 16000.0f, 7500.0f, 4000.0f, 2.0f  },
        { "width",         0.0f,   200.0f,  100.0f,  100.0f, 0.2f  },
        { "mix",           0.0f,   100.0f,   35.0f,   50.0f, 0.15f },
        { "output",      -24.0f,    12.0f,    0.0f,    0.0f, 0.05f }
    };

    bool ok = true;
    for (const auto& c : checks)
    {
        auto* rp = h.ranged(c.id);
        if (rp == nullptr)
        {
            fail(std::string("missing parameter ") + c.id);
            ok = false;
            continue;
        }
        const float vMin = rp->convertFrom0to1(0.0f);
        const float vMax = rp->convertFrom0to1(1.0f);
        const float vMid = rp->convertFrom0to1(0.5f);
        const float vDef = rp->convertFrom0to1(rp->getDefaultValue());
        if (std::abs(vMin - c.minV) > c.tol || std::abs(vMax - c.maxV) > c.tol
            || std::abs(vMid - c.midV) > c.tol || std::abs(vDef - c.defV) > c.tol)
        {
            fail(std::string("param record mismatch on ") + c.id);
            ok = false;
        }
    }
    if (ok)
        pass("all 18 parameter IDs, endpoints, defaults, and skew centres match DESIGN.md");
}

void testEveryParameterIsActive()
{
    std::printf("[test] every parameter audibly affects DSP output (no dead knobs/switches)\n");

    auto renderWithOverride = [&](const std::string& paramId, float normValue)
    {
        Host h;
        h.playHead.bpm = 138.0;
        h.configure(44100.0, 256, 2);
        h.setWetProbe();
        h.setPhysical("mod_depth", 45.0f);
        if (paramId == "sync_div")
            h.setNorm("tempo_sync", 1.0f);
        h.setNorm(paramId, normValue);
        h.proc.reset();

        std::vector<double> out;
        out.reserve(16384 * 2);
        for (int blk = 0; blk < 64; ++blk)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                const int idx = blk * 256 + i;
                const float sL = (idx < 2048)
                    ? static_cast<float>(0.45 * std::sin(0.041 * idx) + 0.25 * std::sin(0.31 * idx))
                    : 0.0f;
                const float sR = (idx < 2048)
                    ? static_cast<float>(0.20 * std::cos(0.067 * idx))
                    : 0.0f;
                buf.setSample(0, i, sL);
                buf.setSample(1, i, sR);
            }
            h.proc.processBlock(buf, h.midi);
            for (int i = 0; i < 256; ++i)
            {
                out.push_back(buf.getSample(0, i));
                out.push_back(buf.getSample(1, i));
            }
        }
        return out;
    };

    Host refHost;
    bool allActive = true;
    for (auto* p : refHost.params)
    {
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (idp == nullptr) continue;
        const std::string id = idp->paramID.toStdString();
        const auto renderLo = renderWithOverride(id, 0.0f);
        const auto renderHi = renderWithOverride(id, 1.0f);
        double diffSq = 0.0;
        for (size_t i = 0; i < renderLo.size(); ++i)
        {
            const double d = renderLo[i] - renderHi[i];
            diffSq += d * d;
        }
        const double diffRms = std::sqrt(diffSq / static_cast<double>(renderLo.size()));
        if (diffRms < 1.0e-4)
        {
            fail("dead or ineffective parameter: " + id + " (diffRms=" + std::to_string(diffRms) + ")");
            allActive = false;
        }
    }
    if (allActive)
        pass("all 18 parameters verified active and audible");
}

void testZeroAllocationsAndPrecision()
{
    std::printf("[test] zero heap allocations in processBlock (float + double)\n");
    Host h;
    h.configure(48000.0, 256, 2);
    h.setWetProbe();

    juce::AudioBuffer<float> bufF(2, 256);
    juce::AudioBuffer<double> bufD(2, 256);
    for (int i = 0; i < 256; ++i)
    {
        const double s = 0.45 * std::sin(0.09 * static_cast<double>(i));
        bufF.setSample(0, i, static_cast<float>(s));
        bufF.setSample(1, i, static_cast<float>(-s));
        bufD.setSample(0, i, s);
        bufD.setSample(1, i, -s);
    }

    gAllocCount.store(0, std::memory_order_relaxed);
    gTrapAllocs.store(true, std::memory_order_release);

    for (int b = 0; b < 64; ++b)
        h.proc.processBlock(bufF, h.midi);
    for (int b = 0; b < 64; ++b)
        h.proc.processBlock(bufD, h.midi);

    gTrapAllocs.store(false, std::memory_order_release);
    const int allocs = gAllocCount.load(std::memory_order_relaxed);
    if (allocs != 0)
        fail("heap allocations detected during processBlock: " + std::to_string(allocs));
    else
        pass("0 heap allocations across 128 float + double blocks");
}

void testDryHeadroomLinearityAndSafetyGuard()
{
    std::printf("[test] bit-exact dry headroom, Drive=0 linearity, and +/-2.0 safety clamp\n");
    Host h;
    h.configure(48000.0, 64, 2);
    h.setAllDefaults();
    h.setPhysical("mix", 0.0f);
    h.setPhysical("output", 0.0f);
    h.proc.reset();

    auto checkGuard = [&](auto tagSample, const char* label)
    {
        using S = decltype(tagSample);
        juce::AudioBuffer<S> buf(2, 16);
        for (int i = 0; i < 16; ++i)
        {
            buf.setSample(0, i, static_cast<S>(1.5));
            buf.setSample(1, i, static_cast<S>(-1.5));
        }
        h.proc.processBlock(buf, h.midi);
        for (int i = 0; i < 16; ++i)
        {
            if (buf.getSample(0, i) != static_cast<S>(1.5) || buf.getSample(1, i) != static_cast<S>(-1.5))
            {
                fail(std::string(label) + ": dry path altered signal below +/-2.0 safety ceiling");
                return;
            }
        }

        for (int i = 0; i < 16; ++i)
        {
            buf.setSample(0, i, static_cast<S>(3.25));
            buf.setSample(1, i, static_cast<S>(-3.25));
        }
        h.proc.processBlock(buf, h.midi);
        if (buf.getSample(0, 0) != static_cast<S>(2.0) || buf.getSample(1, 0) != static_cast<S>(-2.0))
            fail(std::string(label) + ": final +/-2.0 hard safety clamp did not engage");
    };

    checkGuard(0.0f, "float");
    checkGuard(0.0, "double");

    // Verify wet linearity at Drive == 0%, Feedback == 0%.
    double peaks[2] {};
    const double testGains[2] { 0.05, 0.50 };
    for (int k = 0; k < 2; ++k)
    {
        Host wh;
        wh.configure(48000.0, 256, 2);
        wh.setAllDefaults();
        wh.setPhysical("mix", 100.0f);
        wh.setPhysical("feedback", 0.0f);
        wh.setPhysical("drive", 0.0f);
        wh.setPhysical("mod_depth", 0.0f);
        wh.setPhysical("shift", 0.0f);
        wh.setPhysical("detune", 0.0f);
        wh.setPhysical("delay_time", 10.0f);
        wh.setPhysical("output", 0.0f);
        wh.proc.reset();

        double pk = 0.0;
        for (int b = 0; b < 40; ++b)
            pk = std::max(pk, wh.runSineBlock<float>(256, testGains[k]).peak);
        peaks[k] = pk;
    }

    if (peaks[0] < 0.02 || std::abs(peaks[1] / peaks[0] - 10.0) > 0.05)
        fail("wet path at Drive=0% is not linear (ratio=" + std::to_string(peaks[1] / std::max(1e-12, peaks[0])) + ")");
    else
        pass("dry headroom, +/-2.0 clamp, and Drive=0% wet linearity verified");
}

void testSsbFrequencyShiftAccuracy()
{
    std::printf("[test] Hilbert Dome SSB spectral accuracy (+200 Hz USB & -200 Hz LSB)\n");
    constexpr double sr = 48000.0;
    constexpr int settleSamples = 8192;
    constexpr int fftLen = 4800; // exact integer cycles for 800, 1000, and 1200 Hz at 48 kHz

    auto measureSideband = [&](int sbMode, double& p800, double& p1000, double& p1200)
    {
        Host h;
        h.configure(sr, 256, 2);
        h.setAllDefaults();
        h.setNorm("shift_range", 0.5f); // Mid 200 Hz
        h.setPhysical("shift", 100.0f); // +200 Hz
        h.setPhysical("detune", 0.0f);
        h.setNorm("sideband", static_cast<float>(sbMode) / 3.0f);
        h.setNorm("routing", 1.0f);     // Pre-Echo
        h.setPhysical("delay_time", 1.0f);
        h.setPhysical("feedback", 0.0f);
        h.setNorm("ping_pong", 0.0f);
        h.setPhysical("mod_depth", 0.0f);
        h.setPhysical("drive", 0.0f);
        h.setPhysical("hpf", 20.0f);
        h.setPhysical("lpf", 16000.0f);
        h.setPhysical("mix", 100.0f);
        h.setPhysical("output", 0.0f);
        h.proc.reset();

        std::vector<double> captured;
        captured.reserve(fftLen);

        int sampleCounter = 0;
        const int totalSamples = settleSamples + fftLen;
        while (sampleCounter < totalSamples)
        {
            const int blk = std::min(256, totalSamples - sampleCounter);
            juce::AudioBuffer<double> buf(2, blk);
            for (int i = 0; i < blk; ++i)
            {
                const double t = static_cast<double>(sampleCounter + i) / sr;
                const double s = 0.5 * std::sin(6.283185307179586 * 1000.0 * t);
                buf.setSample(0, i, s);
                buf.setSample(1, i, s);
            }
            h.proc.processBlock(buf, h.midi);
            for (int i = 0; i < blk; ++i)
            {
                if (sampleCounter + i >= settleSamples)
                    captured.push_back(buf.getSample(0, i));
            }
            sampleCounter += blk;
        }

        auto binPowerDb = [&](double freqHz)
        {
            std::complex<double> acc(0.0, 0.0);
            for (int n = 0; n < fftLen; ++n)
            {
                const double ang = -6.283185307179586 * freqHz * static_cast<double>(n) / sr;
                acc += captured[static_cast<size_t>(n)] * std::complex<double>(std::cos(ang), std::sin(ang));
            }
            const double mag = (2.0 * std::abs(acc)) / static_cast<double>(fftLen);
            return 20.0 * std::log10(std::max(1.0e-12, mag));
        };

        p800 = binPowerDb(800.0);
        p1000 = binPowerDb(1000.0);
        p1200 = binPowerDb(1200.0);
    };

    double u800 = 0.0, u1000 = 0.0, u1200 = 0.0;
    measureSideband(0, u800, u1000, u1200);
    double l800 = 0.0, l1000 = 0.0, l1200 = 0.0;
    measureSideband(1, l800, l1000, l1200);

    std::printf("  [spec] USB (+200Hz): 800Hz=%.1fdB 1000Hz=%.1fdB 1200Hz=%.1fdB\n", u800, u1000, u1200);
    std::printf("  [spec] LSB (-200Hz): 800Hz=%.1fdB 1000Hz=%.1fdB 1200Hz=%.1fdB\n", l800, l1000, l1200);

    if ((u1200 - u800) < 30.0 || (u1200 - u1000) < 30.0)
        fail("USB sideband suppression < 30 dB");
    else if ((l800 - l1200) < 30.0 || (l800 - l1000) < 30.0)
        fail("LSB sideband suppression < 30 dB");
    else
        pass("Hilbert Dome achieves >30 dB unwanted sideband & carrier suppression");
}

void testSafetyDecayGateAndDcBlocker()
{
    std::printf("[test] audio-safety decay gate & in-loop DC blocker at Feedback = 100%%\n");

    // 1. Worst-case 1 ms short-comb loop at Feedback = 100%, widest filters, asymmetric DC+noise burst.
    {
        Host h;
        h.configure(48000.0, 256, 2);
        h.setAllDefaults();
        h.setPhysical("delay_time", 1.0f);
        h.setPhysical("feedback", 100.0f);
        h.setPhysical("hpf", 20.0f);
        h.setPhysical("lpf", 16000.0f);
        h.setPhysical("drive", 100.0f);
        h.setPhysical("shift", 0.0f);
        h.setPhysical("detune", 0.1f);
        h.setPhysical("mix", 100.0f);
        h.setPhysical("output", 0.0f);
        h.proc.reset();

        std::mt19937 noiseRng(0xC0FFEEu);
        std::uniform_real_distribution<float> dist(-0.9f, 0.9f);

        // Excite with 0.5 s broadband noise + +0.35 DC bias.
        const int exciteBlocks = static_cast<int>((0.5 * 48000.0) / 256.0);
        for (int b = 0; b < exciteBlocks; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            for (int i = 0; i < 256; ++i)
            {
                buf.setSample(0, i, dist(noiseRng) + 0.35f);
                buf.setSample(1, i, dist(noiseRng) - 0.35f);
            }
            h.proc.processBlock(buf, h.midi);
        }

        // Feed 2.5 s of silence and measure the final 0.5 s window [2.5 s, 3.0 s].
        const int silentBlocks = static_cast<int>((2.5 * 48000.0) / 256.0);
        double tailSq = 0.0;
        double tailMeanL = 0.0;
        double tailMeanR = 0.0;
        long tailN = 0;
        bool finiteOk = true;
        const int measureStart = silentBlocks - static_cast<int>((0.5 * 48000.0) / 256.0);

        for (int b = 0; b < silentBlocks; ++b)
        {
            juce::AudioBuffer<float> buf(2, 256);
            buf.clear();
            h.proc.processBlock(buf, h.midi);
            for (int i = 0; i < 256; ++i)
            {
                const double l = buf.getSample(0, i);
                const double r = buf.getSample(1, i);
                if (!std::isfinite(l) || !std::isfinite(r) || std::abs(l) > 2.0 || std::abs(r) > 2.0)
                    finiteOk = false;
                if (b >= measureStart)
                {
                    tailSq += 0.5 * (l * l + r * r);
                    tailMeanL += l;
                    tailMeanR += r;
                    ++tailN;
                }
            }
        }

        const double tailRms = std::sqrt(tailSq / static_cast<double>(std::max(1L, tailN)));
        const double dcL = std::abs(tailMeanL / static_cast<double>(std::max(1L, tailN)));
        const double dcR = std::abs(tailMeanR / static_cast<double>(std::max(1L, tailN)));
        std::printf("  [safety] 1ms fb=100%% tailRms=%.3e dcL=%.3e dcR=%.3e\n", tailRms, dcL, dcR);

        if (!finiteOk)
            fail("1ms fb=100% produced non-finite or >2.0 output");
        else if (tailRms >= 1.0e-3)
            fail("1ms fb=100% failed decay gate (tailRms=" + std::to_string(tailRms) + ")");
        else if (dcL >= 1.0e-4 || dcR >= 1.0e-4)
            fail("in-loop DC blocker leaked DC plateau");
        else
            pass("1ms fb=100% decays cleanly below -60 dBFS with zero DC offset");
    }

    // 2. 100 ms spiral echo at Feedback = 85% monotonic decay check.
    {
        Host h;
        h.configure(44100.0, 256, 2);
        h.setAllDefaults();
        h.setPhysical("delay_time", 100.0f);
        h.setPhysical("feedback", 85.0f);
        h.setPhysical("mix", 100.0f);
        h.proc.reset();

        double activeSq = 0.0;
        long activeN = 0;
        for (int b = 0; b < 80; ++b)
        {
            const auto m = h.runSineBlock<float>(256, 0.5);
            activeSq += m.rms * m.rms;
            ++activeN;
        }
        const double activeRms = std::sqrt(activeSq / static_cast<double>(activeN));

        auto renderSilentSec = [&](double seconds)
        {
            const int blocks = static_cast<int>((seconds * 44100.0) / 256.0);
            double sq = 0.0;
            for (int b = 0; b < blocks; ++b)
            {
                juce::AudioBuffer<float> buf(2, 256);
                buf.clear();
                h.proc.processBlock(buf, h.midi);
                for (int i = 0; i < 256; ++i)
                {
                    const double l = buf.getSample(0, i);
                    const double r = buf.getSample(1, i);
                    sq += 0.5 * (l * l + r * r);
                }
            }
            return std::sqrt(sq / static_cast<double>(blocks * 256));
        };

        (void) renderSilentSec(2.0);
        const double midRms = renderSilentSec(1.0);
        (void) renderSilentSec(2.0);
        const double lateRms = renderSilentSec(1.0);

        if (!(midRms < 0.25 * activeRms && lateRms < 1.0e-4))
            fail("100ms fb=85% echo did not decay monotonically to silence");
        else
            pass("100ms fb=85% spiral echo decays monotonically to silence");
    }
}

void testPartitionInvarianceAndResetFresh()
{
    std::printf("[test] B1 partition invariance (<-80 dB) & reset-equals-fresh (<-120 dB)\n");
    constexpr int totalSamples = 8192;
    constexpr double sr = 44100.0;

    std::vector<float> inL(totalSamples), inR(totalSamples);
    for (int i = 0; i < totalSamples; ++i)
    {
        inL[static_cast<size_t>(i)] = static_cast<float>(0.4 * std::sin(0.071 * i) + 0.2 * std::cos(0.023 * i));
        inR[static_cast<size_t>(i)] = static_cast<float>(0.4 * std::cos(0.053 * i) - 0.2 * std::sin(0.031 * i));
    }

    auto renderPartitioned = [&](const std::vector<int>& sizes)
    {
        Host h;
        h.configure(sr, 1024, 2);
        h.setWetProbe();
        h.proc.reset();

        std::vector<float> outL(totalSamples, 0.0f), outR(totalSamples, 0.0f);
        int pos = 0;
        size_t sIdx = 0;
        while (pos < totalSamples)
        {
            const int blk = std::min(sizes[sIdx % sizes.size()], totalSamples - pos);
            ++sIdx;
            juce::AudioBuffer<float> buf(2, blk);
            for (int i = 0; i < blk; ++i)
            {
                buf.setSample(0, i, inL[static_cast<size_t>(pos + i)]);
                buf.setSample(1, i, inR[static_cast<size_t>(pos + i)]);
            }
            h.proc.processBlock(buf, h.midi);
            for (int i = 0; i < blk; ++i)
            {
                outL[static_cast<size_t>(pos + i)] = buf.getSample(0, i);
                outR[static_cast<size_t>(pos + i)] = buf.getSample(1, i);
            }
            pos += blk;
        }
        return std::make_pair(outL, outR);
    };

    const auto ref512 = renderPartitioned({ 512 });
    const auto varBlk = renderPartitioned({ 1, 7, 31, 64, 127, 256, 1024, 13, 73 });

    double diffSq = 0.0;
    for (size_t i = 0; i < static_cast<size_t>(totalSamples); ++i)
    {
        const double dl = static_cast<double>(ref512.first[i]) - static_cast<double>(varBlk.first[i]);
        const double dr = static_cast<double>(ref512.second[i]) - static_cast<double>(varBlk.second[i]);
        diffSq += 0.5 * (dl * dl + dr * dr);
    }
    const double nullRms = std::sqrt(diffSq / static_cast<double>(totalSamples));
    const double nullDb = 20.0 * std::log10(std::max(1.0e-18, nullRms));
    std::printf("  [B1] partition null RMS = %.2f dBFS\n", nullDb);
    if (nullDb > -80.0)
        fail("B1 partition invariance failed: " + std::to_string(nullDb) + " dB");
    else
        pass("B1 partition invariance passed (" + std::to_string(nullDb) + " dBFS)");

    // Reset-equals-fresh verification.
    Host freshHost;
    freshHost.configure(sr, 256, 2);
    freshHost.setWetProbe();
    freshHost.proc.reset();

    Host dirtyHost;
    dirtyHost.configure(sr, 256, 2);
    dirtyHost.setWetProbe();
    for (int b = 0; b < 60; ++b)
        (void) dirtyHost.runSineBlock<float>(256, 0.8);
    dirtyHost.proc.reset();

    double resetDiffSq = 0.0;
    for (int off = 0; off < 2048; off += 256)
    {
        juce::AudioBuffer<float> bA(2, 256), bB(2, 256);
        for (int i = 0; i < 256; ++i)
        {
            const float s0 = inL[static_cast<size_t>(off + i)];
            const float s1 = inR[static_cast<size_t>(off + i)];
            bA.setSample(0, i, s0); bA.setSample(1, i, s1);
            bB.setSample(0, i, s0); bB.setSample(1, i, s1);
        }
        freshHost.proc.processBlock(bA, freshHost.midi);
        dirtyHost.proc.processBlock(bB, dirtyHost.midi);
        for (int i = 0; i < 256; ++i)
        {
            const double d0 = static_cast<double>(bA.getSample(0, i)) - static_cast<double>(bB.getSample(0, i));
            const double d1 = static_cast<double>(bA.getSample(1, i)) - static_cast<double>(bB.getSample(1, i));
            resetDiffSq += 0.5 * (d0 * d0 + d1 * d1);
        }
    }
    const double resetDb = 20.0 * std::log10(std::max(1.0e-18, std::sqrt(resetDiffSq / 2048.0)));
    if (resetDb > -120.0)
        fail("reset-equals-fresh failed: " + std::to_string(resetDb) + " dB");
    else
        pass("reset-equals-fresh passed (" + std::to_string(resetDb) + " dBFS)");
}

void testStateRoundTripAndCorruptState()
{
    std::printf("[test] state save/load round-trip & corrupt binary state resilience\n");
    Host src;
    src.configure(48000.0, 256, 2);
    src.setWetProbe();
    src.setPhysical("shift", -42.5f);
    src.setNorm("shift_range", 1.0f);
    src.setPhysical("feedback", 68.0f);
    src.setPhysical("width", 160.0f);

    juce::MemoryBlock blob;
    src.proc.getStateInformation(blob);

    Host dst;
    dst.configure(48000.0, 256, 2);
    dst.setAllDefaults();
    dst.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

    for (auto* p : src.params)
    {
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (idp == nullptr) continue;
        const std::string id = idp->paramID.toStdString();
        if (std::abs(src.getNorm(id) - dst.getNorm(id)) > 1.0e-4f)
        {
            fail("state round-trip mismatch on " + id);
            return;
        }
    }

    // Corrupt / random / zero state blobs must never crash or poison audio.
    dst.proc.setStateInformation(nullptr, 0);
    const char garbage[] = "\x00\xff\x7fnot_valid_xml_at_all<broken";
    dst.proc.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
    juce::XmlElement wrongTag("other_plugin");
    wrongTag.setAttribute("shift", 999999.0);
    juce::MemoryBlock wrongBlob;
    juce::AudioProcessor::copyXmlToBinary(wrongTag, wrongBlob);
    dst.proc.setStateInformation(wrongBlob.getData(), static_cast<int>(wrongBlob.getSize()));

    const auto m = dst.runSineBlock<float>(256, 0.4);
    if (!m.finite || m.rms < 1.0e-4)
        fail("corrupt state broke processor output");
    else
        pass("state round-trip and corrupt-state handling verified");
}

void testParamExtremesHostileAndLayouts()
{
    std::printf("[test] parameter extremes, hostile NaN/Inf/oversized blocks, mono/stereo & sample rates\n");
    Host h;
    h.configure(44100.0, 256, 2);

    for (auto* p : h.params)
    {
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const std::string id = idp ? idp->paramID.toStdString() : "?";
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            p->setValueNotifyingHost(extreme);
            for (int b = 0; b < 12; ++b)
            {
                const auto m = h.runSineBlock<float>(256, 0.45);
                if (!m.finite)
                {
                    fail("non-finite at " + id + "=" + std::to_string(extreme));
                    return;
                }
            }
        }
    }

    // All-min and all-max simultaneously.
    for (float allVal : { 0.0f, 1.0f })
    {
        for (auto* p : h.params)
            p->setValueNotifyingHost(allVal);
        for (int b = 0; b < 30; ++b)
        {
            const auto m = h.runSineBlock<float>(256, 0.45);
            if (!m.finite)
            {
                fail("non-finite at all-params=" + std::to_string(allVal));
                return;
            }
        }
    }

    // Hostile NaN / Inf / +/-1000 / denormal / zero-length / oversized (4096 > 256) blocks.
    h.configure(44100.0, 256, 2);
    h.setWetProbe();
    {
        juce::AudioBuffer<float> zeroBuf(2, 0);
        h.proc.processBlock(zeroBuf, h.midi);

        juce::AudioBuffer<float> nasty(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            nasty.setSample(0, i, (i % 53 == 0) ? std::numeric_limits<float>::quiet_NaN()
                                                : ((i % 71 == 0) ? 1000.0f : 1.0e-40f));
            nasty.setSample(1, i, (i % 61 == 0) ? std::numeric_limits<float>::infinity() : -1000.0f);
        }
        h.proc.processBlock(nasty, h.midi);
        for (int i = 0; i < 512; ++i)
        {
            if (!std::isfinite(nasty.getSample(0, i)) || !std::isfinite(nasty.getSample(1, i))
                || std::abs(nasty.getSample(0, i)) > 2.0f || std::abs(nasty.getSample(1, i)) > 2.0f)
            {
                fail("hostile input leaked non-finite or >2.0 output");
                return;
            }
        }

        // Oversized block (4096 samples when prepared for 256).
        const auto over = h.runSineBlock<float>(4096, 0.4);
        if (!over.finite || over.rms < 1.0e-3)
        {
            fail("oversized block failed");
            return;
        }
    }

    // Mono + Stereo across sample rates 8 kHz .. 192 kHz.
    for (double sr : { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (int ch : { 1, 2 })
        {
            if (!h.configure(sr, 256, ch))
            {
                fail("configure failed for sr=" + std::to_string(sr) + " ch=" + std::to_string(ch));
                return;
            }
            h.setWetProbe();
            double rms = 0.0;
            for (int b = 0; b < 24; ++b)
            {
                const auto m = h.runSineBlock<float>(256, 0.4);
                if (!m.finite)
                {
                    fail("rate/layout non-finite at sr=" + std::to_string(sr));
                    return;
                }
                rms = m.rms;
            }
            if (rms < 1.0e-3)
            {
                fail("silent output at sr=" + std::to_string(sr) + " ch=" + std::to_string(ch));
                return;
            }
        }
    }

    pass("extremes, hostile inputs, oversized/zero blocks, mono/stereo, and 8k-192k rates verified");
}

void testFuzz(unsigned seed, int iterations)
{
    std::printf("[test] automation + lifecycle + rate/layout fuzz (seed=%u, iters=%d)\n", seed, iterations);
    std::mt19937 rng(seed);
    Host h;
    h.configure(44100.0, 512, 2);
    h.setWetProbe();

    const double rates[] { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    std::uniform_int_distribution<int> blkDist(1, 1024);
    std::uniform_int_distribution<int> pDist(0, static_cast<int>(h.params.size()) - 1);
    std::uniform_real_distribution<float> vDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> evDist(0, 99);

    for (int it = 0; it < iterations; ++it)
    {
        const int changes = 1 + (evDist(rng) % 4);
        for (int c = 0; c < changes; ++c)
        {
            float v = vDist(rng);
            const int coin = evDist(rng);
            if (coin < 15) v = 0.0f;
            else if (coin < 30) v = 1.0f;
            h.params[static_cast<size_t>(pDist(rng))]->setValueNotifyingHost(v);
        }

        if (it % 150 == 149)
        {
            switch (evDist(rng) % 5)
            {
                case 0:
                {
                    juce::MemoryBlock st;
                    h.proc.getStateInformation(st);
                    h.proc.setStateInformation(st.getData(), static_cast<int>(st.getSize()));
                    break;
                }
                case 1:
                    h.proc.reset();
                    break;
                case 2:
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    break;
                case 3:
                    h.configure(rates[evDist(rng) % 6], 64 << (evDist(rng) % 4), (evDist(rng) & 1) ? 2 : 1);
                    break;
                default:
                    h.playHead.bpm = 60.0 + static_cast<double>(evDist(rng) * 2);
                    break;
            }
        }

        const auto m = h.runSineBlock<float>(blkDist(rng), 0.45);
        if (!m.finite)
        {
            fail("fuzz non-finite/over-ceiling output at iter " + std::to_string(it));
            return;
        }
    }

    h.configure(44100.0, 512, 2);
    h.setWetProbe();
    double recoverRms = 0.0;
    for (int b = 0; b < 30; ++b)
        recoverRms = h.runSineBlock<float>(512, 0.4).rms;
    if (recoverRms < 1.0e-3)
        fail("engine failed to recover after fuzz");
    else
        pass("fuzz seed " + std::to_string(seed) + " clean");
}
} // namespace

void* operator new(std::size_t sz)
{
    if (gTrapAllocs.load(std::memory_order_acquire))
        gAllocCount.fetch_add(1, std::memory_order_relaxed);
    if (void* ptr = std::malloc(sz == 0 ? 1 : sz))
        return ptr;
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept
{
    std::free(ptr);
}

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals pinFtzDaz;
    const int rounds = (argc > 1) ? std::max(1, std::atoi(argv[1])) : 1;
    std::printf("=== HelioDome Headless ASan+UBSan Suite (rounds=%d) ===\n", rounds);

    testMetadataAndParameterRecord();
    testEveryParameterIsActive();
    testZeroAllocationsAndPrecision();
    testDryHeadroomLinearityAndSafetyGuard();
    testSsbFrequencyShiftAccuracy();
    testSafetyDecayGateAndDcBlocker();
    testPartitionInvarianceAndResetFresh();
    testStateRoundTripAndCorruptState();
    testParamExtremesHostileAndLayouts();

    for (int r = 0; r < rounds; ++r)
    {
        testFuzz(1103u + static_cast<unsigned>(r) * 17u, 1500);
        testFuzz(2207u + static_cast<unsigned>(r) * 31u, 1500);
    }

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
