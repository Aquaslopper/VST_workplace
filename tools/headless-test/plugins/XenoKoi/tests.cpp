// Headless test harness for the XenoKoi plugin.
//
// Simulates a VST3 host (FL Studio-like): parameter automation, state
// save/load, bus layout changes, sample rate / block size churn, double
// precision processing, hostile input data. After every phase it verifies the
// plugin still produces audio ("alive") with two probe configurations:
//   - golden: default parameters (dry passthrough)
//   - wetProbe: defaults with the wet path fully engaged (synergy 50%)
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
#include <sys/wait.h>
#include <unistd.h>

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
    double phL = 0.0, phR = 0.0, phK = 0.0;
    juce::MidiBuffer midi;
    std::vector<float> window;   // rolling output window for silence detection
    int windowPos = 0;
    int samplesSinceCheck = 0;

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
        setNorm("synergy", 0.5f);
        setNorm("space", 0.6f);
        setNorm("boost", 0.3f);
        setNorm("chorus_amount", 0.4f);
        setNorm("dysergie", 1.0f);
        setNorm("output", 1.0f);
        setNorm("active", 1.0f);
    }

    bool configure(double sampleRate, int block, bool sidechain, int mainChannels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = mainChannels == 1 ? juce::AudioChannelSet::mono()
                                           : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        layout.getChannelSet(true, 1) = sidechain ? juce::AudioChannelSet::stereo()
                                                  : juce::AudioChannelSet::disabled();
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        window.assign(2048, 0.0f);
        windowPos = 0;
        samplesSinceCheck = 0;
        return ok;
    }

    BlockResult run(int n, bool feedSidechain = true) { return runT<float>(n, feedSidechain); }
    BlockResult runDouble(int n, bool feedSidechain = true) { return runT<double>(n, feedSidechain); }

    template <typename T>
    BlockResult runT(int n, bool feedSidechain = true)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh = proc.getChannelCountOfBus(true, 0);
        const int scCh = proc.getChannelCountOfBus(true, 1);
        const int bufCh = std::max(std::max(inCh + scCh, outCh), 1);
        juce::AudioBuffer<T> buf(bufCh, n);
        buf.clear();

        const double dtL = 440.0 / sr, dtR = 660.0 / sr, dtK = 110.0 / sr;
        for (int i = 0; i < n; ++i)
        {
            phL += dtL; if (phL >= 1.0) phL -= 1.0;
            phR += dtR; if (phR >= 1.0) phR -= 1.0;
            phK += dtK; if (phK >= 1.0) phK -= 1.0;
            const auto sl = static_cast<T>(kAmp * std::sin(6.283185307179586 * phL));
            const auto sr_ = static_cast<T>(kAmp * std::sin(6.283185307179586 * phR));
            if (inCh > 0) buf.setSample(0, i, sl);
            if (inCh > 1) buf.setSample(1, i, sr_);
            if (scCh > 0 && feedSidechain)
                for (int c = 0; c < scCh; ++c)
                    buf.setSample(inCh + c, i, static_cast<T>(kAmp * std::sin(6.283185307179586 * phK)));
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
        samplesSinceCheck += n;
        return r;
    }

    // RMS of the recent output envelope window (peak-abs averaged).
    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / (double) window.size();
    }

    // Values that legitimately produce digital silence with the default engine.
    bool silenceExplainableByParams() const
    {
        const float dy = norm("dysergie");
        const float syn = norm("synergy");
        const float act = norm("active");
        const float bo = norm("boost");
        const float sp = norm("space");
        const float ch = norm("chorus_amount");
        if (dy > 0.001f) return false;                     // dry path audible
        const bool wetSilent = syn < 0.001f || act < 0.5f
            || (bo < 0.001f && sp < 0.001f && ch < 0.001f);
        return wetSilent;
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
            {
                if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                    std::printf(" %s=%.4f", id->paramID.toRawUTF8(), v);
            }
        }
        std::printf("\n");
    }
};

// Investigate a suspicious silent window: restore golden + wet probe params and
// check whether audio comes back. Returns true if the plugin is alive again.
bool investigate(Host& h, const char* context)
{
    const bool sane = h.paramsSane();
    const double lvl = h.windowLevel();
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d\n",
                context, lvl, (int) sane);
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
            note(std::string(context) + ": silence reproduced, recovered after parameter refresh "
                 "(parameter-driven death)");
        h.setWetProbe();
        return true;
    }

    fail(std::string(context) + ": HARD DEATH - audio does not come back after parameter refresh "
         "(engine state dead). golden=" + std::to_string(goldenAlive) +
         " wetProbe=" + std::to_string(wetAlive));
    h.dumpParams("hard-death");
    return false;
}

