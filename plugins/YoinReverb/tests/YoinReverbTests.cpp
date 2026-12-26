// Headless test harness for YoinReverb (adapted from the XenoKoi suite core).
//
// Thresholds are pre-registered in plugins/YoinReverb/DESIGN.md §5 (T1-T11)
// and must not be loosened to make a failing run pass (DSP_RULES §6):
// fix the DSP, not the test. Run:
//   TESTS=plugins/YoinReverb/tests/YoinReverbTests.cpp \
//     ./tools/headless-test/build.sh plugins/YoinReverb
//   tools/headless-test/build/harness 1

#include "PluginProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

// Allocation trap (realtime-safety-rules.md): ASan's cumulative allocated-bytes
// counter must not move while processBlock runs. (Linux/ASan harness only,
// per tools/headless-test/README.md honest limits; the counter functions are
// exported by libasan but not declared in GCC 12 headers, hence extern "C".)
extern "C" unsigned long __sanitizer_get_allocated_bytes();

namespace
{
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

bool isPrimeForTest(int n)
{
    if (n < 2)
        return false;
    for (int d = 2; d * d <= n; ++d)
        if (n % d == 0)
            return false;
    return true;
}

enum class Excitation { Silence, Impulse, Sine, Noise, DcStep };

struct SecondWindow
{
    double sumSq = 0.0;
    double sum = 0.0;
    long count = 0;
    double peak = 0.0;
    double rms() const { return count > 0 ? std::sqrt(sumSq / static_cast<double>(count)) : 0.0; }
    double mean() const { return count > 0 ? sum / static_cast<double>(count) : 0.0; }
};

struct RenderStats
{
    bool finite = true;
    double peak = 0.0;
    double maxJump = 0.0;
    std::vector<SecondWindow> seconds;
    std::vector<double> capL, capR;
};

struct RenderSpec
{
    int channels = 2;
    int blockSize = 512;
    int totalSamples = 0;
    int activeSamples = 0;
    Excitation excitation = Excitation::Noise;
    double amp = 0.5;
    bool capture = false;
    bool useDouble = false;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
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

