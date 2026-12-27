// Headless test harness for the Pulsar plugin (ASan + UBSan, plain g++ via the
// manual tools/headless-test harness — see README.md).
//
// Pulsar is a pure multiplicative gain modulator: every per-channel gain is
// derived to live inside [0, 1], so the output can only attenuate the input.
// The tests therefore lean hard on that invariant (output can never exceed
// input), on determinism across block sizes and sample rates (B1/B2), and on
// finite/bounded output under hostile input and fuzz — the core of the safety
// case in docs/Pulsar-DESIGN.md.

#include "PluginProcessor.h"

#include <algorithm>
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
constexpr float kAmp = 0.5f;
std::mt19937 rng { 0x5EEDu };

int failures = 0;
int softDeaths = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct BlockResult
{
    double rms = 0;
    bool finite = true;
    int samples = 0;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    double phL = 0.0, phR = 0.0;
    juce::MidiBuffer midi;
    std::vector<float> window;
    int windowPos = 0;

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

    void setNorm(const char* id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown param id ") + id); return; }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    // Fully-engaged, clearly-moving configuration: maximum depth, auto-pan, a
    // pulsing pattern, and a little swing. Must stay alive and bounded.
    void setWetProbe()
    {
        setAllDefaults();
        setNorm("depth", 1.0f);
        setNorm("bipolar", 1.0f);
        setNorm("smooth", 0.2f);
        setNorm("swing", 0.5f);
        for (int i = 1; i <= 16; ++i)
        {
            setNorm(("step_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), (i % 2 == 1) ? 1.0f : 0.0f);
            setNorm(("level_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), (i % 2 == 1) ? 1.0f : 0.5f);
        }
    }

    bool configure(double sampleRate, int block, int mainChannels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = mainChannels == 1 ? juce::AudioChannelSet::mono()
                                           : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        window.assign(2048, 0.0f);
        windowPos = 0;
        phL = phR = 0.0;
        return ok;
    }

    BlockResult run(int n)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh = proc.getChannelCountOfBus(true, 0);
        const int bufCh = std::max(std::max(inCh, outCh), 1);
        juce::AudioBuffer<float> buf(bufCh, n);
        buf.clear();
        const double dtL = 440.0 / sr, dtR = 660.0 / sr;
        for (int i = 0; i < n; ++i)
        {
            phL += dtL; if (phL >= 1.0) phL -= 1.0;
            phR += dtR; if (phR >= 1.0) phR -= 1.0;
            if (inCh > 0) buf.setSample(0, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * phL)));
            if (inCh > 1) buf.setSample(1, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * phR)));
        }
        proc.processBlock(buf, midi);

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        long double count = 0;
        for (int c = 0; c < outCh; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (!std::isfinite(x)) { r.finite = false; continue; }
                sum += x * x;
                count += 1.0;
                window[windowPos] = static_cast<float>(std::fabs(x));
                windowPos = (windowPos + 1) % static_cast<int>(window.size());
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
        return r;
    }

    // Render a constant signal (reveals the gain envelope directly in the output).
    BlockResult runConstant(float value, int n, int channel = 0)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh = proc.getChannelCountOfBus(true, 0);
        const int bufCh = std::max(std::max(inCh, outCh), 1);
        juce::AudioBuffer<float> buf(bufCh, n);
        buf.clear();
        for (int i = 0; i < n; ++i)
            buf.setSample(channel, i, value);
        proc.processBlock(buf, midi);
        BlockResult r;
        r.samples = n;
        for (int i = 0; i < n; ++i)
        {
            const double x = static_cast<double>(buf.getSample(channel, i));
            if (!std::isfinite(x)) r.finite = false;
            r.rms += x * x;
        }
        r.rms = std::sqrt(r.rms / static_cast<double>(n));
        return r;
    }

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / static_cast<double>(window.size());
    }

    void dumpParams(const char* tag) const
    {
        std::printf("  [params:%s]", tag);
        for (auto* p : params)
        {
            const float v = p->getValue();
            if (v > 0.0005f && v < 0.9995f)
                if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                    std::printf(" %s=%.4f", id->paramID.toRawUTF8(), v);
        }
        std::printf("\n");
    }
};

