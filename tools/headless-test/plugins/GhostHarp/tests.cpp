// Headless ASan+UBSan test suite for GhostHarp.
//
// Simulates a VST3 host: parameter automation, state save/load, bus layout
// changes, sample-rate/block-size churn, double precision, hostile input.
// GhostHarp-specific invariants: the parameter record (docs/parameter-rules.md
// s7, see plugins/GhostHarp/DESIGN.md), mix-0 bit-exact dry, tuned strings
// ringing after the excitation stops, block-partition invariance and
// reset-equals-fresh. Generic sweep/fuzz/lifecycle follows the StepGate and
// XenoKoi suites.

#include "PluginProcessor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct Host
{
    PluginProcessor proc;
    juce::MidiBuffer midi;
    double sr = 44100.0;
    int block = 512;
    double phL = 0.0, phR = 0.0;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        if (!proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, block);
        proc.prepareToPlay(sr, block);
    }

    void setNorm(const std::string& id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail("missing param: " + id); return; }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    float norm(const std::string& id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [id, p] : byId)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    // Wet probe: defaults with the harp fully in the signal path.
    void setWetProbe()
    {
        setDefaults();
        setNorm("mix", 1.0f);
        setNorm("level", 0.75f);
        setNorm("bright", 0.8f);
        proc.reset();
    }

    bool finiteBounded(const juce::AudioBuffer<float>& buf)
    {
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int n = 0; n < buf.getNumSamples(); ++n)
            {
                const float x = buf.getSample(c, n);
                if (!std::isfinite(x) || std::abs(x) > 2.0f)
                    return false;
            }
        return true;
    }

    bool finiteBounded(const juce::AudioBuffer<double>& buf)
    {
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int n = 0; n < buf.getNumSamples(); ++n)
            {
                const double x = buf.getSample(c, n);
                if (!std::isfinite(x) || std::abs(x) > 2.0)
                    return false;
            }
        return true;
    }

    double run(int n)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        juce::AudioBuffer<float> buf(std::max(outCh, 1), n);
        buf.clear();
        const double dtL = 440.0 / sr, dtR = 660.0 / sr;
        for (int i = 0; i < n; ++i)
        {
            phL += dtL; if (phL >= 1.0) phL -= 1.0;
            phR += dtR; if (phR >= 1.0) phR -= 1.0;
            if (outCh > 0) buf.setSample(0, i, static_cast<float>(0.5 * std::sin(kTwoPi * phL)));
            if (outCh > 1) buf.setSample(1, i, static_cast<float>(0.5 * std::sin(kTwoPi * phR)));
        }
        proc.processBlock(buf, midi);
        if (!finiteBounded(buf))
            return -1.0;
        double sum = 0.0;
        for (int c = 0; c < outCh; ++c)
            for (int i = 0; i < n; ++i)
            {
                const double x = buf.getSample(c, i);
                sum += x * x;
            }
        return outCh > 0 && n > 0 ? std::sqrt(sum / (outCh * n)) : 0.0;
    }

    // Render a fixed stereo pattern in blocks of blockSize; returns captured output.
    std::vector<std::array<float, 2>> renderPattern(const std::vector<std::array<float, 2>>& input, int blockSize)
    {
        std::vector<std::array<float, 2>> out(input.size(), { 0.0f, 0.0f });
        const int channels = proc.getChannelCountOfBus(false, 0);
        for (size_t start = 0; start < input.size(); start += (size_t) blockSize)
        {
            const int n = static_cast<int>(std::min((size_t) blockSize, input.size() - start));
            juce::AudioBuffer<float> buf(channels, n);
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < channels; ++c)
                    buf.setSample(c, i, input[start + (size_t) i][(size_t) c]);
            proc.processBlock(buf, midi);
            if (!finiteBounded(buf))
                fail("renderPattern: non-finite or over-limit output");
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < channels && c < 2; ++c)
                    out[start + (size_t) i][(size_t) c] = buf.getSample(c, i);
        }
        return out;
    }
};