    juce::AudioParameterFloat* floatParam(const char* id)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown param id ") + id);
            return nullptr;
        }
        return dynamic_cast<juce::AudioParameterFloat*>(it->second);
    }

    void setNorm(const char* id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown param id ") + id); return; }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    void setPhysical(const char* id, double physicalValue)
    {
        if (auto* fp = floatParam(id))
            fp->setValueNotifyingHost(fp->range.convertTo0to1(static_cast<float>(physicalValue)));
    }

    double getPhysical(const char* id)
    {
        auto* fp = floatParam(id);
        return fp != nullptr ? static_cast<double>(fp->get()) : 0.0;
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void setAllNorm(float v)
    {
        for (auto* p : params)
            p->setValueNotifyingHost(v);
    }

    bool configure(double sampleRate, int blockSize, int channels)
    {
        sr = sampleRate;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, juce::jmax(1, blockSize));
        proc.prepareToPlay(sr, juce::jmax(1, blockSize));
        return ok;
    }

    RenderStats render(const RenderSpec& spec)
    {
        return spec.useDouble ? renderT<double>(spec) : renderT<float>(spec);
    }

    template <typename T>
    RenderStats renderT(const RenderSpec& spec)
    {
        RenderStats stats;
        const int seconds = static_cast<int>((spec.totalSamples + sr - 1) / sr);
        stats.seconds.assign(static_cast<size_t>(juce::jmax(1, seconds)), SecondWindow {});
        if (spec.capture)
        {
            stats.capL.reserve(static_cast<size_t>(spec.totalSamples));
            stats.capR.reserve(static_cast<size_t>(spec.totalSamples));
        }

        juce::AudioBuffer<T> buffer(spec.channels, spec.blockSize);
        uint32_t lcg = 0x12345678u;
        double phaseL = 0.0, phaseR = 0.0;
        double prevL = 0.0, prevR = 0.0;

        int done = 0;
        while (done < spec.totalSamples)
        {
            const int n = juce::jmin(spec.blockSize, spec.totalSamples - done);
            buffer.clear();
            for (int i = 0; i < n; ++i)
            {
                const int sampleIndex = done + i;
                const bool active = sampleIndex < spec.activeSamples;
                double vL = 0.0, vR = 0.0;
                if (active)
                {
                    switch (spec.excitation)
                    {
                        case Excitation::Silence:
                            break;
                        case Excitation::Impulse:
                            if (sampleIndex == 0) { vL = spec.amp; vR = spec.amp; }
                            break;
                        case Excitation::Sine:
                            phaseL += 440.0 / sr; if (phaseL >= 1.0) phaseL -= 1.0;
                            phaseR += 553.0 / sr; if (phaseR >= 1.0) phaseR -= 1.0;
                            vL = spec.amp * std::sin(6.283185307179586 * phaseL);
                            vR = spec.amp * std::sin(6.283185307179586 * phaseR);
                            break;
                        case Excitation::Noise:
                            lcg = lcg * 1664525u + 1013904223u;
                            vL = spec.amp * (static_cast<double>((lcg >> 8) & 0xffffffu) / 8388608.0 - 1.0);
                            lcg = lcg * 1664525u + 1013904223u;
                            vR = spec.amp * (static_cast<double>((lcg >> 8) & 0xffffffu) / 8388608.0 - 1.0);
                            break;
                        case Excitation::DcStep:
                            vL = spec.amp; vR = spec.amp;
                            break;
                    }
                }
                if (spec.channels > 0)
                    buffer.setSample(0, i, static_cast<T>(vL));
                if (spec.channels > 1)
                    buffer.setSample(1, i, static_cast<T>(vR));
            }

            proc.processBlock(buffer, midi);

            for (int i = 0; i < n; ++i)
            {
                const int sampleIndex = done + i;
                SecondWindow& window = stats.seconds[static_cast<size_t>(
                    juce::jmin(seconds - 1, static_cast<int>(sampleIndex / sr)))];
                for (int c = 0; c < spec.channels; ++c)
                {
                    const double x = static_cast<double>(buffer.getReadPointer(c)[i]);
                    if (! std::isfinite(x))
                    {
                        stats.finite = false;
                        continue;
                    }
                    stats.peak = std::max(stats.peak, std::abs(x));
                    window.sumSq += x * x;
                    window.sum += x;
                    window.count += 1;
                    window.peak = std::max(window.peak, std::abs(x));
                    if (spec.capture)
                    {
                        if (c == 0) stats.capL.push_back(x);
                        else stats.capR.push_back(x);
                    }
                }
                const double curL = static_cast<double>(buffer.getReadPointer(0)[i]);
                const double curR = spec.channels > 1 ? static_cast<double>(buffer.getReadPointer(1)[i]) : curL;
                if (sampleIndex > 0 && std::isfinite(curL) && std::isfinite(prevL))
                    stats.maxJump = std::max(stats.maxJump, std::abs(curL - prevL));
                if (sampleIndex > 0 && std::isfinite(curR) && std::isfinite(prevR))
                    stats.maxJump = std::max(stats.maxJump, std::abs(curR - prevR));
                prevL = curL;
                prevR = curR;
            }
            done += n;
        }
        return stats;
    }
};

double maxAbsDiff(const std::vector<double>& a, const std::vector<double>& b)
{
    double d = 0.0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        d = std::max(d, std::abs(a[i] - b[i]));
    if (a.size() != b.size())
        d = std::max(d, 1.0);
    return d;
}

const char* kCardIdsForTest[12] {
    "card01", "card02", "card03", "card04", "card05", "card06",
    "card07", "card08", "card09", "card10", "card11", "card12" };

void checkBoundedFinite(const RenderStats& s, const std::string& context)
{
    if (! s.finite)
        fail(context + ": non-finite output");
    if (s.peak > 2.0)
        fail(context + ": peak " + std::to_string(s.peak) + " exceeds final clamp 2.0");
}

// ---------------------------------------------------------------------------

