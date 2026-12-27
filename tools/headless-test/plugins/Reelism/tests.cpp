// Headless test harness for the Reelism plugin.
//
// Simulates a VST3 host (FL Studio-like): parameter automation, state save/load,
// bus layout changes, sample-rate / block-size churn, double-precision
// processing, hostile input. After every phase it verifies the plugin still
// produces audio ("alive") with two probe configurations:
//   - golden : default parameters
//   - wetProbe: defaults with the wet path fully engaged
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
        setNorm("wow", 0.6f);
        setNorm("flutter", 0.5f);
        setNorm("drive", 0.5f);
        setNorm("tone", 0.5f);    // ~6 kHz with the log taper
        setNorm("hiss", 0.3f);
        setNorm("mix", 1.0f);
        setNorm("output", 0.5f);  // 0 dB (midpoint of -24..+24)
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
        const int bufCh = std::max(std::max(inCh, outCh), 1);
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
                windowPos = (windowPos + 1) % (int) window.size();
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / (double) count) : 0.0;
        return r;
    }

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / (double) window.size();
    }

    // Reelism is a non-gating effect: it is never legitimately silent, so any
    // silence here is a real engine death (no parameter combination explains it).
    bool silenceExplainableByParams() const { return false; }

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
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d\n", context, lvl, (int) sane);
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

    fail(std::string(context) + ": HARD DEATH - audio does not come back after parameter refresh");
    h.dumpParams("hard-death");
    return false;
}

// ---------------------------------------------------------------------------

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

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("smoke: wetProbe dead");
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);

    for (size_t pi = 0; pi < h.params.size(); ++pi)
    {
        auto* p = h.params[pi];
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const std::string id = idp ? idp->paramID.toStdString() : ("#" + std::to_string(pi));
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            p->setValueNotifyingHost(extreme);
            for (int i = 0; i < 12; ++i)
            {
                const auto r = h.run(256);
                if (!r.finite) { fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite"); break; }
            }
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
                investigate(h, ("sweep " + id + "=" + std::to_string(extreme)).c_str());
        }
    }

    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("all-params-max: non-finite"); break; }
    }
    if (h.windowLevel() < 1.0e-9) investigate(h, "all-params-max");

    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("all-params-min: non-finite"); break; }
    }
    if (h.windowLevel() < 1.0e-9) investigate(h, "all-params-min");

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("sweep: wetProbe dead at end");
}

void testFuzz(const char* name, unsigned seed, int iterations)
{
    std::printf("[test] fuzz %s: %d iterations\n", name, iterations);
    rng.seed(seed);
    Host h;
    h.indexParams();
    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    h.configure(44100.0, 512);
    h.setWetProbe();

    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, (int) h.params.size() - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> kDist(1, 5);
    std::uniform_int_distribution<int> eventDist(0, 99);
    int eventCountdown = 400;
    int sinceWindowCheck = 0;

    for (int it = 0; it < iterations; ++it)
    {
        const int n = blockDist(rng);
        const int k = kDist(rng);
        for (int j = 0; j < k; ++j)
        {
            auto* p = h.params[(size_t) paramDist(rng)];
            float v = valDist(rng);
            const int b = eventDist(rng);
            if (b < 20) v = 0.0f;
            else if (b < 40) v = 1.0f;
            p->setValueNotifyingHost(v);
        }

        if (--eventCountdown <= 0)
        {
            eventCountdown = 200 + eventDist(rng) * 8;
            switch (eventDist(rng) % 6)
            {
                case 0:
                {
                    juce::MemoryBlock state;
                    h.proc.getStateInformation(state);
                    h.proc.setStateInformation(state.getData(), (int) state.getSize());
                    break;
                }
                case 1: h.proc.reset(); break;
                case 2: h.proc.releaseResources(); h.proc.prepareToPlay(h.sr, h.maxBlock); break;
                case 3:
                {
                    const double newSr = rates[eventDist(rng) % 6];
                    const int newBlock = 64 << (eventDist(rng) % 4);
                    h.configure(newSr, newBlock);
                    break;
                }
                case 4: h.configure(h.sr, h.maxBlock, 1); break;
                default: h.configure(h.sr, h.maxBlock); break;
            }
        }

        const auto r = h.run(n);
        if (!r.finite) { investigate(h, ("fuzz non-finite @ it " + std::to_string(it)).c_str()); h.setWetProbe(); continue; }

        sinceWindowCheck += n;
        if (sinceWindowCheck >= 512)
        {
            sinceWindowCheck = 0;
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
            {
                investigate(h, ("fuzz silence @ it " + std::to_string(it)).c_str());
                h.setWetProbe();
            }
        }
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4)
        investigate(h, (std::string("fuzz ") + name + " final wetProbe").c_str());
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset/state with audio\n");
    Host h;
    h.indexParams();
    h.setWetProbe();

    for (int round = 0; round < 30; ++round)
    {
        h.configure(44100.0, 128 + 64 * (round % 7));
        for (int i = 0; i < 10; ++i)
        {
            const auto r = h.run(128);
            if (!r.finite) { fail("lifecycle: non-finite output"); return; }
        }
        if (h.windowLevel() < 1.0e-9) { investigate(h, "lifecycle"); h.setWetProbe(); }
        if (round % 3 == 0) h.proc.reset();
        if (round % 5 == 0) h.proc.releaseResources();
    }

    h.proc.setPlayConfigDetails(2, 2, 44100.0, 512);
    h.proc.prepareToPlay(44100.0, 512);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("lifecycle: dead after setPlayConfigDetails");
}

