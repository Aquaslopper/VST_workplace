// Headless test harness for the Klangkasten plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, bus layout
// and sample-rate churn, double precision, hostile input. Thresholds are the
// ones fixed in plugins/Klangkasten/DESIGN.md before this suite was run:
// peak <= 2.0, wet-only DC mean < 1e-3, wet decay after excitation stops,
// exact Mix-0 null, block-partition null < -80 dBFS at settled parameters.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
struct BlockResult
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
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
    std::vector<float> lastBlockCh0;
    int inputMode = 0; // 0 sine, 1 silence, 2 dc
    double sineFreqL = 440.0, sineFreqR = 660.0;
    double amp = 0.5;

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
        if (it == byId.end())
        {
            std::printf("  [FAIL] unknown param id %s\n", id);
            return;
        }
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

    // Wet path fully engaged at musical defaults: mix 100 %, level 0 dB,
    // input +6 dB (norm 30/36), width 100 % (norm 0.5), hold off, pitch
    // default (110 Hz), ring default (2.5 s).
    void setWetProbe()
    {
        setAllDefaults();
        setNorm("mix", 1.0f);
        setNorm("level", 0.5f);
        setNorm("input", 30.0f / 36.0f);
        setNorm("width", 0.5f);
        setNorm("hold", 0.0f);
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

        const double dtL = sineFreqL / sr, dtR = sineFreqR / sr;
        for (int i = 0; i < n; ++i)
        {
            phL += dtL; if (phL >= 1.0) phL -= 1.0;
            phR += dtR; if (phR >= 1.0) phR -= 1.0;
            double sl = 0.0, srv = 0.0;
            if (inputMode == 0)
            {
                sl = amp * std::sin(6.283185307179586 * phL);
                srv = amp * std::sin(6.283185307179586 * phR);
            }
            else if (inputMode == 2)
            {
                sl = amp;
                srv = amp;
            }
            if (inCh > 0) buf.setSample(0, i, static_cast<T>(sl));
            if (inCh > 1) buf.setSample(1, i, static_cast<T>(srv));
        }

        proc.processBlock(buf, midi);

        BlockResult r;
        double sum = 0.0;
        long double count = 0;
        lastBlockCh0.clear();
        for (int c = 0; c < outCh; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (c == 0)
                    lastBlockCh0.push_back(static_cast<float>(x));
                if (!std::isfinite(x))
                {
                    r.finite = false;
                    continue;
                }
                sum += x * x;
                count += 1.0L;
                r.peak = std::max(r.peak, std::abs(x));
                window[windowPos] = static_cast<float>(std::fabs(x));
                windowPos = (windowPos + 1) % static_cast<int>(window.size());
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
        return r;
    }

    double windowLevel() const
    {
        double s = 0.0;
        for (float v : window)
            s += v;
        return s / static_cast<double>(window.size());
    }

    void resetPhases()
    {
        phL = 0.0;
        phR = 0.0;
    }

    // Deterministic settled render used for partition/state comparisons:
    // caller must have prepared after setting parameters, so smoothers
    // start at their targets.
    std::vector<float> capture(int totalSamples, int blockSize)
    {
        resetPhases();
        std::vector<float> out;
        out.reserve(static_cast<size_t>(totalSamples));
        int remaining = totalSamples;
        while (remaining > 0)
        {
            const int n = std::min(blockSize, remaining);
            run(n);
            out.insert(out.end(), lastBlockCh0.begin(), lastBlockCh0.end());
            remaining -= n;
        }
        return out;
    }
};

int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

bool requireWetAlive(Host& h, const char* context)
{
    h.setWetProbe();
    for (int i = 0; i < 60; ++i)
        h.run(512);
    const double lvl = h.windowLevel();
    if (lvl < 1.0e-4)
    {
        fail(std::string(context) + ": wet probe dead (window level " + std::to_string(lvl) + ")");
        return false;
    }
    return true;
}

void testSmoke()
{
    std::printf("[test] smoke: defaults, float + double\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();

    double peak = 0.0;
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.run(512);
        peak = std::max(peak, r.peak);
        if (!r.finite) { fail("smoke: non-finite"); break; }
    }
    if (peak <= 2.0 + 1e-6 && h.windowLevel() < 1.0e-3)
        fail("smoke: defaults silent");

    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || r.peak > 2.0 + 1e-6) { fail("smoke(double): non-finite or over clamp"); break; }
    }
    if (h.windowLevel() < 1.0e-4)
        fail("smoke: wet probe (double) silent");
}

