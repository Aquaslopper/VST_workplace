// Headless test harness for the SYMPATHY plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, bus layout and
// sample-rate churn, double precision, hostile input. Adds DSP checks specific
// to the resonator bank:
//   - the strings ring at the chord's pitches (Goertzel test)
//   - a maxed-out resonator decays to silence after input stops (stability)
//   - every output sample stays within [-2, 2] and finite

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

namespace
{
std::mt19937 rng { 0x5EEDu };
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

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
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;
    double phase = 0.0;
    double noiseState = 0x1234567u;
    int chans = 2;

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
        for (auto* p : params) p->setValueNotifyingHost(p->getDefaultValue());
    }

    // Golden-ish probe: strings audible, wet path fully engaged.
    void setWetProbe()
    {
        setAllDefaults();
        setNorm("mix", 1.0f);
        setNorm("decay", 0.6f);
        setNorm("output", 0.7f);
    }

    bool configure(double sampleRate, int block, int mainChannels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = mainChannels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        chans = mainChannels;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        return ok;
    }

    double noise()
    {
        // xorshift, deterministic
        noiseState = std::fmod(noiseState * 1103515245.0 + 12345.0, 2147483648.0);
        return noiseState / 2147483648.0 * 2.0 - 1.0;
    }

    template <typename T>
    BlockResult runT(int n, double amp, bool signal, std::vector<double>* capture = nullptr)
    {
        juce::AudioBuffer<T> buf(chans, n);
        buf.clear();
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < chans; ++c)
            {
                const double x = signal ? amp * noise() : 0.0;
                buf.setSample(c, i, static_cast<T>(x));
            }
        }
        proc.processBlock(buf, midi);

        BlockResult r;
        double sum = 0.0;
        for (int c = 0; c < chans; ++c)
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(buf.getSample(c, i));
                if (!std::isfinite(x)) { r.finite = false; continue; }
                sum += x * x;
                r.peak = std::max(r.peak, std::fabs(x));
                if (c == 0 && capture) capture->push_back(x);
            }
        r.rms = std::sqrt(sum / (double) (chans * n));
        return r;
    }

    BlockResult run(int n, double amp = 0.3, bool signal = true, std::vector<double>* cap = nullptr)
    {
        return runT<float>(n, amp, signal, cap);
    }
    BlockResult runDouble(int n, double amp = 0.3, bool signal = true)
    {
        return runT<double>(n, amp, signal);
    }
};

// Goertzel magnitude of a signal at one frequency.
double goertzel(const std::vector<double>& x, double freq, double sr)
{
    const double w = 2.0 * juce::MathConstants<double>::pi * freq / sr;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (double v : x)
    {
        const double s = v + coeff * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - coeff * s1 * s2)) / (double) x.size();
}

void testSmoke()
{
    std::printf("[test] smoke: defaults, float + double\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    double worst = 1.0;
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("smoke: non-finite output"); return; }
        if (r.peak > 2.0) fail("smoke: output above +-2.0");
    }
    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        worst = std::min(worst, r.rms);
        if (!r.finite) { fail("smoke(double): non-finite"); return; }
        if (r.peak > 2.0) fail("smoke(double): output above +-2.0");
    }
    if (worst < 1.0e-4) fail("smoke(double): wet probe silent");
}

