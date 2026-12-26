// Headless processor test suite for YoinReverb (no APVTS; engine is
// JUCE-free). Compiled against the repo's pinned-JUCE (8.0.18-security)
// headless partial sources with the editor stubbed, following
// tools/headless-test/README.md, with all artifacts in /tmp.
// Verifies the parameter record (DESIGN.md): ranges, defaults, skew
// centres, endpoints, state round-trip + corrupt state, layouts,
// precisions, and rate/block lifecycle churn. The GUI/editor path is
// never instantiated here (pluginval/CI owns it).

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

#if defined(__SSE__)
#include <immintrin.h>
#endif

namespace
{

int failures = 0;
std::mt19937 rng { 0x5EEDu };

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}
void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    double phase = 0.0;
    std::map<std::string, juce::AudioProcessorParameter*> byId;

    void indexParams()
    {
        byId.clear();
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = p;
    }

    juce::AudioParameterFloat* floatParam(const char* id)
    {
        return dynamic_cast<juce::AudioParameterFloat*>(byId[id]);
    }

    void setNorm(const char* id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown param ") + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    void setDefaults()
    {
        for (auto& kv : byId)
            kv.second->setValueNotifyingHost(kv.second->getDefaultValue());
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono()
                                       : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        return ok;
    }

    struct Stats
    {
        double rms = 0.0;
        double peak = 0.0;
        bool bounded = true;
    };

    template <typename T>
    Stats runT(int n)
    {
        const int ch = std::max(1, proc.getChannelCountOfBus(false, 0));
        juce::AudioBuffer<T> buf(ch, n);
        buf.clear();
        for (int c = 0; c < ch; ++c)
        {
            auto* w = buf.getWritePointer(c);
            for (int i = 0; i < n; ++i)
            {
                phase += 440.0 / sr;
                if (phase >= 1.0)
                    phase -= 1.0;
                const double noise = (static_cast<double>(rng()) / 4294967295.0 - 0.5) * 0.4;
                w[i] = static_cast<T>(0.25 * std::sin(6.283185307179586 * phase) + noise);
            }
        }
        juce::MidiBuffer midi;
        proc.processBlock(buf, midi);
        Stats s;
        double sq = 0.0;
        long count = 0;
        for (int c = 0; c < ch; ++c)
        {
            const auto* r = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double v = static_cast<double>(r[i]);
                if (! (v >= -2.0 && v <= 2.0))
                    s.bounded = false;
                s.peak = std::max(s.peak, std::abs(v));
                sq += v * v;
                ++count;
            }
        }
        s.rms = count > 0 ? std::sqrt(sq / static_cast<double>(count)) : 0.0;
        return s;
    }

    Stats run(int n) { return runT<float>(n); }
    Stats runDouble(int n) { return runT<double>(n); }

    void check(const Stats& s, const char* label, bool audible = false)
    {
        if (! s.bounded)
            fail(std::string(label) + ": output non-finite or beyond [-2,2]");
        if (audible && s.rms < 1e-4)
            fail(std::string(label) + ": unexpectedly silent");
    }
};

bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }

void testParameterRecord()
{
    std::printf("[test] parameter record: ranges/defaults/skew centres\n");
    Host h;
    h.indexParams();

    struct Row
    {
        const char* id;
        double min, max, def;
        double centreAtHalf; // convertFrom0to1(0.5); NaN = midpoint expected
    };
    const Row rows[] = {
        { "pre_delay", 0, 300, 20.0, 50.0 },
        { "early_level", 0, 100, 35.0, 50.0 },
        { "edge", 0, 100, 50.0, 50.0 },
        { "wash", 0, 100, 65.0, 50.0 },
        { "decay", 0.20, 6.00, 1.80, std::sqrt(1.2) },
        { "size", 25, 300, 100.0, 100.0 },
        { "damp_high", 0, 100, 35.0, 50.0 },
        { "damp_mid", 0, 100, 20.0, 50.0 },
        { "damp_low", 0, 100, 10.0, 50.0 },
        { "harmonics", 0, 100, 20.0, 50.0 },
        { "mod_depth", 0, 100, 18.0, 50.0 },
        { "mod_rate", 0.05, 5.00, 0.40, 0.5 },
        { "dry", 0, 100, 100.0, 50.0 },
        { "wet", 0, 100, 70.0, 50.0 },
    };
    for (const auto& row : rows)
    {
        auto* p = h.floatParam(row.id);
        if (p == nullptr)
        {
            fail(std::string("missing float param ") + row.id);
            continue;
        }
        if (! near(p->range.start, row.min, 1e-6) || ! near(p->range.end, row.max, 1e-6))
            fail(std::string(row.id) + ": range mismatch");
        if (! near(p->get(), row.def, 1e-4))
            fail(std::string(row.id) + ": default mismatch, got " + std::to_string(p->get()));
        const double atHalf = p->range.convertFrom0to1(0.5f);
        const double expect = std::isnan(row.centreAtHalf) ? (row.min + row.max) * 0.5 : row.centreAtHalf;
        const double tol = std::max(1e-3, std::abs(expect) * 0.01);
        if (! near(atHalf, expect, tol))
            fail(std::string(row.id) + ": skew centre mismatch atHalf=" + std::to_string(atHalf)
                 + " expect " + std::to_string(expect));
        // Skew centres must be strictly interior (parameter-rules §3.2).
        if (! (expect > row.min && expect < row.max))
            fail(std::string(row.id) + ": skew centre not interior");
    }

    auto* card = dynamic_cast<juce::AudioParameterChoice*>(h.byId.count("card") ? h.byId["card"] : nullptr);
    if (card == nullptr)
    {
        fail("missing card choice param");
    }
    else
    {
        if (card->choices.size() != 12)
            fail("card: expected 12 choices");
        if (card->getIndex() != 0)
            fail("card: default index must be 0 (Jan Pine)");
        if (card->choices[0] != "Jan Pine" || card->choices[11] != "Dec Paulownia")
            fail("card: choice names mismatch");
    }

    if (h.byId.size() != 15)
        fail("parameter count changed: expected 15, got " + std::to_string(h.byId.size()));
    if (! h.proc.hasEditor())
        fail("hasEditor() must be true");
    if (! h.proc.supportsDoublePrecisionProcessing())
        fail("supportsDoublePrecisionProcessing() must be true");
    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("program name/count mismatch");
    if (! (h.proc.getTailLengthSeconds() > 9.0))
        fail("tail length too short for longest legal T60");
}