void testExactNeutral()
{
    std::printf("[test] exact neutral: mix 0%% + level 0 dB nulls against input\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 0.0f);
    h.setNorm("level", 0.5f);
    for (int i = 0; i < 20; ++i)
        h.run(512); // let the mix smoother settle exactly at 0

    juce::AudioBuffer<float> buf(2, 256);
    std::vector<float> expected(256 * 2);
    for (int i = 0; i < 256; ++i)
    {
        const float l = 1.5f * static_cast<float>(std::sin(0.11 * i)) * static_cast<float>(std::cos(0.013 * i));
        const float r = -1.25f * static_cast<float>(std::cos(0.07 * i));
        buf.setSample(0, i, l);
        buf.setSample(1, i, r);
        expected[static_cast<size_t>(i)] = l;
        expected[256 + static_cast<size_t>(i)] = r;
    }
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
    for (int i = 0; i < 256; ++i)
    {
        if (buf.getSample(0, i) != expected[static_cast<size_t>(i)]
            || buf.getSample(1, i) != expected[256 + static_cast<size_t>(i)])
        {
            fail("neutral: mix 0 % output is not bit-exact dry");
            break;
        }
    }
}

void testDecayAndDc()
{
    std::printf("[test] decay gate + wet DC gate\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();
    h.sineFreqL = 110.0;
    h.sineFreqR = 110.0;
    h.inputMode = 0;

    double excitedPeak = 0.0;
    const int exciteBlocks = static_cast<int>(44100 / 512);
    for (int i = 0; i < exciteBlocks; ++i)
        excitedPeak = std::max(excitedPeak, h.run(512).peak);
    if (excitedPeak < 0.01)
        fail("decay: wet barely excited by root sine (peak " + std::to_string(excitedPeak) + ")");

    h.inputMode = 1; // silence: strings must ring out and die (ring = 2.5 s)
    double tailPeak = 0.0;
    const int tailBlocks = static_cast<int>(4.25 * 44100 / 512);
    for (int i = 0; i < tailBlocks; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("decay: non-finite in tail"); break; }
        if (i >= tailBlocks - static_cast<int>(0.25 * 44100 / 512))
            tailPeak = std::max(tailPeak, r.peak);
    }
    std::printf("  [decay] excited peak %.4f, final-0.25s peak %.6f\n", excitedPeak, tailPeak);
    if (tailPeak >= 2.0e-3)
        fail("decay: wet did not decay below 2e-3 within ring + tail");

    // DC step into the wet-only path must leave no DC plateau.
    h.configure(44100.0, 512);
    h.setWetProbe();
    h.inputMode = 2;
    for (int i = 0; i < exciteBlocks; ++i)
        h.run(512);
    double mean = 0.0;
    for (float v : h.lastBlockCh0)
        mean += v;
    mean /= static_cast<double>(std::max<size_t>(h.lastBlockCh0.size(), 1));
    std::printf("  [dc] wet-only last-block mean %.6f\n", mean);
    if (std::abs(mean) >= 1.0e-3)
        fail("dc: wet-only DC mean too large");
}

void testSilenceInvariant()
{
    std::printf("[test] silence invariant: fresh state + no input = exact silence\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();
    h.inputMode = 1;
    for (int i = 0; i < 20; ++i)
        h.run(512);
    double peak = 0.0;
    for (float v : h.lastBlockCh0)
        peak = std::max(peak, static_cast<double>(std::abs(v)));
    if (peak != 0.0)
        fail("silence: non-zero output from fresh state with no input");
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: extremes bounded, recovery alive\n");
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
            for (int i = 0; i < 16; ++i)
            {
                const auto r = h.run(256);
                if (!r.finite || r.peak > 2.0 + 1e-6)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite or over clamp");
                    break;
                }
            }
        }
    }

    for (float v : { 0.0f, 1.0f })
    {
        h.setAllDefaults();
        for (auto* p : h.params)
            p->setValueNotifyingHost(v);
        for (int i = 0; i < 40; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || r.peak > 2.0 + 1e-6)
            {
                fail(std::string("all-params-") + (v > 0.5f ? "max" : "min") + ": non-finite or over clamp");
                break;
            }
        }
    }

    if (!requireWetAlive(h, "sweep"))
        return;
}

void testHostile()
{
    std::printf("[test] hostile input: NaN/Inf, hot, zero-length, oversized\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, i % 97 == 0 ? std::nan("") : 1000.0f * static_cast<float>(std::sin(0.1 * i)));
            buf.setSample(1, i, i % 89 == 0 ? std::numeric_limits<float>::infinity()
                                             : -1000.0f * static_cast<float>(std::cos(0.1 * i)));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i)
        {
            const float a = buf.getSample(0, i), b = buf.getSample(1, i);
            if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a) > 2.0f || std::abs(b) > 2.0f)
            {
                fail("hostile: non-finite or over-clamp output leaked");
                break;
            }
        }
    }

    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi); // must not crash
    }

    h.inputMode = 0;
    const auto big = h.run(8192);
    if (!big.finite || big.peak > 2.0 + 1e-6)
        fail("hostile: oversized block non-finite or over clamp");

    requireWetAlive(h, "hostile");
}