// ---------------------------------------------------------------------------

void testSmoke()
{
    std::printf("[test] smoke: defaults, float + double precision\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512, false);
    h.setAllDefaults();

    double worst = 1e9;
    for (int i = 0; i < 200; ++i)
    {
        const auto r = h.run(512);
        worst = std::min(worst, r.rms);
        if (!r.finite) { fail("smoke: non-finite output"); break; }
    }
    if (worst < 1.0e-3) fail("smoke: output died (rms " + std::to_string(worst) + ")");

    // double precision path
    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || r.rms < 1.0e-3) { fail("smoke(double): died"); break; }
    }

    // wet probe must be alive
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("smoke: wetProbe dead");
}

// Regression: Delay::tap's float wraparound used to round a tiny-negative
// (index - delay) up to exactly `capacity` when frac(delay) sat within ~half
// an ULP of 0, reading one float past the ring buffer. The garbage/NaN then
// poisoned the comb/allpass feedback state for good -> digital silence.
// Deterministic crash combo (verified against the plugin's exact float
// arithmetic): 8 kHz, space=0.4 (room=0.004), size=67% -> comb[7] delay of
// 130.000015259; once the index reaches 130 the tap reads data[1118] of an
// 1118-float ring.
void testTapRounding()
{
    std::printf("[test] delay tap float-rounding wrap (regression)\n");
    Host h;
    h.indexParams();
    h.configure(8000.0, 256, false);
    h.setWetProbe();                 // NB: calls setAllDefaults(), so the
    h.setNorm("space", 0.004f);      // combo must be applied AFTER it:
    h.setNorm("size", 0.17f);        // room = round(0.4*10)/1000 = 0.004,
    h.setNorm("stereo_offset", 0.0f); // sizeTrim = 67% -> comb[7] delay of
                                      // 130.000015259; at index 130 the tap
                                      // reads data[1118] of a 1118-float ring
    // let the room macro settle, then index sweeps past floor(delay)
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(256);
        if (!r.finite) { fail("tap rounding: non-finite output"); return; }
    }
    h.setWetProbe();
    for (int i = 0; i < 10; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-5) fail("tap rounding: wetProbe dead");

    // plus a broad sweep of the smoothed delay path at 44.1 kHz
    h.configure(44100.0, 512, false);
    h.setNorm("space", 0.5f);
    h.setNorm("size", 0.5f);
    for (int round = 0; round < 40; ++round)
    {
        h.setNorm("space", (round & 1) ? 1.0f : 0.0f);
        h.setNorm("size", (round & 1) ? 0.0f : 1.0f);
        for (int i = 0; i < 40; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite) { fail("tap rounding: non-finite output"); return; }
        }
    }
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256, false);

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
                if (!r.finite)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite output");
                    break;
                }
            }
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
            {
                investigate(h, ("sweep " + id + "=" + std::to_string(extreme)).c_str());
            }
        }
    }

    // every parameter at max simultaneously (stress extremes)
    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("all-params-max: non-finite output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
        investigate(h, "all-params-max");

    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("all-params-min: non-finite output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
        investigate(h, "all-params-min");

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
    h.configure(44100.0, 512, false);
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
            switch (eventDist(rng) % 7)
            {
                case 0: // state round trip (FL preset/state reload)
                {
                    juce::MemoryBlock state;
                    h.proc.getStateInformation(state);
                    h.proc.setStateInformation(state.getData(), (int) state.getSize());
                    break;
                }
                case 1: // reset
                    h.proc.reset();
                    break;
                case 2: // release + prepare (host stop/start)
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    break;
                case 3: // sample rate / block size change
                {
                    const double newSr = rates[eventDist(rng) % 6];
                    const int newBlock = 64 << (eventDist(rng) % 4); // 64..512
                    h.configure(newSr, newBlock, (eventDist(rng) & 1) != 0);
                    break;
                }
                case 4: // bus layout toggle (sidechain on/off)
                    h.configure(h.sr, h.maxBlock, (eventDist(rng) & 1) != 0);
                    break;
                case 5: // mono layout
                    h.configure(h.sr, h.maxBlock, false, 1);
                    break;
                default:
                    break;
            }
        }

        const auto r = h.run(n);
        if (!r.finite)
        {
            investigate(h, ("fuzz non-finite @ it " + std::to_string(it)).c_str());
            h.setWetProbe();
            sinceWindowCheck = 0;
            continue;
        }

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

    // Final health check with the wet path engaged: catches deaths hidden behind
    // silent parameter combinations during the fuzz.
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
        h.configure(44100.0, 128 + 64 * (round % 7), (round & 1) != 0);
        for (int i = 0; i < 10; ++i)
        {
            const auto r = h.run(128);
            if (!r.finite) { fail("lifecycle: non-finite output"); return; }
        }
        if (h.windowLevel() < 1.0e-9)
        {
            investigate(h, "lifecycle");
            h.setWetProbe();
        }
        if (round % 3 == 0) h.proc.reset();
        if (round % 5 == 0) h.proc.releaseResources();
    }

    // FL-style reconfigure: setPlayConfigDetails (disables side buses by design)
    h.proc.setPlayConfigDetails(2, 2, 44100.0, 512);
    h.proc.prepareToPlay(44100.0, 512);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("lifecycle: dead after setPlayConfigDetails");
}