double rmsRange(const std::vector<std::array<float, 2>>& data, double sr, double fromSec, double toSec)
{
    const size_t a = static_cast<size_t>(fromSec * sr);
    const size_t b = std::min(data.size(), static_cast<size_t>(toSec * sr));
    if (b <= a) return 0.0;
    double sum = 0.0;
    for (size_t i = a; i < b; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const double x = data[i][(size_t) c];
            sum += x * x;
        }
    return std::sqrt(sum / (2.0 * (double) (b - a)));
}

std::vector<std::array<float, 2>> toneBurst(double freq, double seconds, double tailSeconds, double sr)
{
    const size_t burst = static_cast<size_t>(seconds * sr);
    const size_t total = burst + static_cast<size_t>(tailSeconds * sr);
    std::vector<std::array<float, 2>> data(total, { 0.0f, 0.0f });
    for (size_t i = 0; i < burst; ++i)
    {
        const float s = static_cast<float>(0.8 * std::sin(kTwoPi * freq * (double) i / sr));
        data[i] = { s, s };
    }
    return data;
}

void testParameterRecord()
{
    std::printf("[test] parameter record: ranges, defaults, skew centre\n");
    Host h;
    const auto& params = h.proc.getParameters();
    if (params.size() != 8)
        fail("expected exactly 8 parameters, got " + std::to_string(params.size()));

    const auto floatParam = [&](const char* id) -> juce::AudioParameterFloat*
    {
        auto it = h.byId.find(id);
        if (it == h.byId.end()) { fail(std::string("missing ") + id); return nullptr; }
        return dynamic_cast<juce::AudioParameterFloat*>(it->second);
    };
    const auto choiceParam = [&](const char* id) -> juce::AudioParameterChoice*
    {
        auto it = h.byId.find(id);
        if (it == h.byId.end()) { fail(std::string("missing ") + id); return nullptr; }
        return dynamic_cast<juce::AudioParameterChoice*>(it->second);
    };

    if (auto* p = floatParam("decay"))
    {
        const auto& r = p->getNormalisableRange();
        if (r.start != 100.0f || r.end != 8000.0f || p->get() != 2000.0f)
            fail("decay record mismatch (range/default)");
        const double centre = r.convertFrom0to1(0.5f);
        std::printf("  [decay] convertFrom0to1(0.5)=%.1f ms\n", centre);
        if (std::abs(centre - 1500.0) > 5.0)
            fail("decay skew centre is not 1500 ms");
    }
    if (auto* p = floatParam("bright"))
    {
        const auto& r = p->getNormalisableRange();
        if (r.start != 0.0f || r.end != 100.0f || p->get() != 70.0f)
            fail("bright record mismatch");
    }
    if (auto* p = floatParam("spread"))
    {
        const auto& r = p->getNormalisableRange();
        if (r.start != 0.0f || r.end != 200.0f || p->get() != 100.0f)
            fail("spread record mismatch");
    }
    if (auto* p = floatParam("mix"))
    {
        const auto& r = p->getNormalisableRange();
        if (r.start != 0.0f || r.end != 100.0f || p->get() != 50.0f)
            fail("mix record mismatch");
    }
    if (auto* p = floatParam("level"))
    {
        const auto& r = p->getNormalisableRange();
        if (r.start != -24.0f || r.end != 24.0f || r.interval != 0.01f || p->get() != 0.0f)
            fail("level record mismatch");
    }
    if (auto* p = choiceParam("root"))
    {
        if (p->choices.size() != 12 || p->getIndex() != 0
            || p->getCurrentValueAsText() != juce::String("C"))
            fail("root record mismatch");
    }
    if (auto* p = choiceParam("scale"))
    {
        if (p->choices.size() != 5 || p->getIndex() != 2
            || p->getCurrentValueAsText() != juce::String("Pentatonic Major"))
            fail("scale record mismatch");
    }
    if (auto* p = choiceParam("register"))
    {
        if (p->choices.size() != 3 || p->getIndex() != 1
            || p->getCurrentValueAsText() != juce::String("Mid"))
            fail("register record mismatch");
    }
}