void testParamRecord() // T10
{
    std::printf("[test] T10 parameter record (DESIGN.md §3)\n");
    Host h;
    h.indexParams();
    if (static_cast<int>(h.byId.size()) != 26)
        fail("expected 26 automatable parameters, got " + std::to_string(h.byId.size()));

    struct Expected { const char* id; float lo, hi, def, centre; };
    const Expected expected[] {
        { "predelay", 0.0f, 300.0f, 14.0f, 40.0f },
        { "early_level", 0.0f, 100.0f, 40.0f, -1.0f },
        { "early_tone", 0.0f, 100.0f, 35.0f, -1.0f },
        { "wash", 0.0f, 100.0f, 65.0f, -1.0f },
        { "decay", 0.2f, 20.0f, 2.8f, 2.8f },
        { "size", 50.0f, 200.0f, 100.0f, -1.0f },
        { "damp_high", 0.0f, 100.0f, 45.0f, -1.0f },
        { "damp_mid", 0.0f, 100.0f, 20.0f, -1.0f },
        { "damp_low", 0.0f, 100.0f, 25.0f, -1.0f },
        { "harmonics", 0.0f, 100.0f, 15.0f, -1.0f },
        { "mod_depth", 0.0f, 100.0f, 30.0f, -1.0f },
        { "mod_rate", 0.05f, 3.0f, 0.35f, 0.35f },
        { "dry_level", 0.0f, 100.0f, 100.0f, -1.0f },
        { "wet_level", 0.0f, 100.0f, 100.0f, -1.0f },
    };
    for (const auto& e : expected)
    {
        auto* fp = h.floatParam(e.id);
        if (fp == nullptr)
            continue;
        const auto& range = fp->range;
        if (std::abs(range.start - e.lo) > 1e-6f || std::abs(range.end - e.hi) > 1e-6f)
            fail(std::string(e.id) + ": range mismatch");
        const float defaultValue = range.convertFrom0to1(
            static_cast<juce::AudioProcessorParameter*>(fp)->getDefaultValue());
        // Hosts store normalised floats: compare within float representation error.
        if (std::abs(defaultValue - e.def) > 1e-4f * juce::jmax(1.0f, std::abs(e.def)))
            fail(std::string(e.id) + ": default mismatch, got " + std::to_string(defaultValue));
        if (e.centre > 0.0f)
        {
            const float atCentre = range.convertFrom0to1(0.5f);
            if (std::abs(atCentre - e.centre) > 1e-3f * e.centre)
                fail(std::string(e.id) + ": skew centre mismatch, convertFrom0to1(0.5)=" + std::to_string(atCentre));
        }
    }
    for (const char* id : kCardIdsForTest)
    {
        auto* fp = h.floatParam(id);
        if (fp == nullptr)
            continue;
        if (std::abs(fp->range.start) > 1e-6f || std::abs(fp->range.end - 100.0f) > 1e-6f
            || std::abs(fp->range.convertFrom0to1(
                   static_cast<juce::AudioProcessorParameter*>(fp)->getDefaultValue())) > 1e-6f)
            fail(std::string(id) + ": card range/default mismatch");
    }

    for (int i = 0; i < PluginProcessor::kNumFdnLines; ++i)
    {
        const int v = PluginProcessor::kFdnBaseDelaysAt44100[static_cast<size_t>(i)];
        if (! isPrimeForTest(v))
            fail("FDN base delay " + std::to_string(v) + " is not prime");
        for (int j = i + 1; j < PluginProcessor::kNumFdnLines; ++j)
            if (PluginProcessor::kFdnBaseDelaysAt44100[static_cast<size_t>(j)] == v)
                fail("FDN base delays not distinct");
    }
}