void testLayouts()
{
    std::printf("[test] bus layouts: mono/stereo, sidechain on/off\n");
    Host h;
    h.indexParams();

    struct Case { bool sc; int ch; const char* name; };
    const Case cases[] = { { false, 2, "stereo" }, { false, 1, "mono" },
                           { true, 2, "stereo+sc" }, { true, 1, "mono+sc" } };
    for (const auto& c : cases)
    {
        h.configure(48000.0, 256, c.sc, c.ch);
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(256);
        const double lvl = h.windowLevel();
        if (lvl < 1.0e-4)
            investigate(h, (std::string("layout ") + c.name).c_str());
    }

    // Sidechain bus enabled in the layout, but host passes only main channels
    // (some hosts hand the plugin a shorter buffer than the layout implies).
    // Known-crash scenario: run it in a forked child so the rest of the suite
    // survives; the parent records the outcome.
    h.configure(48000.0, 256, true, 2);
    h.setWetProbe();
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            juce::AudioBuffer<float> buf(2, 256); // SC channels missing!
            for (int i = 0; i < 256; ++i)
            {
                buf.setSample(0, i, 0.4f * std::sin(0.05 * i));
                buf.setSample(1, i, 0.4f * std::sin(0.07 * i));
            }
            juce::MidiBuffer midi;
            h.proc.processBlock(buf, midi); // OOB if getBusBuffer misbehaves
            double sum = 0;
            for (int i = 0; i < 256; ++i) sum += std::fabs(buf.getSample(0, i));
            if (sum < 1.0e-9) _exit(3); // main bus must keep rendering
            _exit(0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFSIGNALED(status))
            fail("short sidechain buffer: processBlock crashed with signal " +
                 std::to_string(WTERMSIG(status)) +
                 " (OOB sidechain read in render())");
        else if (WEXITSTATUS(status) == 3)
            fail("short sidechain buffer: main output went silent (must render without the key)");
        else if (WEXITSTATUS(status) != 0)
            fail("short sidechain buffer: child exited " + std::to_string(WEXITSTATUS(status)));
        else
            note("short sidechain buffer: survived");
    }

    // Re-enable a proper layout afterwards and verify recovery.
    h.configure(48000.0, 256, false, 2);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) fail("layout: dead after short-buffer test");
}

// Verifies the INT/EXT sidechain detector actually drives the output trim:
// EXT ducks on the key signal only, INT ducks on its own input only.
// Defaults: threshold -21.94 dBFS (linear 0.08), SC Amount -5.05 dB (gain
// ~0.56), attack/release 100 ms -> settle within ~700 ms of audio.
void testSidechain()
{
    std::printf("[test] sidechain INT/EXT ducking\n");
    Host h;
    h.indexParams();
    const auto measure = [&](bool ext, bool withKey)
    {
        h.configure(44100.0, 512, true);
        h.setNorm("external", ext ? 1.0f : 0.0f);
        for (int i = 0; i < 60; ++i) h.run(512, withKey);
        return h.windowLevel();
    };
    const double extKey = measure(true, true);
    const double extNoKey = measure(true, false);
    const double intKey = measure(false, true);
    const double intNoKey = measure(false, false);
    std::printf("  [sc] ext+key=%.4f ext-nokey=%.4f int+key=%.4f int-nokey=%.4f\n",
                extKey, extNoKey, intKey, intNoKey);
    if (extNoKey < 1.0e-4 || intNoKey < 1.0e-4) { fail("sidechain: silent without key"); return; }
    if (extKey > 0.75 * extNoKey)
        fail("sidechain: EXT did not duck on the key (ratio " +
             std::to_string(extKey / extNoKey) + ")");
    const double ratio = intKey / intNoKey;
    if (std::abs(ratio - 1.0) > 0.05)
        fail("sidechain: INT reacted to the key instead of ignoring it (ratio " +
             std::to_string(ratio) + ")");
}