void testSmoke()
{
    std::printf("[test] smoke: defaults, float + double\n");
    Host h;
    h.configure(44100.0, 512);
    h.setDefaults();
    h.proc.reset();
    for (int i = 0; i < 100; ++i)
    {
        const double r = h.run(512);
        if (r < 0.0) { fail("smoke: non-finite/over-limit output"); break; }
        if (i == 99 && r < 1.0e-3) fail("smoke: output died");
    }

    h.setWetProbe();
    juce::AudioBuffer<double> buf(2, 512);
    bool ok = true;
    for (int i = 0; i < 100; ++i)
    {
        buf.clear();
        for (int n = 0; n < 512; ++n)
        {
            buf.setSample(0, n, 0.5 * std::sin(kTwoPi * 440.0 * (i * 512 + n) / 44100.0));
            buf.setSample(1, n, 0.5 * std::sin(kTwoPi * 660.0 * (i * 512 + n) / 44100.0));
        }
        h.proc.processBlock(buf, h.midi);
        if (!h.finiteBounded(buf)) { ok = false; break; }
    }
    if (!ok) fail("smoke(double): non-finite/over-limit output");
}

void testMixZeroExactDry()
{
    std::printf("[test] mix 0%% is bit-exact dry\n");
    Host h;
    h.configure(44100.0, 512);
    h.setDefaults();
    h.setNorm("mix", 0.0f);
    h.proc.reset();

    juce::AudioBuffer<float> buf(2, 512);
    std::mt19937 rng(1234u);
    std::uniform_real_distribution<float> dist(-0.9f, 0.9f);
    bool exact = true;
    for (int block = 0; block < 20; ++block)
    {
        std::vector<std::array<float, 2>> in(512);
        for (int i = 0; i < 512; ++i)
        {
            in[(size_t) i] = { dist(rng), dist(rng) };
            buf.setSample(0, i, in[(size_t) i][0]);
            buf.setSample(1, i, in[(size_t) i][1]);
        }
        h.proc.processBlock(buf, h.midi);
        for (int i = 0; i < 512; ++i)
            for (int c = 0; c < 2; ++c)
                if (buf.getSample(c, i) != in[(size_t) i][(size_t) c])
                    exact = false;
    }
    if (!exact) fail("mix=0 output is not bit-exact dry input");
}

void testTunedRing()
{
    std::printf("[test] tuned strings ring after excitation stops, and decay\n");
    Host h;
    h.configure(44100.0, 512);
    h.setWetProbe(); // mix 100%, defaults otherwise: Mid register, C root, pentatonic

    const double rootFreq = 130.8127826502993; // MIDI 48 (C3)
    const auto tuned = h.renderPattern(toneBurst(rootFreq, 0.3, 2.0, 44100.0), 512);
    const double tunedEarly = rmsRange(tuned, 44100.0, 0.35, 0.55);
    const double tunedLate = rmsRange(tuned, 44100.0, 1.8, 2.3);
    std::printf("  [ring] tuned early=%.5f late=%.5f\n", tunedEarly, tunedLate);
    if (tunedEarly < 0.01)
        fail("tuned burst did not leave ringing after the input stopped");
    if (tunedLate > 0.5 * tunedEarly)
        fail("ringing does not decay (late window too loud)");

    h.proc.reset();
    const auto detuned = h.renderPattern(toneBurst(61.7354126570155, 0.3, 2.0, 44100.0), 512);
    const double detunedEarly = rmsRange(detuned, 44100.0, 0.35, 0.55);
    std::printf("  [ring] detuned(1 octave below bank) early=%.5f\n", detunedEarly);
    if (tunedEarly < 1.5 * detunedEarly)
        fail("tuned burst does not ring clearly louder than a below-bank burst");
}