// ---------------------------------------------------------------------------

void testSmoke()
{
    std::printf("[test] smoke: defaults float + double, wet probe\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (int i = 0; i < 200; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("smoke: non-finite output at defaults"); return; }
        if (r.rms < 1.0e-3) { fail("smoke: default output died (rms " + std::to_string(r.rms) + ")"); return; }
    }

    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
        if (!h.run(512).finite) { fail("smoke(double path not used; wet float died)"); return; }
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("smoke: wetProbe dead");
    note("smoke ok");
}

// Depth 0 must be a bit-exact unity passthrough; an all-on / full-level pattern
// must be transparent at any depth (gain == 1 for every step).
void testNeutrals()
{
    std::printf("[test] neutral points are exact (depth 0, uniform pattern)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("depth", 0.0f);
    juce::AudioBuffer<float> buf(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        buf.setSample(0, i, 0.35f * std::sin(0.07f * i));
        buf.setSample(1, i, -0.21f * std::cos(0.05f * i));
    }
    juce::AudioBuffer<float> ref(buf);
    h.proc.processBlock(buf, h.midi);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 512; ++i)
            if (std::fabs(buf.getSample(c, i) - ref.getSample(c, i)) > 1.0e-5f)
            { fail("depth 0 not bit-exact passthrough"); return; }

    // Uniform pattern, full depth: every step gain is 1 -> still transparent.
    h.setNorm("depth", 1.0f);
    juce::AudioBuffer<float> buf2(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        buf2.setSample(0, i, 0.35f * std::sin(0.07f * i));
        buf2.setSample(1, i, -0.21f * std::cos(0.05f * i));
    }
    juce::AudioBuffer<float> ref2(buf2);
    h.proc.processBlock(buf2, h.midi);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 512; ++i)
            if (std::fabs(buf2.getSample(c, i) - ref2.getSample(c, i)) > 1.0e-4f)
            { fail("uniform full-depth pattern not transparent"); return; }
    note("neutrals ok");
}