void testDefaultsDecay() // T1
{
    std::printf("[test] T1 defaults decay gate\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512, 2);
    RenderSpec spec;
    spec.totalSamples = 8 * 44100;
    spec.activeSamples = static_cast<int>(0.5 * 44100);
    spec.excitation = Excitation::Noise;
    const auto s = h.render(spec);
    checkBoundedFinite(s, "T1");
    if (s.seconds.size() >= 8)
    {
        if (s.seconds[7].rms() >= 1e-4)
            fail("T1: RMS in [7,8]s = " + std::to_string(s.seconds[7].rms()) + " >= 1e-4");
        if (s.seconds[7].peak >= 1e-3)
            fail("T1: peak in last second = " + std::to_string(s.seconds[7].peak) + " >= 1e-3");
    }
    else
    {
        fail("T1: missing windows");
    }
}

void testEndpoints() // T2
{
    std::printf("[test] T2 endpoint/settings matrix\n");
    struct Config { const char* name; int kind; int card; };
    std::vector<Config> configs {
        { "defaults", 0, -1 }, { "all-min", 1, -1 }, { "all-max", 2, -1 },
        { "damp-zero", 3, -1 }, { "damp-full", 4, -1 }, { "harmonics-full", 5, -1 },
    };
    for (int c = 0; c < 12; ++c)
        configs.push_back({ "card-solo", 6, c });

    for (const auto& cfg : configs)
    {
        Host h;
        h.indexParams();
        switch (cfg.kind)
        {
            case 0: h.setAllDefaults(); break;
            case 1: h.setAllNorm(0.0f); break;
            case 2: h.setAllNorm(1.0f); break;
            case 3: h.setAllDefaults(); h.setPhysical("damp_high", 0); h.setPhysical("damp_mid", 0); h.setPhysical("damp_low", 0); break;
            case 4: h.setAllDefaults(); h.setPhysical("damp_high", 100); h.setPhysical("damp_mid", 100); h.setPhysical("damp_low", 100); break;
            case 5: h.setAllDefaults(); h.setPhysical("harmonics", 100); break;
            case 6: h.setAllDefaults(); h.setPhysical(kCardIdsForTest[cfg.card], 100); break;
        }
        h.configure(44100.0, 512, 2);
        RenderSpec spec;
        spec.totalSamples = 6 * 44100;
        spec.activeSamples = static_cast<int>(0.5 * 44100);
        spec.excitation = Excitation::Noise;
        const auto s = h.render(spec);
        const std::string ctx = std::string("T2 ") + cfg.name
                              + (cfg.kind == 6 ? " " + std::to_string(cfg.card + 1) : "");
        checkBoundedFinite(s, ctx);
        if (s.seconds.size() >= 6 && s.seconds[5].rms() >= 5e-3)
            fail(ctx + ": RMS in last second = " + std::to_string(s.seconds[5].rms()) + " >= 5e-3");
    }

    // Max-decay decay gate (no plateau at RT60 = 20 s).
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setPhysical("decay", 20.0);
        h.setPhysical("damp_high", 0);
        h.setPhysical("damp_mid", 0);
        h.setPhysical("damp_low", 0);
        h.configure(44100.0, 512, 2);
        RenderSpec spec;
        spec.totalSamples = 12 * 44100;
        spec.activeSamples = static_cast<int>(0.5 * 44100);
        spec.excitation = Excitation::Noise;
        const auto s = h.render(spec);
        checkBoundedFinite(s, "T2 decay-max");
        if (s.seconds.size() >= 12)
        {
            const double early = s.seconds[1].rms();
            const double late = std::sqrt((s.seconds[10].sumSq + s.seconds[11].sumSq)
                                          / static_cast<double>(s.seconds[10].count + s.seconds[11].count));
            if (!(late < 0.25 * early))
                fail("T2 decay-max: late RMS " + std::to_string(late) + " not < 0.25 * early " + std::to_string(early));
        }
    }
}

void testDcGate() // T3
{
    std::printf("[test] T3 DC gate\n");
    for (int variant = 0; variant < 2; ++variant)
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        if (variant == 1)
            h.setPhysical("harmonics", 100);
        h.configure(44100.0, 512, 2);
        RenderSpec spec;
        spec.totalSamples = 6 * 44100;
        spec.activeSamples = 2 * 44100;
        spec.excitation = Excitation::DcStep;
        spec.amp = 0.8;
        const auto s = h.render(spec);
        checkBoundedFinite(s, "T3");
        if (s.seconds.size() >= 6 && std::abs(s.seconds[5].mean()) >= 1e-3)
            fail("T3 variant " + std::to_string(variant) + ": DC mean = "
                 + std::to_string(s.seconds[5].mean()) + " >= 1e-3");
    }
}