void testPartitionInvariance()
{
    std::printf("[test] block-partition invariance at constant parameters (B1)\n");
    Host h;
    h.configure(44100.0, 512);
    h.setDefaults();
    h.setNorm("mix", 0.7f);
    h.proc.reset();

    std::vector<std::array<float, 2>> input(44100);
    std::mt19937 rng(77u);
    std::uniform_real_distribution<float> dist(-0.3f, 0.3f);
    for (size_t i = 0; i < input.size(); ++i)
    {
        const double t = (double) i / 44100.0;
        const float noise = dist(rng);
        input[i] = { static_cast<float>(0.4 * std::sin(kTwoPi * 130.8127826502993 * t) + noise),
                     static_cast<float>(0.4 * std::sin(kTwoPi * 523.2511306011972 * t) + noise) };
    }

    const auto a = h.renderPattern(input, 512);
    h.proc.reset();
    const auto b = h.renderPattern(input, 37);
    double maxDiff = 0.0;
    for (size_t i = 0; i < input.size(); ++i)
        for (int c = 0; c < 2; ++c)
            maxDiff = std::max(maxDiff, (double) std::abs(a[i][(size_t) c] - b[i][(size_t) c]));
    std::printf("  [partition] max diff 512 vs 37 = %.3e\n", maxDiff);
    if (maxDiff > 1.0e-6)
        fail("render depends on host block partitioning");
}

void testResetEqualsFresh()
{
    std::printf("[test] reset equals fresh (prepare/reset audit bar)\n");
    Host h;
    h.configure(48000.0, 256);
    h.setWetProbe();

    std::vector<std::array<float, 2>> input(48000);
    for (size_t i = 0; i < input.size(); ++i)
    {
        const double t = (double) i / 48000.0;
        input[i] = { static_cast<float>(0.6 * std::sin(kTwoPi * 196.0 * t)),
                     static_cast<float>(0.6 * std::sin(kTwoPi * 329.6275569128699 * t)) };
    }

    const auto first = h.renderPattern(input, 256);
    // Dirty the state thoroughly, then reset: the render must repeat exactly.
    (void) h.renderPattern(toneBurst(440.0, 0.5, 0.5, 48000.0), 256);
    h.proc.reset();
    const auto second = h.renderPattern(input, 256);
    double maxDiff = 0.0;
    for (size_t i = 0; i < input.size(); ++i)
        for (int c = 0; c < 2; ++c)
            maxDiff = std::max(maxDiff, (double) std::abs(first[i][(size_t) c] - second[i][(size_t) c]));
    std::printf("  [reset] max diff fresh vs after-reset = %.3e\n", maxDiff);
    if (maxDiff > 1.0e-6)
        fail("reset() does not restore fresh state");
}

void testStateRoundTrip()
{
    std::printf("[test] state save/load round-trip\n");
    Host h;
    h.configure(44100.0, 512);
    h.setDefaults();
    h.setNorm("scale", 0.25f);   // Minor
    h.setNorm("decay", 0.3f);
    h.setNorm("bright", 0.9f);
    h.setNorm("spread", 0.2f);
    h.setNorm("mix", 0.8f);
    h.setNorm("level", 0.6f);
    h.proc.reset();

    const auto input = toneBurst(220.0, 0.5, 0.5, 44100.0);
    const auto before = h.renderPattern(input, 512);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setDefaults();
    h.proc.setStateInformation(state.getData(), (int) state.getSize());
    h.proc.reset();
    const auto after = h.renderPattern(input, 512);

    double maxDiff = 0.0;
    for (size_t i = 0; i < input.size(); ++i)
        for (int c = 0; c < 2; ++c)
            maxDiff = std::max(maxDiff, (double) std::abs(before[i][(size_t) c] - after[i][(size_t) c]));
    std::printf("  [state] max diff after round-trip = %.3e\n", maxDiff);
    if (maxDiff > 1.0e-6)
        fail("state round-trip changed the render");
}

void testHeadroomAndSafetyGuard()
{
    std::printf("[test] headroom and +/-2 safety guard\n");
    Host h;
    h.configure(44100.0, 16);
    h.setDefaults();
    h.setNorm("mix", 0.0f);
    h.proc.reset();

    const auto check = [&](auto sample, const char* precision)
    {
        using Sample = decltype(sample);
        juce::AudioBuffer<Sample> buffer(2, 4);
        for (int i = 0; i < 4; ++i)
        {
            buffer.setSample(0, i, static_cast<Sample>(1.5));
            buffer.setSample(1, i, static_cast<Sample>(-1.5));
        }
        h.proc.processBlock(buffer, h.midi);
        if (!(buffer.getSample(0, 0) > static_cast<Sample>(1.4)
              && buffer.getSample(0, 0) < static_cast<Sample>(2.0)
              && buffer.getSample(1, 0) < static_cast<Sample>(-1.4)
              && buffer.getSample(1, 0) > static_cast<Sample>(-2.0)))
            fail(std::string(precision) + ": signal below safety ceiling lost headroom");

        for (int i = 0; i < 4; ++i)
        {
            buffer.setSample(0, i, static_cast<Sample>(3.0));
            buffer.setSample(1, i, static_cast<Sample>(-3.0));
        }
        h.proc.processBlock(buffer, h.midi);
        if (buffer.getSample(0, 0) != static_cast<Sample>(2.0)
            || buffer.getSample(1, 0) != static_cast<Sample>(-2.0))
            fail(std::string(precision) + ": final +/-2 safety guard was not applied");
    };

    check(0.0f, "float");
    check(0.0, "double");
}