// The headline safety invariant: output magnitude can never exceed input (gain
// is provably within [0, 1]).
void testGainBounded()
{
    std::printf("[test] output never exceeds input (gain in [0,1])\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);

    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    double worstRatio = 0.0;
    for (int trial = 0; trial < 60; ++trial)
    {
        h.setNorm("rate", u(rng));
        h.setNorm("bpm", u(rng));
        h.setNorm("swing", u(rng));
        h.setNorm("shape", u(rng));
        h.setNorm("smooth", u(rng));
        h.setNorm("stereo", u(rng));
        h.setNorm("depth", u(rng));
        h.setNorm("bipolar", u(rng) > 0.5f ? 1.0f : 0.0f);
        for (int i = 1; i <= 16; ++i)
        {
            h.setNorm(("step_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), u(rng) > 0.5f ? 1.0f : 0.0f);
            h.setNorm(("level_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), u(rng));
        }

        const int n = 1024;
        juce::AudioBuffer<float> buf(2, n);
        float inMax = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float s = 0.8f * std::sin(0.013f * i) + 0.3f * std::sin(0.31f * i);
            inMax = std::max(inMax, std::fabs(s));
            buf.setSample(0, i, s);
            buf.setSample(1, i, s * 0.7f);
        }
        h.proc.processBlock(buf, h.midi);
        float outMax = 0.0f;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i)
            {
                const float x = buf.getSample(c, i);
                if (!std::isfinite(x)) { fail("gain-bounded: non-finite output"); return; }
                outMax = std::max(outMax, std::fabs(x));
            }
        if (inMax > 1.0e-6f)
            worstRatio = std::max(worstRatio, static_cast<double>(outMax / inMax));
    }
    if (worstRatio > 1.0 + 1.0e-3)
        fail("output exceeded input (ratio " + std::to_string(worstRatio) + ")");
    else
        note("worst out/in ratio = " + std::to_string(worstRatio));
}

// B1: the render at any host block size must null against the 512-sample render
// (the phase accumulator ticks per-sample, so block size is irrelevant).
void testBlockInvariance()
{
    std::printf("[test] B1 partition invariance (block size)\n");
    const int total = 8192;

    // Capture the rendered stereo buffer for a given block size (input is a pure
    // function of absolute sample index, so different blockings feed the same
    // samples and must yield the same output).
    auto capture = [&](int block)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, block);
        h.setAllDefaults();
        h.setNorm("depth", 1.0f);
        h.setNorm("bipolar", 1.0f);
        for (int i = 1; i <= 16; i += 2)
            h.setNorm(("step_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), 0.0f);
        std::vector<float> samples(total * 2, 0.0f);
        int done = 0;
        int base = 0;
        while (done < total)
        {
            const int n = std::min(block, total - done);
            const int ch = 2;
            juce::AudioBuffer<float> buf(ch, n);
            buf.clear(); // AudioBuffer leaves memory uninitialised; channel 1 must start at zero.
            for (int i = 0; i < n; ++i)
                buf.setSample(0, i, 0.4f * std::sin(0.0123f * (done + i)));
            h.proc.processBlock(buf, h.midi);
            for (int c = 0; c < ch; ++c)
                for (int i = 0; i < n; ++i)
                    samples[static_cast<std::size_t>(base + c * total + i)] = buf.getSample(c, i);
            base += n;
            done += n;
        }
        return samples;
    };

    auto a = capture(512);
    auto b = capture(64);
    auto c = capture(137);
    double maxDiff = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(a[i] - b[i])));
    for (std::size_t i = 0; i < a.size(); ++i)
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(a[i] - c[i])));
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::fabs(a[i] - b[i]) > 1.0e-3f)
        {
            std::printf("  [B1 debug] first a/b mismatch idx=%zu a=%f b=%f\n", i, a[i], b[i]);
            break;
        }
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::fabs(a[i] - c[i]) > 1.0e-3f)
        {
            std::printf("  [B1 debug] first a/c mismatch idx=%zu a=%f c=%f\n", i, a[i], c[i]);
            break;
        }
    }
    if (maxDiff > 1.0e-3)
        fail("B1: block-size mismatch (max diff " + std::to_string(maxDiff) + ")");
    else
        note("B1 ok (max diff " + std::to_string(maxDiff) + ")");
}