void testHeadroomAndSafetyGuard()
{
    std::printf("[test] floating-point headroom and +/-2 safety guard\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 16, false);
    h.setAllDefaults();
    h.setNorm("duck", 0.0f);

    const auto check = [&](auto sample, const char* precision)
    {
        using Sample = decltype(sample);
        juce::AudioBuffer<Sample> buffer(2, 4);
        for (int i = 0; i < 4; ++i)
        {
            buffer.setSample(0, i, static_cast<Sample>(1.5));
            buffer.setSample(1, i, static_cast<Sample>(-1.5));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buffer, midi);
        if (!(buffer.getSample(0, 0) > static_cast<Sample>(1.4)
              && buffer.getSample(0, 0) < static_cast<Sample>(2.0)
              && buffer.getSample(1, 0) < static_cast<Sample>(-1.4)
              && buffer.getSample(1, 0) > static_cast<Sample>(-2.0)))
            fail(std::string(precision) + ": signal below safety ceiling lost >0 dBFS headroom");

        for (int i = 0; i < 4; ++i)
        {
            buffer.setSample(0, i, static_cast<Sample>(3.0));
            buffer.setSample(1, i, static_cast<Sample>(-3.0));
        }
        h.proc.processBlock(buffer, midi);
        if (buffer.getSample(0, 0) != static_cast<Sample>(2.0)
            || buffer.getSample(1, 0) != static_cast<Sample>(-2.0))
            fail(std::string(precision) + ": final +/-2 safety guard was not applied");
    };

    check(0.0f, "float");
    check(0.0, "double");
}

void testHostWeirdness()
{
    std::printf("[test] hostile input: NaN/Inf, hot, denormal, zero-length blocks\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512, false);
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

    // zero-length block
    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }

    // very hot input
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
            if (!std::isfinite(buf.getSample(0, s)))
            { fail("hot input: non-finite output"); i = 100; break; }
    }

    // denormal inputs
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
    struct Case { const char* name; double sr; bool sc; };
    const Case cases[] = { { "192k-max", 192000.0, false },
                           { "8k-max", 8000.0, false },
                           { "44k-sc", 44100.0, true } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512, c.sc);
        h.setWetProbe();
        // aggressive settings: max size, offsets, frequencies, chorus depth
        h.setNorm("size", 1.0f);
        h.setNorm("stereo_offset", 1.0f);
        h.setNorm("bass_freq", 1.0f);
        h.setNorm("room_hp", 1.0f);
        h.setNorm("room_lp", 1.0f);
        h.setNorm("chorus_hp", 1.0f);
        h.setNorm("depth", 1.0f);
        h.setNorm("predelay", 1.0f);
        h.setNorm("decay", 1.0f);
        h.setNorm("diffusion", 1.0f);
        const int blocks = (int) (10.0 * c.sr / 512.0); // ~10 seconds
        for (int i = 0; i < blocks; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite)
            {
                fail(std::string("longrun ") + c.name + ": non-finite output at block " +
                     std::to_string(i));
                break;
            }
        }
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(512);
        if (h.windowLevel() < 1.0e-4)
            fail(std::string("longrun ") + c.name + ": wetProbe dead at end");
        else
            note(std::string("longrun ") + c.name + ": ok");
    }
}

void testStereoOffsetCombos()
{
    std::printf("[test] stereo offset / size extremes (clamped delay region)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512, false);
    h.setWetProbe();
    for (float off : { 0.0f, 0.5f, 1.0f })
        for (float size : { 0.0f, 0.5f, 1.0f })
        {
            h.setNorm("stereo_offset", off);
            h.setNorm("size", size);
            for (int i = 0; i < 30; ++i)
            {
                const auto r = h.run(512);
                if (!r.finite)
                {
                    fail("offset/size " + std::to_string(off) + "/" + std::to_string(size) +
                         ": non-finite output");
                    return;
                }
            }
            if (h.windowLevel() < 1.0e-9)
            {
                investigate(h, "offset/size");
                h.setWetProbe();
            }
        }
}
} // namespace

int main(int argc, char** argv)
{
    if (std::getenv("ONLY_TAP")) { testTapRounding(); std::printf("ONLY_TAP done, failures=%d\n", failures); return failures != 0; }
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("XenoKoi headless harness, rounds=%d\n", rounds);

    testSmoke();
    testTapRounding();
    testParamSweep();
    testLifecycle();
    testLayouts();
    testSidechain();
    testHeadroomAndSafetyGuard();
    testHostWeirdness();
    testStereoOffsetCombos();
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