void testHostileInput()
{
    std::printf("[test] hostile input: NaN/Inf, hot, denormal, zero-length\n");
    Host h;
    h.configure(44100.0, 512);
    h.setWetProbe();

    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, i % 97 == 0 ? std::nanf("") : 0.3f * std::sin(0.1f * i));
            buf.setSample(1, i, i % 89 == 0 ? std::numeric_limits<float>::infinity()
                                            : 0.3f * std::cos(0.1f * i));
        }
        h.proc.processBlock(buf, h.midi);
        if (!h.finiteBounded(buf)) fail("hostile input: non-finite/over-limit output");
    }
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, 1000.0f * std::sin(0.11f * i));
            buf.setSample(1, i, -1000.0f * std::sin(0.13f * i));
        }
        h.proc.processBlock(buf, h.midi);
        if (!h.finiteBounded(buf)) fail("hot input: non-finite/over-limit output");
    }
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, (i & 1 ? 1.0e-40f : -1.0e-40f));
            buf.setSample(1, i, 1.0e-40f);
        }
        h.proc.processBlock(buf, h.midi);
        if (!h.finiteBounded(buf)) fail("denormal input: non-finite/over-limit output");
    }
    {
        juce::AudioBuffer<float> buf(2, 0);
        h.proc.processBlock(buf, h.midi);
    }

    h.setWetProbe();
    bool alive = false;
    for (int i = 0; i < 40; ++i)
    {
        const double r = h.run(512);
        if (r < 0.0) { fail("hostile input: died afterwards"); break; }
        alive = r > 1.0e-4;
    }
    if (!alive) fail("hostile input: wet probe dead afterwards");
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes\n");
    Host h;
    h.configure(44100.0, 256);

    for (auto* p : h.proc.getParameters())
    {
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const std::string id = idp ? idp->paramID.toStdString() : "?";
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setDefaults();
            p->setValueNotifyingHost(extreme);
            for (int i = 0; i < 16; ++i)
                if (h.run(256) < 0.0)
                {
                    fail("sweep " + id + ": non-finite/over-limit output");
                    break;
                }
        }
    }

    h.setDefaults();
    for (auto* p : h.proc.getParameters())
        p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
        if (h.run(512) < 0.0) { fail("all-params-max: non-finite/over-limit output"); break; }

    h.setDefaults();
    for (auto* p : h.proc.getParameters())
        p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
        if (h.run(512) < 0.0) { fail("all-params-min: non-finite/over-limit output"); break; }

    h.setWetProbe();
    bool alive = false;
    for (int i = 0; i < 40; ++i)
    {
        const double r = h.run(512);
        if (r < 0.0) { fail("sweep: died afterwards"); break; }
        alive = r > 1.0e-4;
    }
    if (!alive) fail("sweep: wet probe dead at end");
}