void testNeutrals() // T4
{
    std::printf("[test] T4 exact neutrals\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.setPhysical("wet_level", 0);
    h.setPhysical("dry_level", 100);
    h.configure(44100.0, 512, 2);

    juce::AudioBuffer<float> buffer(2, 512);
    double phaseL = 0.0, phaseR = 0.0;
    bool exact = true;
    for (int block = 0; block < 20 && exact; ++block)
    {
        for (int i = 0; i < 512; ++i)
        {
            phaseL += 440.0 / 44100.0; if (phaseL >= 1.0) phaseL -= 1.0;
            phaseR += 553.0 / 44100.0; if (phaseR >= 1.0) phaseR -= 1.0;
            buffer.setSample(0, i, static_cast<float>(0.5 * std::sin(6.283185307179586 * phaseL)));
            buffer.setSample(1, i, static_cast<float>(0.5 * std::sin(6.283185307179586 * phaseR)));
        }
        juce::AudioBuffer<float> copy(buffer);
        h.proc.processBlock(buffer, h.midi);
        for (int c = 0; c < 2 && exact; ++c)
            for (int i = 0; i < 512; ++i)
                if (buffer.getReadPointer(c)[i] != copy.getReadPointer(c)[i])
                    exact = false;
    }
    if (! exact)
        fail("T4: Wet 0 / Dry 100 is not sample-exact passthrough");

    h.setPhysical("dry_level", 0);
    h.configure(44100.0, 512, 2); // prepare re-inits smoothers from raw values
    buffer.clear();
    for (int i = 0; i < 512; ++i)
    {
        buffer.setSample(0, i, 0.5f);
        buffer.setSample(1, i, -0.5f);
    }
    h.proc.processBlock(buffer, h.midi);
    bool silent = true;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 512; ++i)
            if (buffer.getReadPointer(c)[i] != 0.0f)
                silent = false;
    if (! silent)
        fail("T4: Dry 0 / Wet 0 is not exact silence");
}

void testPartitionInvariance() // T5 (B1)
{
    std::printf("[test] T5 partition invariance\n");
    const auto renderWithBlock = [](int blockSize)
    {
        Host h;
        h.indexParams();
        h.setAllDefaults();
        h.setPhysical("wash", 70);
        h.setPhysical("card03", 100);
        h.setPhysical("decay", 3.5);
        h.configure(44100.0, blockSize, 2);
        RenderSpec spec;
        spec.channels = 2;
        spec.blockSize = blockSize;
        spec.totalSamples = 44100;
        spec.activeSamples = 22050;
        spec.excitation = Excitation::Noise;
        spec.capture = true;
        return h.render(spec);
    };
    const auto a = renderWithBlock(64);
    const auto b = renderWithBlock(777);
    const auto c = renderWithBlock(4096);
    if (maxAbsDiff(a.capL, b.capL) >= 1e-6 || maxAbsDiff(a.capR, b.capR) >= 1e-6
        || maxAbsDiff(a.capL, c.capL) >= 1e-6 || maxAbsDiff(a.capR, c.capR) >= 1e-6)
        fail("T5: block-size renders differ (partition dependence)");
}