void testEndpoints()
{
    std::printf("[test] endpoints bounded (float + double)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512, 2);
    h.setDefaults();
    h.proc.prepareToPlay(44100.0, 512);

    const char* ids[] = { "pre_delay", "early_level", "edge", "wash", "decay", "size",
                          "damp_high", "damp_mid", "damp_low", "harmonics",
                          "mod_depth", "mod_rate", "dry", "wet", "card" };
    for (const char* id : ids)
    {
        for (float v : { 0.0f, 0.5f, 1.0f })
        {
            h.setDefaults();
            h.proc.prepareToPlay(44100.0, 512);
            h.setNorm(id, v);
            for (int i = 0; i < 12; ++i)
                h.check(h.run(512), id);
            h.check(h.runDouble(512), id);
        }
    }
    // All-min / all-max simultaneously.
    h.setDefaults();
    h.proc.prepareToPlay(44100.0, 512);
    for (const char* id : ids)
        h.setNorm(id, 0.0f);
    for (int i = 0; i < 20; ++i)
        h.check(h.run(512), "all-min"); // dry=0% wet=0% at all-min: exact silence is correct
    h.setDefaults();
    h.proc.prepareToPlay(44100.0, 512);
    for (const char* id : ids)
        h.setNorm(id, 1.0f);
    for (int i = 0; i < 20; ++i)
        h.check(h.run(512), "all-max", i > 10);
}

void testDryExactness()
{
    std::printf("[test] dry exactness via processor\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512, 2);
    h.setDefaults();
    h.setNorm("wet", 0.0f);
    h.setNorm("dry", 1.0f);
    h.proc.prepareToPlay(44100.0, 512);

    juce::AudioBuffer<float> buf(2, 512);
    std::vector<float> in0(512), in1(512);
    for (int i = 0; i < 512; ++i)
    {
        const float v = static_cast<float>(0.3 * std::sin(6.283185307179586 * 440.0 * i / 44100.0));
        in0[static_cast<size_t>(i)] = v;
        in1[static_cast<size_t>(i)] = v;
    }
    buf.copyFrom(0, 0, in0.data(), 512);
    buf.copyFrom(1, 0, in1.data(), 512);
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
    double m = 0.0;
    for (int i = 0; i < 512; ++i)
        m = std::max(m, std::abs(static_cast<double>(buf.getReadPointer(0)[i]) - in0[static_cast<size_t>(i)]));
    if (m > 1e-6)
        fail("processor dry=100 wet=0 not exact, maxdiff=" + std::to_string(m));
}

void testStateRoundTripAndCorrupt()
{
    std::printf("[test] state round-trip, corrupt state rejection\n");
    Host h;
    h.indexParams();

    const auto renderOnce = [&h](std::vector<float>& out)
    {
        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        std::mt19937 localRng(777);
        for (int c = 0; c < 2; ++c)
        {
            auto* w = buf.getWritePointer(c);
            for (int i = 0; i < 512; ++i)
                w[i] = (static_cast<double>(localRng()) / 4294967295.0 - 0.5) * 0.5f;
        }
        std::vector<float> input0(buf.getReadPointer(0), buf.getReadPointer(0) + 512);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        out.assign(buf.getReadPointer(0), buf.getReadPointer(0) + 512);
        (void) input0;
    };

    h.configure(44100.0, 512, 2);
    h.setDefaults();
    h.setNorm("decay", 0.8f);
    h.setNorm("size", 0.3f);
    h.setNorm("card", 10.0f / 11.0f);
    h.setNorm("wet", 0.9f);
    h.proc.prepareToPlay(44100.0, 512);
    std::vector<float> ref;
    renderOnce(ref);

    juce::MemoryBlock saved;
    h.proc.getStateInformation(saved);

    const double savedDecay = h.floatParam("decay")->get();
    const int savedCard = dynamic_cast<juce::AudioParameterChoice*>(h.byId["card"])->getIndex();

    h.setDefaults();
    h.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    if (! near(h.floatParam("decay")->get(), savedDecay, 1e-4))
        fail("state round-trip: decay not restored");
    if (dynamic_cast<juce::AudioParameterChoice*>(h.byId["card"])->getIndex() != savedCard)
        fail("state round-trip: card not restored");

    h.proc.prepareToPlay(44100.0, 512);
    std::vector<float> again;
    renderOnce(again);
    double m = 0.0;
    for (size_t i = 0; i < ref.size(); ++i)
        m = std::max(m, std::abs(static_cast<double>(ref[i] - again[i])));
    if (m > 1e-5)
        fail("state round-trip: render differs after reload, maxdiff=" + std::to_string(m));

    // Corrupt inputs must never crash and must not blast values out of range.
    const double decayBefore = h.floatParam("decay")->get();
    unsigned char garbage[37];
    std::mt19937 grng(42);
    for (auto& b : garbage)
        b = static_cast<unsigned char>(grng() & 0xff);
    h.proc.setStateInformation(garbage, sizeof(garbage));
    h.proc.setStateInformation(nullptr, 0);

    auto bogus = std::make_unique<juce::XmlElement>("notyoin");
    bogus->setAttribute("decay", 1.0e9);
    juce::MemoryBlock bogusData;
    h.proc.copyXmlToBinary(*bogus, bogusData);
    h.proc.setStateInformation(bogusData.getData(), static_cast<int>(bogusData.getSize()));

    auto hostile = std::make_unique<juce::XmlElement>("yoinreverb");
    hostile->setAttribute("decay", 1.0e9);
    hostile->setAttribute("pre_delay", -50.0);
    hostile->setAttribute("card", 99);
    hostile->setAttribute("wet", -1000.0);
    juce::MemoryBlock hostileData;
    h.proc.copyXmlToBinary(*hostile, hostileData);
    h.proc.setStateInformation(hostileData.getData(), static_cast<int>(hostileData.getSize()));

    if (! near(h.floatParam("decay")->get(), decayBefore, 1e-4))
        fail("corrupt state moved decay (out-of-range value was applied)");
    h.proc.prepareToPlay(44100.0, 512);
    for (int i = 0; i < 10; ++i)
        h.check(h.run(512), "post-corrupt-state");
}

void testLifecycle()
{
    std::printf("[test] lifecycle: rates, blocks, mono, zero/oversized, fuzz\n");
    Host h;
    h.indexParams();

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0, 22050.0 })
    {
        if (! h.configure(sr, 512, 2))
            fail("configure failed at sr " + std::to_string(sr));
        h.setDefaults();
        h.proc.prepareToPlay(sr, 512);
        for (int i = 0; i < 10; ++i)
            h.check(h.run(512), "rate sweep", i > 5);
    }

    h.configure(44100.0, 512, 1); // mono
    h.setDefaults();
    h.proc.prepareToPlay(44100.0, 512);
    for (int i = 0; i < 10; ++i)
        h.check(h.run(512), "mono", i > 5);
    for (int i = 0; i < 5; ++i)
        h.check(h.runDouble(512), "mono double");

    h.configure(44100.0, 512, 2);
    h.setDefaults();
    h.proc.prepareToPlay(44100.0, 512);
    {
        juce::AudioBuffer<float> zero(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(zero, midi); // must not crash
        juce::AudioBuffer<double> zeroD(2, 0);
        h.proc.processBlock(zeroD, midi);
    }
    h.check(h.run(65536), "oversized single block");

    h.proc.releaseResources();
    h.proc.prepareToPlay(44100.0, 512);
    for (int i = 0; i < 5; ++i)
        h.check(h.run(512), "after releaseResources");

    // Random automation fuzz, incl. card flips mid-stream.
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const char* ids[] = { "pre_delay", "early_level", "edge", "wash", "decay", "size",
                          "damp_high", "damp_mid", "damp_low", "harmonics",
                          "mod_depth", "mod_rate", "dry", "wet", "card" };
    for (int block = 0; block < 200; ++block)
    {
        for (const char* id : ids)
            if (u(rng) < 0.3f)
                h.setNorm(id, u(rng));
        h.check(h.run(256), "automation fuzz");
        if (block % 17 == 0)
            h.check(h.runDouble(256), "automation fuzz double");
    }
}

} // namespace

int main(int, char**)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(__SSE__)
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif

    testParameterRecord();
    testEndpoints();
    testDryExactness();
    testStateRoundTripAndCorrupt();
    testLifecycle();

    if (failures == 0)
        std::printf("ALL PROCESSOR TESTS PASSED\n");
    else
        std::printf("%d PROCESSOR TEST FAILURE(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