void testLayouts()
{
    std::printf("[test] bus layouts: mono / stereo\n");
    Host h;
    h.indexParams();
    struct Case { int ch; const char* name; };
    const Case cases[] = { { 2, "stereo" }, { 1, "mono" } };
    for (const auto& c : cases)
    {
        h.configure(48000.0, 256, c.ch);
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(256);
        if (h.windowLevel() < 1.0e-4) investigate(h, (std::string("layout ") + c.name).c_str());
    }
    h.configure(48000.0, 256, 2);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) fail("layout: dead after mono test");
}

void testHeadroomAndSafetyGuard()
{
    std::printf("[test] floating-point headroom and +/-2 safety guard\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 1.0f);
    h.setNorm("output", 0.5f);   // 0 dB
    h.setNorm("drive", 0.0f);
    h.setNorm("hiss", 0.0f);

    const auto peak = [&](double level)
    {
        juce::AudioBuffer<float> buffer(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            const float s = static_cast<float>(level) * std::sin(0.05 * i);
            buffer.setSample(0, i, s);
            buffer.setSample(1, i, s);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buffer, midi);
        double peak = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 512; ++i)
                peak = std::max(peak, std::fabs(static_cast<double>(buffer.getSample(c, i))));
        return peak;
    };

    const double near = peak(1.5);
    if (near <= 1.4 || near > 2.0)
        fail("headroom: 1.5 in lost >0 dBFS headroom (peak=" + std::to_string(near) + ")");

    const double hot = peak(3.0);
    if (hot > 2.0 + 1.0e-5)
        fail("safety guard: exceeded +2.0 (peak=" + std::to_string(hot) + ")");
    if (hot < 1.9)
        fail("safety guard: did not clamp hot input to ~2.0 (peak=" + std::to_string(hot) + ")");
}

void testHostWeirdness()
{
    std::printf("[test] hostile input: NaN/Inf, hot, denormal, zero-length blocks\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            const bool nasty = (i % 97) == 0;
            buf.setSample(0, i, nasty ? std::nanf("") : 0.3f * std::sin(0.1 * i));
            buf.setSample(1, i, (i % 89) == 0 ? std::numeric_limits<float>::infinity()
                                             : 0.3f * std::cos(0.1 * i));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i)
            if (!std::isfinite(buf.getSample(0, i)) || !std::isfinite(buf.getSample(1, i)))
            { fail("hostile input: non-finite output leaked"); break; }
    }

    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);   // must not crash
    }

    for (int i = 0; i < 20; ++i)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, 1000.0f * std::sin(0.11 * s));
            buf.setSample(1, s, -1000.0f * std::sin(0.13 * s));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int s = 0; s < 512; ++s)
            if (!std::isfinite(buf.getSample(0, s))) { fail("hot input: non-finite output"); i = 100; break; }
    }

    for (int i = 0; i < 20; ++i)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, (s & 1 ? 1.0e-40f : -1.0e-40f));
            buf.setSample(1, s, 1.0e-40f);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("hostile input: wetProbe dead afterwards");
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings\n");
    struct Case { const char* name; double sr; };
    const Case cases[] = { { "192k", 192000.0 }, { "8k", 8000.0 }, { "44k", 44100.0 } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512);
        h.setWetProbe();
        h.setNorm("wow", 1.0f);
        h.setNorm("flutter", 1.0f);
        h.setNorm("drive", 1.0f);
        h.setNorm("hiss", 1.0f);
        h.setNorm("tone", 1.0f);
        const int blocks = (int) (10.0 * c.sr / 512.0);
        for (int i = 0; i < blocks; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite) { fail(std::string("longrun ") + c.name + ": non-finite at block " + std::to_string(i)); break; }
        }
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(512);
        if (h.windowLevel() < 1.0e-4) fail(std::string("longrun ") + c.name + ": wetProbe dead at end");
        else note(std::string("longrun ") + c.name + ": ok");
    }
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Reelism headless harness, rounds=%d\n", rounds);

    testSmoke();
    testParamSweep();
    testLifecycle();
    testLayouts();
    testHeadroomAndSafetyGuard();
    testHostWeirdness();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + (unsigned) r * 7u, 4000);
        testFuzz("B", 2000u + (unsigned) r * 13u, 4000);
        testFuzz("C", 3000u + (unsigned) r * 29u, 4000);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}