void testBlockPartition()
{
    std::printf("[test] block partition invariance (settled params)\n");
    const auto renderWithBlock = [](int blockSize)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512);
        h.setWetProbe();
        h.configure(44100.0, 512); // re-prepare: smoothers snap to probe values
        h.inputMode = 0;
        h.sineFreqL = 440.0;
        h.sineFreqR = 660.0;
        return h.capture(44100, blockSize);
    };

    const auto a = renderWithBlock(512);
    const auto b = renderWithBlock(128);
    const auto c = renderWithBlock(1024);
    double maxDiff = 0.0;
    for (size_t i = 0; i < a.size() && i < b.size() && i < c.size(); ++i)
    {
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(a[i] - b[i])));
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(a[i] - c[i])));
    }
    std::printf("  [partition] max diff %.3e over %zu samples\n", maxDiff, a.size());
    if (maxDiff >= 1.0e-4)
        fail("partition: block-size renders differ by >= 1e-4 (-80 dBFS)");
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip: values + settled render\n");
    Host a;
    a.indexParams();
    a.configure(44100.0, 512);
    a.setAllDefaults();
    a.setNorm("pitch", 0.3f);
    a.setNorm("chord", 0.8f); // -> Harmonics (index 4 of 6)
    a.setNorm("ring", 0.2f);
    a.setNorm("mix", 0.75f);
    a.setNorm("input", 0.25f);
    a.configure(44100.0, 512); // snap smoothers/ratios to loaded values
    a.inputMode = 0;
    const auto renderA = a.capture(8192, 512);

    juce::MemoryBlock state;
    a.proc.getStateInformation(state);

    Host b;
    b.indexParams();
    b.configure(44100.0, 512);
    b.setAllDefaults();
    b.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    b.configure(44100.0, 512);
    b.inputMode = 0;

    for (const char* id : { "pitch", "chord", "ring", "mix", "input" })
    {
        if (std::abs(a.norm(id) - b.norm(id)) > 1.0e-6f)
            fail(std::string("state: param ") + id + " did not round-trip");
    }

    const auto renderB = b.capture(8192, 512);
    double maxDiff = 0.0;
    for (size_t i = 0; i < renderA.size() && i < renderB.size(); ++i)
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(renderA[i] - renderB[i])));
    std::printf("  [state] settled render max diff %.3e\n", maxDiff);
    if (maxDiff >= 1.0e-5)
        fail("state: settled render differs after round-trip");
}

void testFuzz(int iterations)
{
    std::printf("[test] fuzz: %d iterations\n", iterations);
    std::mt19937 rng { 0xC0FFEEu };
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, static_cast<int>(h.params.size()) - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> eventDist(0, 99);

    for (int it = 0; it < iterations; ++it)
    {
        for (int changes = 0; changes < 3; ++changes)
        {
            if (eventDist(rng) < 40)
            {
                auto* p = h.params[static_cast<size_t>(paramDist(rng))];
                float v = valDist(rng);
                const int b = eventDist(rng);
                if (b < 20) v = 0.0f;
                else if (b < 40) v = 1.0f;
                p->setValueNotifyingHost(v);
            }
        }

        const int event = eventDist(rng);
        if (event < 3)
        {
            juce::MemoryBlock state;
            h.proc.getStateInformation(state);
            h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        }
        else if (event < 6)
        {
            h.proc.reset();
        }
        else if (event < 10)
        {
            const double newRate = rates[eventDist(rng) % 6];
            const int newBlock = 64 << (eventDist(rng) % 4);
            const int channels = (eventDist(rng) & 1) != 0 ? 1 : 2;
            h.configure(newRate, newBlock, channels);
        }

        const auto r = h.run(blockDist(rng));
        if (!r.finite || r.peak > 2.0 + 1e-6)
        {
            fail("fuzz: non-finite or over clamp at iteration " + std::to_string(it));
            break;
        }
    }

    h.configure(44100.0, 512);
    h.inputMode = 0;
    requireWetAlive(h, "fuzz final");
}

void testRates()
{
    std::printf("[test] sample rates: wet alive at 48k and 96k\n");
    for (double rate : { 48000.0, 96000.0 })
    {
        Host h;
        h.indexParams();
        h.configure(rate, 512);
        h.inputMode = 0;
        h.sineFreqL = 110.0;
        h.sineFreqR = 110.0;
        h.setWetProbe();
        for (int i = 0; i < 60; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || r.peak > 2.0 + 1e-6)
            {
                fail("rates: non-finite or over clamp at " + std::to_string(rate));
                break;
            }
        }
        if (h.windowLevel() < 1.0e-4)
            fail("rates: wet silent at " + std::to_string(rate));
    }
}
} // namespace

int main(int argc, char** argv)
{
    if (std::getenv("ONLY_SMOKE"))
    {
        testSmoke();
        std::printf("ONLY_SMOKE done, failures=%d\n", failures);
        return failures != 0;
    }

    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Klangkasten headless harness, rounds=%d\n", rounds);

    testSmoke();
    testExactNeutral();
    testDecayAndDc();
    testSilenceInvariant();
    testParamSweep();
    testHostile();
    testBlockPartition();
    testStateRoundTrip();
    testRates();
    for (int r = 0; r < rounds; ++r)
        testFuzz(300);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