void testLongRunExtremes()
{
    std::printf("[test] long-run stability at extreme settings, multiple rates\n");
    for (double rate : { 44100.0, 48000.0, 192000.0 })
    {
        Host h;
        h.configure(rate, 512);
        h.setDefaults();
        h.setNorm("register", 0.0f);   // Low
        h.setNorm("scale", 1.0f);      // Chromatic
        h.setNorm("decay", 1.0f);      // 8 s
        h.setNorm("bright", 1.0f);
        h.setNorm("spread", 1.0f);     // 200 %
        h.setNorm("mix", 1.0f);
        h.setNorm("level", 1.0f);      // +24 dB
        h.proc.reset();

        bool ok = true;
        const int chunks = 12;
        for (int c = 0; c < chunks && ok; ++c)
        {
            const auto data = c % 2 == 0 ? toneBurst(110.0, 0.25, 0.25, rate)
                                         : toneBurst(440.0, 0.25, 0.25, rate);
            const auto out = h.renderPattern(data, 512);
            (void) out;
            ok = failures == 0;
        }
        if (!ok) fail("long-run extremes: instability");
        else note("long-run extremes ok");
    }
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset/state\n");
    Host h;
    h.setWetProbe();

    for (int round = 0; round < 24; ++round)
    {
        h.configure(44100.0 + 137.0 * (round % 5), 128 + 64 * (round % 7), round % 3 == 0 ? 1 : 2);
        for (int i = 0; i < 8; ++i)
            if (h.run(128) < 0.0) { fail("lifecycle: non-finite/over-limit"); break; }
        if (round % 3 == 0) h.proc.reset();
        if (round % 5 == 0) h.proc.releaseResources();
        if (round % 7 == 0)
        {
            juce::MemoryBlock state;
            h.proc.getStateInformation(state);
            h.proc.setStateInformation(state.getData(), (int) state.getSize());
        }
    }

    h.configure(44100.0, 512, 2);
    h.setWetProbe();
    bool alive = false;
    for (int i = 0; i < 40; ++i)
    {
        const double r = h.run(512);
        if (r < 0.0) { fail("lifecycle: died afterwards"); break; }
        alive = r > 1.0e-4;
    }
    if (!alive) fail("lifecycle: wet probe dead at end");
}

void testFuzz(int iterations, unsigned seed)
{
    std::printf("[test] fuzz: %d iterations\n", iterations);
    std::mt19937 rng(seed);
    Host h;
    h.configure(44100.0, 512);
    h.setWetProbe();

    const double rates[] = { 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    std::uniform_int_distribution<int> blockDist(1, 512);
    std::uniform_int_distribution<int> paramDist(0, (int) h.proc.getParameters().size() - 1);
    std::uniform_int_distribution<int> eventDist(0, 99);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);

    int eventCountdown = 300;
    for (int it = 0; it < iterations; ++it)
    {
        for (int j = 0; j < 3; ++j)
        {
            auto* p = h.proc.getParameters()[(size_t) paramDist(rng)];
            float v = valDist(rng);
            if (j == 0 && eventDist(rng) < 30) v = 0.0f;
            if (j == 1 && eventDist(rng) < 30) v = 1.0f;
            p->setValueNotifyingHost(v);
        }

        if (--eventCountdown <= 0)
        {
            eventCountdown = 200 + eventDist(rng) * 4;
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
                case 2: h.proc.releaseResources(); h.proc.prepareToPlay(h.sr, h.block); break;
                case 3: h.configure(rates[eventDist(rng) % 5], 64 << (eventDist(rng) % 4), 2); break;
                case 4: h.configure(h.sr, h.block, eventDist(rng) & 1 ? 1 : 2); break;
                default: break;
            }
        }

        if (h.run(blockDist(rng)) < 0.0)
        {
            fail("fuzz: non-finite/over-limit output at iteration " + std::to_string(it));
            break;
        }
    }

    h.configure(44100.0, 512, 2);
    h.setWetProbe();
    bool alive = false;
    for (int i = 0; i < 40; ++i)
    {
        const double r = h.run(512);
        if (r < 0.0) { fail("fuzz: died afterwards"); break; }
        alive = r > 1.0e-4;
    }
    if (!alive) fail("fuzz: wet probe dead at end");
}
} // namespace

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("GhostHarp headless harness, rounds=%d\n", rounds);

    testParameterRecord();
    testSmoke();
    testMixZeroExactDry();
    testTunedRing();
    testPartitionInvariance();
    testResetEqualsFresh();
    testStateRoundTrip();
    testHeadroomAndSafetyGuard();
    testHostileInput();
    testParamSweep();
    testLongRunExtremes();
    testLifecycle();
    for (int r = 0; r < rounds; ++r)
        testFuzz(3000, 4242u + (unsigned) r * 131u);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