void testResetEqualsFresh() // T6
{
    std::printf("[test] T6 reset-equals-fresh\n");
    const auto impulseRender = [](Host& h)
    {
        RenderSpec spec;
        spec.channels = 2;
        spec.blockSize = 512;
        spec.totalSamples = 22050;
        spec.activeSamples = 44100;
        spec.excitation = Excitation::Impulse;
        spec.amp = 0.9;
        spec.capture = true;
        spec.useDouble = true;
        return h.render(spec);
    };

    Host h1;
    h1.indexParams();
    h1.setAllDefaults();
    h1.setPhysical("wash", 70);
    h1.setPhysical("size", 140);
    h1.configure(44100.0, 512, 2);
    const auto fresh1 = impulseRender(h1);

    // Dirty the state, then re-prepare with the same rate/block.
    {
        RenderSpec dirty;
        dirty.channels = 2;
        dirty.blockSize = 512;
        dirty.totalSamples = 44100;
        dirty.activeSamples = 44100;
        dirty.excitation = Excitation::Noise;
        (void) h1.render(dirty);
    }
    h1.proc.prepareToPlay(44100.0, 512);
    const auto afterReset = impulseRender(h1);

    Host h2;
    h2.indexParams();
    h2.setAllDefaults();
    h2.setPhysical("wash", 70);
    h2.setPhysical("size", 140);
    h2.configure(44100.0, 512, 2);
    const auto fresh2 = impulseRender(h2);

    if (maxAbsDiff(fresh1.capL, fresh2.capL) >= 1e-9 || maxAbsDiff(fresh1.capR, fresh2.capR) >= 1e-9)
        fail("T6: two fresh instances differ");
    if (maxAbsDiff(afterReset.capL, fresh2.capL) >= 1e-9 || maxAbsDiff(afterReset.capR, fresh2.capR) >= 1e-9)
        fail("T6: re-prepared instance differs from fresh instance");
}

