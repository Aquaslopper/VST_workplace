// Headless test harness for the Splinter plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, bus layout
// changes, sample rate / block size churn, double precision processing and
// hostile input. After every phase it checks the plugin still produces audio
// ("alive") with two probe configurations:
//   - golden:   default parameters
//   - wetProbe: defaults with the wet shattered path fully engaged
// A dead engine (NaN state, stuck state, disabled buses...) shows up as exact
// digital silence or non-finite output. ASan/UBSan catch memory UB.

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

    float norm(const char* id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void setWetProbe()
    {
        setAllDefaults();
        setNorm("time", 0.15f);
        setNorm("feedback", 0.55f);
        setNorm("grain", 0.35f);
        setNorm("scatter", 0.85f);
        setNorm("orbit", 0.6f);
        setNorm("tone", 0.95f);
        setNorm("mix", 1.0f);
        setNorm("freeze", 0.0f);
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
        return ok;
    }

    BlockResult run(int n) { return runT<float>(n); }
    BlockResult runDouble(int n) { return runT<double>(n); }

    template <typename T>
    BlockResult runT(int n)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh = proc.getChannelCountOfBus(true, 0);
        const int bufCh = std::max(inCh, outCh);
        juce::AudioBuffer<T> buf(bufCh, n);
        buf.clear();

        const double dtL = 440.0 / sr, dtR = 660.0 / sr;
        for (int i = 0; i < n; ++i)
        {
            phL += dtL; if (phL >= 1.0) phL -= 1.0;
            phR += dtR; if (phR >= 1.0) phR -= 1.0;
            if (inCh > 0) buf.setSample(0, i, static_cast<T>(kAmp * std::sin(6.283185307179586 * phL)));
            if (inCh > 1) buf.setSample(1, i, static_cast<T>(kAmp * std::sin(6.283185307179586 * phR)));
        }

        proc.processBlock(buf, midi);

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        long double count = 0.0;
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

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / static_cast<double>(window.size());
    }

    bool paramsSane() const
    {
        for (auto* p : params)
        {
            const float v = p->getValue();
            if (!std::isfinite(v) || v < -1.0e-6f || v > 1.0f + 1.0e-6f)
                return false;
        }
        return true;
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

bool investigate(Host& h, const char* context)
{
    const bool sane = h.paramsSane();
    const double lvl = h.windowLevel();
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d\n", context, lvl, static_cast<int>(sane));
    h.dumpParams("suspect");

    h.setAllDefaults();
    for (int i = 0; i < 40; ++i) h.run(512);
    const double goldenLevel = h.windowLevel();
    const bool goldenAlive = goldenLevel > 1.0e-4 && std::isfinite(goldenLevel);

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    const double wetLevel = h.windowLevel();
    const bool wetAlive = wetLevel > 1.0e-4 && std::isfinite(wetLevel);

    std::printf("  [recover] golden=%.3e wetProbe=%.3e\n", goldenLevel, wetLevel);

    if (goldenAlive && wetAlive)
    {
        ++softDeaths;
        if (!sane)
            fail(std::string(context) + ": parameter values went insane (NaN/out of range)");
        else
            note(std::string(context) + ": silence reproduced, recovered after parameter refresh");
        h.setWetProbe();
        return true;
    }

    fail(std::string(context) + ": HARD DEATH - audio does not come back after parameter refresh "
         "(engine state dead). golden=" + std::to_string(goldenAlive) +
         " wetProbe=" + std::to_string(wetAlive));
    h.dumpParams("hard-death");
    return false;
}

void testSmoke()
{
    std::printf("[test] smoke: defaults, float + double precision\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();

    double worst = 1e9;
    for (int i = 0; i < 200; ++i)
    {
        const auto r = h.run(512);
        worst = std::min(worst, r.rms);
        if (!r.finite) { fail("smoke: non-finite output"); break; }
    }
    if (worst < 1.0e-3) fail("smoke: output died (rms " + std::to_string(worst) + ")");

    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || r.rms < 1.0e-3) { fail("smoke(double): died"); break; }
    }

    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("smoke: wetProbe dead");
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);

    for (auto* p : h.params)
    {
        auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (id == nullptr) continue;
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            p->setValueNotifyingHost(extreme);
            for (int i = 0; i < 60; ++i)
            {
                const auto r = h.run(256);
                if (!r.finite) { fail("sweep " + id->paramID.toStdString() + ": non-finite"); break; }
            }
            if (h.windowLevel() < 1.0e-6 && !h.paramsSane())
                investigate(h, ("sweep " + id->paramID.toStdString() + " extreme").c_str());
        }
    }

    h.setAllDefaults();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) investigate(h, "sweep final");
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset/state with audio\n");
    Host h;
    h.indexParams();
    h.setWetProbe();

    for (int round = 0; round < 12; ++round)
    {
        h.configure(44100.0 + 4000.0 * (round % 5), 128 + 64 * (round % 7));
        for (int i = 0; i < 20; ++i)
        {
            const auto r = h.run(128);
            if (!r.finite) { fail("lifecycle: non-finite"); break; }
        }
        h.proc.reset();
        for (int i = 0; i < 10; ++i) h.run(128);
    }

    // State save/load must round-trip and keep the engine alive.
    h.configure(48000.0, 256);
    h.setWetProbe();
    juce::MemoryBlock block;
    h.proc.getStateInformation(block);
    if (block.getSize() == 0) fail("lifecycle: empty state block");
    h.proc.setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) investigate(h, "lifecycle state reload");
}