// The strings should ring at the chord pitches: Octaves chord at root 110 Hz
// gives strings at 110/220/330/440 Hz. Tones on those should dominate a
// non-chord tone (165 Hz) once the input stops.
void testPitch()
{
    std::printf("[test] pitch: strings ring at chord tones\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    // root = log(110/40)/log(22) -> 110 Hz
    const float rootNorm = static_cast<float>(std::log(110.0 / 40.0) / std::log(22.0));
    h.setNorm("root", rootNorm);
    h.setNorm("chord", 0.0f);          // Octaves
    h.setNorm("spread", 0.0f);
    h.setNorm("decay", 0.9f);
    h.setNorm("damp", 1.0f);           // brightest damping
    h.setNorm("mix", 1.0f);
    h.setNorm("output", 0.75f);
    h.setNorm("drive", 0.5f);

    // excite with noise, then listen to the tail
    for (int i = 0; i < 40; ++i) h.run(512, 0.3, true);
    std::vector<double> tail;
    for (int i = 0; i < 80; ++i) h.run(512, 0.0, false, &tail);   // ~0.93 s of ringing
    if (tail.size() < 8192) { fail("pitch: capture too short"); return; }
    const double sr = h.sr;
    const double on = goertzel(tail, 110.0, sr) + goertzel(tail, 220.0, sr)
                    + goertzel(tail, 330.0, sr) + goertzel(tail, 440.0, sr);
    const double off = goertzel(tail, 165.0, sr) + goertzel(tail, 280.0, sr)
                     + goertzel(tail, 385.0, sr);
    std::printf("  [pitch] chord-tone energy %.4e, off-chord %.4e (ratio %.1f)\n",
                on, off, off > 0 ? on / off : 0.0);
    if (!(on > 5.0 * off)) fail("pitch: strings are not ringing at the chord pitches");
}

// Maxed-out resonance with damping open must still be bounded, and must die
// away once input stops (no runaway, no hard latch).
void testStabilityMaxDecay()
{
    std::printf("[test] stability: max decay, loud input, then silence\n");
    Host h;
    h.indexParams();
    h.configure(48000.0, 256);
    h.setAllDefaults();
    h.setNorm("decay", 1.0f);
    h.setNorm("damp", 1.0f);
    h.setNorm("mix", 1.0f);
    h.setNorm("drive", 1.0f);   // +12 dB into the strings
    h.setNorm("output", 1.0f);
    h.setNorm("spread", 1.0f);
    h.setNorm("root", 0.0f);    // 40 Hz, the longest delay lines
    h.setNorm("chord", 4.0f);
    for (int i = 0; i < 200; ++i)
    {
        const auto r = h.run(256, 2.0, true);
        if (!r.finite) { fail("stability: non-finite under loud input"); return; }
        if (r.peak > 2.0) { fail("stability: peak above 2.0"); return; }
    }
    // stop input: tail must decay (loop gain < 1 and the soft clip bound it)
    double lastRms = 1.0;
    for (int i = 0; i < 800; ++i)
    {
        const auto r = h.run(256, 0.0, false);
        if (!r.finite || r.peak > 2.0) { fail("stability: bad tail sample"); return; }
        lastRms = r.rms;
    }
    std::printf("  [stability] rms after 4.3 s silence: %.3e\n", lastRms);
    if (lastRms > 1.0e-3) fail("stability: loop did not decay after input stopped");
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
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            p->setValueNotifyingHost(extreme);
            for (int i = 0; i < 20; ++i)
            {
                const auto r = h.run(256);
                if (!r.finite) { fail("sweep #" + std::to_string(pi) + " non-finite"); break; }
                if (r.peak > 2.0) { fail("sweep #" + std::to_string(pi) + " peak>2"); break; }
            }
        }
    }
    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512, 1.0);
        if (!r.finite || r.peak > 2.0) { fail("all-params-max: bad output"); break; }
    }
    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512, 1.0);
        if (!r.finite || r.peak > 2.0) { fail("all-params-min: bad output"); break; }
    }
}