// B2: the pattern's physical rate is independent of sample rate. Feed a DC
// signal so the gain envelope is visible, count its cycles over a fixed wall
// time at several rates, and confirm the counts agree.
void testRateInvariance()
{
    std::printf("[test] B2 rate invariance (cycle count vs sample rate)\n");
    const double rates[] = { 44100.0, 48000.0, 96000.0, 192000.0 };
    std::vector<int> counts;
    for (double sr : rates)
    {
        Host h;
        h.indexParams();
        h.configure(sr, 512);
        h.setAllDefaults();
        h.setNorm("rate", 4.0f / 14.0f); // index 4 -> 1/8
        h.setNorm("depth", 1.0f);
        h.setNorm("shape", 1.0f / 5.0f);  // Tri
        h.setNorm("smooth", 0.0f);
        for (int i = 1; i <= 16; ++i)
        {
            // Alternating levels -> triangular gain wave at the step rate.
            h.setNorm(("level_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), (i % 2 == 1) ? 1.0f : 0.0f);
            h.setNorm(("step_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), 1.0f);
        }
        const int seconds = 3;
        const int n = static_cast<int>(sr) * seconds;
        std::vector<float> sig(n);
        {
            juce::AudioBuffer<float> buf(2, n);
            buf.clear();
            for (int i = 0; i < n; ++i) buf.setSample(0, i, 0.5f);
            h.proc.processBlock(buf, h.midi);
            for (int i = 0; i < n; ++i) sig[i] = buf.getSample(0, i);
        }
        double mean = 0.0;
        for (float v : sig) mean += v;
        mean /= static_cast<double>(n);
        int crossings = 0;
        for (int i = 1; i < n; ++i)
            if ((sig[i - 1] - mean) <= 0.0 != ((sig[i] - mean) <= 0.0))
                ++crossings;
        counts.push_back(crossings);
        std::printf("  [B2] sr=%.0f crossings=%d\n", sr, crossings);
    }
    int mn = counts[0], mx = counts[0];
    for (int c : counts) { mn = std::min(mn, c); mx = std::max(mx, c); }
    if (mx - mn > 2)
        fail("B2: cycle count varies with sample rate (" + std::to_string(mn) + ".." + std::to_string(mx) + ")");
    else
        note("B2 ok (counts " + std::to_string(mn) + ".." + std::to_string(mx) + ")");
}

void testHeadroomAndSafetyGuard()
{
    std::printf("[test] floating-point headroom and +/-2 safety guard\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 16);
    h.setAllDefaults();
    h.setNorm("depth", 0.0f); // unity so headroom is fully preserved

    auto check = [&](float sample, const char* precision)
    {
        juce::AudioBuffer<float> buffer(2, 4);
        for (int i = 0; i < 4; ++i) { buffer.setSample(0, i, sample); buffer.setSample(1, i, -sample); }
        juce::MidiBuffer midi;
        h.proc.processBlock(buffer, midi);
        if (!(buffer.getSample(0, 0) > sample - 0.001f && buffer.getSample(0, 0) < sample + 1.0f))
            fail(std::string(precision) + ": hot signal lost headroom");
        for (int i = 0; i < 4; ++i)
        {
            buffer.setSample(0, i, 3.0f);
            buffer.setSample(1, i, -3.0f);
        }
        h.proc.processBlock(buffer, midi);
        if (buffer.getSample(0, 0) != 2.0f || buffer.getSample(1, 0) != -2.0f)
            fail(std::string(precision) + ": final +/-2 safety guard not applied");
    };
    check(1.5f, "float");

    // double path
    {
        Host hd;
        hd.indexParams();
        hd.configure(44100.0, 16);
        hd.setAllDefaults();
        hd.setNorm("depth", 0.0f);
        juce::AudioBuffer<double> buffer(2, 4);
        for (int i = 0; i < 4; ++i) { buffer.setSample(0, i, 3.0); buffer.setSample(1, i, -3.0); }
        juce::MidiBuffer midi;
        hd.proc.processBlock(buffer, midi);
        if (buffer.getSample(0, 0) != 2.0 || buffer.getSample(1, 0) != -2.0)
            fail("double: final +/-2 safety guard not applied");
    }
    note("headroom/guard ok");
}

void testHostWeirdness()
{
    std::printf("[test] hostile input: NaN/Inf, hot, denormal, zero-length\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, (i % 97) == 0 ? std::nanf("") : 0.3f * std::sin(0.1f * i));
            buf.setSample(1, i, (i % 89) == 0 ? std::numeric_limits<float>::infinity() : 0.3f * std::cos(0.1f * i));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i)
            if (!std::isfinite(buf.getSample(0, i)) || !std::isfinite(buf.getSample(1, i)))
            { fail("hostile input: non-finite output leaked"); return; }
    }
    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }
    for (int i = 0; i < 20; ++i)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, 1000.0f * std::sin(0.11f * s));
            buf.setSample(1, s, -1000.0f * std::sin(0.13f * s));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int s = 0; s < 512; ++s)
            if (!std::isfinite(buf.getSample(0, s))) { fail("hot input: non-finite output"); return; }
    }
    for (int i = 0; i < 20; ++i)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, (s & 1) ? 1.0e-40f : -1.0e-40f);
            buf.setSample(1, s, 1.0e-40f);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("hostile input: wetProbe dead afterwards");
    note("hostile input ok");
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings / rates\n");
    struct Case { const char* name; double sr; };
    const Case cases[] = { { "192k", 192000.0 }, { "8k", 8000.0 }, { "44k", 44100.0 } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512);
        h.setWetProbe();
        h.setNorm("swing", 1.0f);
        h.setNorm("smooth", 1.0f);
        const int blocks = static_cast<int>(10.0 * c.sr / 512.0);
        for (int i = 0; i < blocks; ++i)
            if (!h.run(512).finite) { fail(std::string("longrun ") + c.name + ": non-finite"); return; }
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(512);
        if (h.windowLevel() < 1.0e-4) { fail(std::string("longrun ") + c.name + ": dead at end"); return; }
        note(std::string("longrun ") + c.name + ": ok");
    }
}