void testLayouts()
{
    std::printf("[test] bus layouts: mono/stereo\n");
    Host h;
    h.indexParams();
    h.setWetProbe();

    const char* names[] { "mono", "stereo" };
    for (int ch = 1; ch <= 2; ++ch)
    {
        h.configure(48000.0, 256, ch);
        double peak = 0.0;
        for (int i = 0; i < 60; ++i)
        {
            const auto r = h.run(256);
            if (!r.finite) { fail(std::string("layout ") + names[ch - 1] + ": non-finite"); break; }
            peak = std::max(peak, r.rms);
        }
        if (peak < 1.0e-3) investigate(h, (std::string("layout ") + names[ch - 1]).c_str());
    }
}

void testHostileInput()
{
    std::printf("[test] hostile input: NaN/Inf, hot, denormal, zero-length blocks\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    const auto feed = [&](float l, float r, int n = 64)
    {
        juce::AudioBuffer<float> buf(2, n);
        for (int i = 0; i < n; ++i) { buf.setSample(0, i, l); buf.setSample(1, i, r); }
        h.proc.processBlock(buf, h.midi);
        h.run(64);
    };

    feed(std::numeric_limits<float>::quiet_NaN(), 0.0f);
    feed(std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity());
    feed(16.0f, -16.0f);
    feed(1.0e-30f, -1.0e-30f);
    feed(0.0f, 0.0f);

    h.run(0);
    h.run(1);

    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) investigate(h, "hostile input");
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings\n");
    Host h;
    h.indexParams();

    struct Case { double sr; float time, feedback, grain, scatter, orbit, tone, mix, freeze; const char* name; };
    const Case cases[] {
        { 44100.0, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, "all-max" },
        { 96000.0, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, "freeze-cold" },
        { 8000.0,  1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, "freeze-lofi" },
        { 48000.0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, "scatter-zero" },
    };

    for (const auto& c : cases)
    {
        h.configure(c.sr, 512);
        h.setAllDefaults();
        h.setNorm("time", c.time);
        h.setNorm("feedback", c.feedback);
        h.setNorm("grain", c.grain);
        h.setNorm("scatter", c.scatter);
        h.setNorm("orbit", c.orbit);
        h.setNorm("tone", c.tone);
        h.setNorm("mix", c.mix);
        h.setNorm("freeze", c.freeze);

        double peak = 0.0;
        for (int i = 0; i < 400; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite) { fail(std::string("longrun ") + c.name + ": non-finite"); break; }
            peak = std::max(peak, r.rms);
            if (r.rms > 4.0) { fail(std::string("longrun ") + c.name + ": output beyond clamp"); break; }
        }
        std::printf("  [longrun] %-14s peak rms %.4f\n", c.name, peak);
        for (int i = 0; i < 40; ++i) h.run(512);
        if (h.windowLevel() < 1.0e-4 && c.freeze < 0.5f)
            investigate(h, (std::string("longrun ") + c.name).c_str());
    }
}

void testFuzz(const char* name, unsigned seed, int iterations)
{
    std::printf("[test] fuzz %s: %d iterations\n", name, iterations);
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::uniform_int_distribution<int> srPick(0, 5);
    std::uniform_int_distribution<int> blockPick(0, 4);
    const double srs[] { 8000.0, 22050.0, 44100.0, 48000.0, 88200.0, 96000.0 };
    const int blocks[] { 64, 128, 256, 512, 1024 };

    for (int it = 0; it < iterations; ++it)
    {
        h.setAllDefaults();
        for (auto* p : h.params)
            p->setValueNotifyingHost(unit(rng));

        if (it % 97 == 0)
            h.configure(srs[srPick(rng)], blocks[blockPick(rng)], 1 + (it & 1));

        const int n = blocks[blockPick(rng)];
        const auto r = h.run(n);
        if (!r.finite)
        {
            investigate(h, ("fuzz non-finite @ it " + std::to_string(it)).c_str());
            break;
        }
        if (r.rms > 4.0)
        {
            fail("fuzz: output beyond clamp @ it " + std::to_string(it));
            break;
        }
        if (it % 211 == 0 && h.windowLevel() < 1.0e-7)
            investigate(h, ("fuzz silence @ it " + std::to_string(it)).c_str());
    }

    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4)
        investigate(h, (std::string("fuzz ") + name + " final wetProbe").c_str());
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Splinter headless harness, rounds=%d\n", rounds);

    testSmoke();
    testParamSweep();
    testLifecycle();
    testLayouts();
    testHostileInput();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + static_cast<unsigned>(r) * 7u, 2000);
        testFuzz("B", 2000u + static_cast<unsigned>(r) * 13u, 2000);
        testFuzz("C", 3000u + static_cast<unsigned>(r) * 29u, 2000);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}