void testStateRoundTrip()
{
    std::printf("[test] state save/load round trip\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("chord", 0.75f);
    h.setNorm("root", 0.33f);
    h.setNorm("decay", 0.42f);
    h.setNorm("damp", 0.9f);
    h.setNorm("spread", 0.55f);
    h.setNorm("mix", 0.8f);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), (int) state.getSize());
    const float chordAfter = h.byId["chord"]->getValue();
    const float rootAfter = h.byId["root"]->getValue();
    const float decayAfter = h.byId["decay"]->getValue();
    if (std::fabs(chordAfter - 0.75f) > 1e-3f || std::fabs(rootAfter - 0.33f) > 1e-3f
        || std::fabs(decayAfter - 0.42f) > 1e-3f)
        fail("state: values did not restore");

    // garbage state must be ignored, not crash
    const char junk[] = "not xml at all \x01\x02";
    h.proc.setStateInformation(junk, (int) sizeof(junk));
    h.proc.setStateInformation(nullptr, 0);
    for (int i = 0; i < 5; ++i)
        if (!h.run(512).finite) { fail("state: non-finite after junk state"); break; }
}

void testFuzz(unsigned seed, int iterations)
{
    std::printf("[test] fuzz seed %u: %d iterations\n", seed, iterations);
    rng.seed(seed);
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, (int) h.params.size() - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> kDist(1, 5);
    std::uniform_int_distribution<int> eventDist(0, 99);
    int eventCountdown = 300;

    for (int it = 0; it < iterations; ++it)
    {
        const int n = blockDist(rng);
        const int k = kDist(rng);
        for (int j = 0; j < k; ++j)
        {
            auto* p = h.params[(size_t) paramDist(rng)];
            float v = valDist(rng);
            const int b = eventDist(rng);
            if (b < 15) v = 0.0f;
            else if (b < 30) v = 1.0f;
            p->setValueNotifyingHost(v);
        }
        if (--eventCountdown <= 0)
        {
            eventCountdown = 150 + eventDist(rng) * 6;
            switch (eventDist(rng) % 5)
            {
                case 0:
                {
                    juce::MemoryBlock state;
                    h.proc.getStateInformation(state);
                    h.proc.setStateInformation(state.getData(), (int) state.getSize());
                    break;
                }
                case 1: h.proc.reset(); break;
                case 2:
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    break;
                case 3:
                    h.configure(rates[eventDist(rng) % 6], 64 << (eventDist(rng) % 4), 2);
                    break;
                case 4:
                    h.configure(h.sr, h.maxBlock, 1);   // mono layout
                    break;
                default: break;
            }
        }
        const double amp = (eventDist(rng) < 10) ? 4.0 : 0.5;   // occasionally hostile input
        const auto r = h.run(n, amp, true);
        if (!r.finite) { fail("fuzz: non-finite output at it " + std::to_string(it)); break; }
        if (r.peak > 2.0) { fail("fuzz: peak above 2.0 at it " + std::to_string(it)); break; }
    }
    h.setWetProbe();
    for (int i = 0; i < 20; ++i)
        if (!h.run(512).finite) { fail("fuzz final: non-finite"); break; }
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset with audio\n");
    Host h;
    h.indexParams();
    h.setWetProbe();
    for (int round = 0; round < 30; ++round)
    {
        h.configure(44100.0, 128 + 64 * (round % 7));
        for (int i = 0; i < 8; ++i)
            if (!h.run(128).finite) { fail("lifecycle: non-finite"); return; }
    }
}

void testDenormalTail()
{
    std::printf("[test] denormal/silence tail stays exact zero\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();
    for (int i = 0; i < 20; ++i) h.run(512, 0.3, true);
    for (int i = 0; i < 400; ++i)
    {
        const auto r = h.run(512, 0.0, false);
        if (!r.finite) { fail("denormal tail: non-finite"); return; }
    }
    // Dead silence in should eventually be dead silence out (no limit cycle).
    const auto r = h.run(512, 0.0, false);
    if (r.peak > 1.0e-6) fail("denormal tail: residual " + std::to_string(r.peak));
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Sympathy headless harness, rounds=%d\n", rounds);

    testSmoke();
    testPitch();
    testStabilityMaxDecay();
    testParamSweep();
    testStateRoundTrip();
    testLifecycle();
    testDenormalTail();
    for (int r = 0; r < rounds; ++r)
        testFuzz(1000u + (unsigned) r * 7u, 3000);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