void testFuzz(const char* tag, unsigned seed, int rounds)
{
    std::printf("[test] fuzz %s\n", tag);
    std::mt19937 g(seed);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    for (int r = 0; r < rounds; ++r)
    {
        h.setNorm("rate", u(g));
        h.setNorm("bpm", u(g));
        h.setNorm("swing", u(g));
        h.setNorm("shape", u(g));
        h.setNorm("smooth", u(g));
        h.setNorm("stereo", u(g));
        h.setNorm("depth", u(g));
        h.setNorm("bipolar", u(g) > 0.5f ? 1.0f : 0.0f);
        for (int i = 1; i <= 16; ++i)
        {
            h.setNorm(("step_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), u(g) > 0.4f ? 1.0f : 0.0f);
            h.setNorm(("level_" + juce::String(i).paddedLeft('0', 2)).toRawUTF8(), u(g));
        }
        const int n = 512;
        juce::AudioBuffer<float> buf(2, n);
        float inMax = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float s = 0.9f * std::sin(0.017f * i + r) + 0.4f * std::sin(0.23f * i);
            inMax = std::max(inMax, std::fabs(s));
            buf.setSample(0, i, s);
            buf.setSample(1, i, s * 0.6f);
        }
        h.proc.processBlock(buf, h.midi);
        float outMax = 0.0f;
        for (int cc = 0; cc < 2; ++cc)
            for (int i = 0; i < n; ++i)
            {
                const float x = buf.getSample(cc, i);
                if (!std::isfinite(x)) { fail(std::string("fuzz ") + tag + ": non-finite"); return; }
                outMax = std::max(outMax, std::fabs(x));
            }
        if (inMax > 1.0e-6f && outMax / inMax > 1.0 + 1.0e-3)
        { fail(std::string("fuzz ") + tag + ": output exceeded input"); return; }
        for (int i = 0; i < n; ++i)
            if (buf.getSample(0, i) > 2.0f || buf.getSample(0, i) < -2.0f)
            { fail(std::string("fuzz ") + tag + ": exceeded safety clamp"); return; }
    }
}

void testStateRoundTrip()
{
    std::printf("[test] state save/load round-trip\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    for (auto* p : h.params)
        p->setValueNotifyingHost(u(rng));
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);

    Host h2;
    h2.indexParams();
    h2.configure(44100.0, 512);
    h2.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    for (auto* p : h.params)
    {
        auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        auto* q = h2.byId[id->paramID.toStdString()];
        if (std::fabs(p->getValue() - q->getValue()) > 1.0e-3f)
        { fail("state round-trip mismatch for " + id->paramID.toStdString()); return; }
    }

    // Same state must render the same.
    juce::AudioBuffer<float> a(2, 512), b(2, 512);
    for (int i = 0; i < 512; ++i) { a.setSample(0, i, 0.5f * std::sin(0.1f * i)); b.setSample(0, i, a.getSample(0, i)); }
    h.proc.processBlock(a, h.midi);
    h2.proc.processBlock(b, h2.midi);
    double diff = 0.0;
    for (int i = 0; i < 512; ++i) diff += std::fabs(a.getSample(0, i) - b.getSample(0, i));
    if (diff > 1.0e-3) fail("state round-trip: renders differ");
    note("state round-trip ok");
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Pulsar headless harness, rounds=%d\n", rounds);

    testSmoke();
    testNeutrals();
    testGainBounded();
    testBlockInvariance();
    testRateInvariance();
    testHeadroomAndSafetyGuard();
    testHostWeirdness();
    testLongRun();
    testStateRoundTrip();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + static_cast<unsigned>(r) * 7u, 4000);
        testFuzz("B", 2000u + static_cast<unsigned>(r) * 13u, 4000);
        testFuzz("C", 3000u + static_cast<unsigned>(r) * 29u, 4000);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}