void testRatesBlocksLayouts() // T7 (B2/B4)
{
    std::printf("[test] T7 rates/blocks/layouts robustness\n");
    const double rates[] { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    const int blocks[] { 17, 512, 8192 };
    for (double rate : rates)
    {
        for (int channels : { 1, 2 })
        {
            for (bool useDouble : { false, true })
            {
                for (int blockSize : blocks)
                {
                    Host h;
                    h.indexParams();
                    h.setAllDefaults();
                    h.configure(rate, blockSize, channels);
                    // Zero-length block must be a safe no-op.
                    {
                        juce::AudioBuffer<float> empty(channels, 0);
                        h.proc.processBlock(empty, h.midi);
                    }
                    RenderSpec spec;
                    spec.channels = channels;
                    spec.blockSize = blockSize;
                    spec.totalSamples = static_cast<int>(rate * 0.5);
                    spec.activeSamples = spec.totalSamples;
                    spec.excitation = Excitation::Noise;
                    spec.useDouble = useDouble;
                    const auto s = h.render(spec);
                    const std::string ctx = "T7 sr=" + std::to_string(static_cast<int>(rate))
                                          + " ch=" + std::to_string(channels)
                                          + (useDouble ? " double" : " float")
                                          + " block=" + std::to_string(blockSize);
                    checkBoundedFinite(s, ctx);
                    double totalRms = 0.0;
                    for (const auto& w : s.seconds)
                        totalRms += w.sumSq;
                    totalRms = s.seconds.empty() ? 0.0 : std::sqrt(totalRms / static_cast<double>(spec.totalSamples * channels));
                    if (totalRms < 1e-4)
                        fail(ctx + ": output silent under noise excitation (rms "
                             + std::to_string(totalRms) + ")");
                }
            }
        }
    }
}

void testAutomationFuzz() // T8
{
    std::printf("[test] T8 automation fuzz + click tripwire\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.configure(44100.0, 512, 2);

    std::mt19937 rng { 0x5EED1234u };
    std::uniform_real_distribution<float> uniform01(0.0f, 1.0f);
    juce::AudioBuffer<float> buffer(2, 512);
    double phaseL = 0.0, prevL = 0.0;
    double peak = 0.0, maxJump = 0.0;
    bool finite = true;
    for (int block = 0; block < 2000; ++block)
    {
        for (auto* p : h.params)
            p->setValueNotifyingHost(uniform01(rng));

        for (int i = 0; i < 512; ++i)
        {
            phaseL += 440.0 / 44100.0;
            if (phaseL >= 1.0) phaseL -= 1.0;
            const auto v = static_cast<float>(0.5 * std::sin(6.283185307179586 * phaseL));
            buffer.setSample(0, i, v);
            buffer.setSample(1, i, v);
        }
        h.proc.processBlock(buffer, h.midi);
        for (int i = 0; i < 512; ++i)
        {
            const double x = buffer.getReadPointer(0)[i];
            if (! std::isfinite(x)) { finite = false; break; }
            peak = std::max(peak, std::abs(x));
            maxJump = std::max(maxJump, std::abs(x - prevL));
            prevL = x;
        }
        if (! finite)
            break;
    }
    if (! finite)
        fail("T8: non-finite output under automation fuzz");
    if (peak > 2.0)
        fail("T8: peak exceeds clamp");
    if (maxJump >= 0.25)
        fail("T8: max per-sample jump " + std::to_string(maxJump) + " >= 0.25 (click)");
}

void testStateRoundTripAndCorrupt() // T9
{
    std::printf("[test] T9 state round-trip + corrupt state\n");
    const auto impulseRender = [](Host& h)
    {
        RenderSpec spec;
        spec.channels = 2;
        spec.blockSize = 512;
        spec.totalSamples = 22050;
        spec.activeSamples = 44100;
        spec.excitation = Excitation::Impulse;
        spec.amp = 0.9;
        spec.capture = true;
        spec.useDouble = true;
        return h.render(spec);
    };

    Host h1;
    h1.indexParams();
    h1.setAllDefaults();
    h1.setPhysical("wash", 37);
    h1.setPhysical("decay", 5.5);
    h1.setPhysical("card08", 80);
    h1.setPhysical("size", 140);
    h1.configure(44100.0, 512, 2);
    const auto a = impulseRender(h1);

    juce::MemoryBlock block;
    h1.proc.getStateInformation(block);

    Host h2;
    h2.indexParams();
    h2.proc.setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    h2.configure(44100.0, 512, 2);
    const auto b = impulseRender(h2);
    if (maxAbsDiff(a.capL, b.capL) >= 1e-9 || maxAbsDiff(a.capR, b.capR) >= 1e-9)
        fail("T9: state round-trip render differs");

    // Corrupt state: out-of-range and NaN attributes must degrade safely.
    juce::XmlElement xml("yoinreverb");
    xml.setAttribute("wash", 999.0);
    xml.setAttribute("decay", -5.0);
    xml.setAttribute("size", std::numeric_limits<double>::quiet_NaN());
    juce::MemoryBlock corrupt;
    juce::AudioProcessor::copyXmlToBinary(xml, corrupt);
    Host h3;
    h3.indexParams();
    h3.proc.setStateInformation(corrupt.getData(), static_cast<int>(corrupt.getSize()));
    bool sane = true;
    for (auto* p : h3.params)
    {
        const float v = p->getValue();
        if (! std::isfinite(v) || v < 0.0f || v > 1.0f)
            sane = false;
    }
    if (! sane)
        fail("T9: corrupt state left normalised params out of [0,1]/non-finite");
    h3.configure(44100.0, 512, 2);
    RenderSpec spec;
    spec.totalSamples = 44100;
    spec.activeSamples = 44100;
    spec.excitation = Excitation::Noise;
    checkBoundedFinite(h3.render(spec), "T9 corrupt-state render");
}

void testAllocationTrap() // T11
{
    std::printf("[test] T11 allocation trap around processBlock\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.setPhysical("card11", 100);
    h.configure(44100.0, 512, 2);

    juce::AudioBuffer<float> buffer(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        buffer.setSample(0, i, 0.25f);
        buffer.setSample(1, i, -0.25f);
    }
    // Warm up (first-block lazy paths run outside the measured window).
    h.proc.processBlock(buffer, h.midi);

    const unsigned long before = __sanitizer_get_allocated_bytes();
    for (int block = 0; block < 20; ++block)
        h.proc.processBlock(buffer, h.midi);
    const unsigned long after = __sanitizer_get_allocated_bytes();

    if (after != before)
        fail("T11: processBlock allocated " + std::to_string(after - before) + " bytes");
}

void testHostileAndSwitches() // T12
{
    std::printf("[test] T12 hostile input, oversized block, rate/layout switches, partial morph\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();
    h.configure(44100.0, 512, 2);

    // Oversized block (16384 > prepared 512) with hostile samples.
    juce::AudioBuffer<float> big(2, 16384);
    for (int i = 0; i < 16384; ++i)
    {
        float v = 0.5f;
        if (i % 997 == 0) v = std::numeric_limits<float>::quiet_NaN();
        else if (i % 991 == 0) v = std::numeric_limits<float>::infinity();
        else if (i % 983 == 0) v = 1000.0f;
        else if (i % 977 == 0) v = -1000.0f;
        else if (i % 971 == 0) v = 0.0f;
        big.setSample(0, i, v);
        big.setSample(1, i, -v);
    }
    h.proc.processBlock(big, h.midi);
    bool bounded = true;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 16384; ++i)
        {
            const float x = big.getReadPointer(c)[i];
            if (! std::isfinite(x) || std::abs(x) > 2.0f)
                bounded = false;
        }
    if (! bounded)
        fail("T12: hostile/oversized block produced non-finite or >2.0 output");

    // State must not be poisoned: silence render decays away.
    {
        RenderSpec spec;
        spec.totalSamples = 4 * 44100;
        spec.activeSamples = 0;
        spec.excitation = Excitation::Silence;
        const auto s = h.render(spec);
        checkBoundedFinite(s, "T12 post-hostile silence");
        if (s.seconds.size() >= 4 && s.seconds[3].rms() >= 5e-3)
            fail("T12: tail after hostile input did not decay (rms "
                 + std::to_string(s.seconds[3].rms()) + ")");
    }

    // Same-instance rate and layout switches.
    h.configure(48000.0, 512, 2);
    {
        RenderSpec spec;
        spec.totalSamples = 24000;
        spec.activeSamples = 24000;
        spec.excitation = Excitation::Noise;
        const auto s = h.render(spec);
        checkBoundedFinite(s, "T12 rate switch 48k");
        if (s.seconds.empty() || s.seconds[0].rms() < 1e-4)
            fail("T12: silent after rate switch to 48 kHz");
    }
    h.configure(44100.0, 512, 1);
    {
        RenderSpec spec;
        spec.channels = 1;
        spec.totalSamples = 22050;
        spec.activeSamples = 22050;
        spec.excitation = Excitation::Noise;
        const auto s = h.render(spec);
        checkBoundedFinite(s, "T12 layout switch mono");
        if (s.seconds.empty() || s.seconds[0].rms() < 1e-4)
            fail("T12: silent after layout switch to mono");
    }
    h.configure(44100.0, 512, 2);

    // Partial morph: card at 50% must render between neutral and 100%.
    const auto captureForCardValue = [](double cardValue)
    {
        Host hh;
        hh.indexParams();
        hh.setAllDefaults();
        hh.setPhysical("card08", cardValue);
        hh.configure(44100.0, 512, 2);
        RenderSpec spec;
        spec.channels = 2;
        spec.blockSize = 512;
        spec.totalSamples = 22050;
        spec.activeSamples = 44100;
        spec.excitation = Excitation::Impulse;
        spec.amp = 0.9;
        spec.capture = true;
        spec.useDouble = true;
        return hh.render(spec);
    };
    const auto neutral = captureForCardValue(0);
    const auto half = captureForCardValue(50);
    const auto full = captureForCardValue(100);
    if (maxAbsDiff(neutral.capL, half.capL) < 1e-9)
        fail("T12: card at 50% renders identical to neutral (amount ramp missing)");
    if (maxAbsDiff(half.capL, full.capL) < 1e-9)
        fail("T12: card at 50% renders identical to 100% (amount ramp missing)");
}
} // namespace

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(argc, argv);
    std::printf("YoinReverb headless harness\n");

    testParamRecord();
    testDefaultsDecay();
    testEndpoints();
    testDcGate();
    testNeutrals();
    testPartitionInvariance();
    testResetEqualsFresh();
    testRatesBlocksLayouts();
    testAutomationFuzz();
    testStateRoundTripAndCorrupt();
    testAllocationTrap();
    testHostileAndSwitches();

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
