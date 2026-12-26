// Headless test harness for the YoinReverb plugin (processor level).
//
// Simulates a VST3 host: parameter automation, state save/load, bus layout
// changes, sample-rate/block-size churn, double precision, hostile input.
// Gates G1-G12 are fixed in plugins/YoinReverb/DESIGN.md S6. Engine-level
// gates (tables, shapers, allocator trap) live in dsp_tests.cpp next to
// this file; a few are repeated here through the processor so the shipped
// wrapper is covered too.
//
//   ./tools/headless-test/build.sh plugins/YoinReverb
//   tools/headless-test/build/harness 1

#include "PluginProcessor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <cstdio>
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

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

bool approx(double a, double b, double tol) { return std::abs(a - b) <= tol; }

struct Stats
{
    double peak = 0.0;
    double rms = 0.0;
    double mean = 0.0;
    bool finite = true;
};

// copyXmlToBinary is a protected static on AudioProcessor; expose it
// through a derived bridge (never instantiated) for crafting test blobs.
struct XmlBridge final : juce::AudioProcessor
{
    static void toBinary(const juce::XmlElement& xml, juce::MemoryBlock& dest)
    {
        copyXmlToBinary(xml, dest);
    }
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }

    juce::AudioParameterFloat* paramFloat(const char* id)
    {
        auto it = byId.find(id);
        if (it == byId.end())
            return nullptr;
        return dynamic_cast<juce::AudioParameterFloat*>(it->second);
    }

    void setNorm(const char* id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown param id ") + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    void setRaw(const char* id, float raw)
    {
        auto* p = paramFloat(id);
        if (p == nullptr)
        {
            fail(std::string("unknown float param id ") + id);
            return;
        }
        const auto range = p->getNormalisableRange();
        p->setValueNotifyingHost(range.convertTo0to1(juce::jlimit(range.start, range.end, raw)));
    }

    float rawValue(const char* id)
    {
        auto* p = paramFloat(id);
        return p != nullptr ? p->get() : 0.0f;
    }

    void setAllDefaults()
    {
        for (auto& entry : byId)
            entry.second->setValueNotifyingHost(entry.second->getDefaultValue());
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        return ok;
    }

    // Renders `input` (stereo rows) to `output` in chunks of `chunk` samples.
    // `automateAt` (absolute sample -> action) runs before the chunk that
    // starts at or after that sample.
    template <typename Sample>
    std::vector<std::array<double, 2>> render(const std::vector<std::array<double, 2>>& input, int chunk,
                                              const std::map<int, std::function<void(Host&)>>& automateAt = {})
    {
        std::vector<std::array<double, 2>> out(input.size(), { 0.0, 0.0 });
        size_t pos = 0;
        while (pos < input.size())
        {
            for (const auto& [at, action] : automateAt)
                if (static_cast<int>(pos) == at)
                    action(*this);

            const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(chunk), input.size() - pos));
            const int channels = proc.getTotalNumInputChannels();
            juce::AudioBuffer<Sample> buffer(channels, n);
            for (int i = 0; i < n; ++i)
            {
                const auto idx = pos + static_cast<size_t>(i);
                buffer.setSample(0, i, static_cast<Sample>(input[idx][0]));
                if (channels > 1)
                    buffer.setSample(1, i, static_cast<Sample>(input[idx][1]));
            }
            proc.processBlock(buffer, midi);
            for (int i = 0; i < n; ++i)
            {
                const auto idx = pos + static_cast<size_t>(i);
                const double l = static_cast<double>(buffer.getSample(0, i));
                const double r = channels > 1 ? static_cast<double>(buffer.getSample(1, i)) : l;
                out[idx] = { l, r };
            }
            pos += static_cast<size_t>(n);
        }
        return out;
    }

    std::vector<std::array<double, 2>> run(const std::vector<std::array<double, 2>>& input, int chunk = 512)
    {
        return render<float>(input, chunk);
    }
};

Stats statsOf(const std::vector<std::array<double, 2>>& v, size_t begin = 0, size_t end = 0)
{
    Stats s;
    if (end == 0)
        end = v.size();
    double sumSq = 0.0, sum = 0.0;
    size_t count = 0;
    for (size_t i = begin; i < end && i < v.size(); ++i)
        for (double x : v[i])
        {
            if (! std::isfinite(x))
                s.finite = false;
            s.peak = std::max(s.peak, std::abs(x));
            sumSq += x * x;
            sum += x;
            ++count;
        }
    if (count > 0)
    {
        s.rms = std::sqrt(sumSq / static_cast<double>(count));
        s.mean = sum / static_cast<double>(count);
    }
    return s;
}

double diffRms(const std::vector<std::array<double, 2>>& a, const std::vector<std::array<double, 2>>& b,
               size_t begin = 0)
{
    double sumSq = 0.0;
    size_t count = 0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = begin; i < n; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const double d = a[i][static_cast<size_t>(c)] - b[i][static_cast<size_t>(c)];
            sumSq += d * d;
            ++count;
        }
    return count > 0 ? std::sqrt(sumSq / static_cast<double>(count)) : 0.0;
}

void checkBounded(const Stats& s, const char* label)
{
    if (! s.finite)
        fail(std::string(label) + ": non-finite output");
    if (s.peak > 2.0)
        fail(std::string(label) + ": peak exceeds 2.0");
}

std::vector<std::array<double, 2>> noiseInput(int n, double rmsTarget, uint32_t seed)
{
    std::mt19937 localRng(seed);
    std::uniform_real_distribution<double> dist(-1.0, 1.0);
    std::vector<std::array<double, 2>> v(static_cast<size_t>(n));
    double sumSq = 0.0;
    for (auto& s : v)
    {
        s = { dist(localRng), dist(localRng) };
        sumSq += s[0] * s[0] + s[1] * s[1];
    }
    const double rms = std::sqrt(sumSq / (2.0 * static_cast<double>(n)));
    const double scale = rms > 0.0 ? rmsTarget / rms : 0.0;
    for (auto& s : v)
        for (double& x : s)
            x *= scale;
    return v;
}

std::vector<std::array<double, 2>> impulseInput(int n, double amp = 0.8)
{
    std::vector<std::array<double, 2>> v(static_cast<size_t>(n), { 0.0, 0.0 });
    if (n > 0)
        v[0] = { amp, amp };
    return v;
}

void setWorstCorner(Host& host, bool dryWetDefaults)
{
    host.setRaw("decay", 12.0f);
    host.setRaw("size", 50.0f);
    host.setRaw("card", 7.5f);
    host.setRaw("wash", 100.0f);
    host.setRaw("harmonics", 100.0f);
    host.setRaw("mod_depth", 100.0f);
    host.setRaw("mod_rate", 2.0f);
    host.setRaw("damp_high", 0.0f);
    host.setRaw("damp_mid", 0.0f);
    host.setRaw("damp_low", 0.0f);
    host.setRaw("predelay", 0.0f);
    if (! dryWetDefaults)
    {
        host.setRaw("dry", 0.0f);
        host.setRaw("wet", 100.0f);
    }
}

// ---- G9: parameter record ---------------------------------------------------
void testParameterRecord()
{
    std::printf("[test] parameter record vs DESIGN.md S3 (G9)\n");
    Host host;
    struct Expected
    {
        const char* id;
        const char* name;
        float start;
        float end;
        float interval;
        float def;         // raw default
        float centre;      // skew centre, 0 = linear (no check)
        const char* label;
    };
    const Expected expected[] = {
        { "predelay", "Pre-Delay", 0.0f, 250.0f, 0.1f, 20.0f, 25.0f, "ms" },
        { "early_level", "Early Level", 0.0f, 100.0f, 0.1f, 35.0f, 0.0f, "%" },
        { "edge_soft", "Edge-Soft", -100.0f, 100.0f, 0.1f, 0.0f, 0.0f, "%" },
        { "wash", "Wash", 0.0f, 100.0f, 0.1f, 60.0f, 0.0f, "%" },
        { "decay", "Decay", 0.2f, 12.0f, 0.01f, 2.8f, 2.8f, "" },
        { "size", "Size", 50.0f, 200.0f, 1.0f, 100.0f, 0.0f, "%" },
        { "damp_high", "Damping High", 0.0f, 100.0f, 0.1f, 45.0f, 0.0f, "%" },
        { "damp_mid", "Damping Mid", 0.0f, 100.0f, 0.1f, 25.0f, 0.0f, "%" },
        { "damp_low", "Damping Low", 0.0f, 100.0f, 0.1f, 20.0f, 0.0f, "%" },
        { "harmonics", "Harmonics", 0.0f, 100.0f, 0.1f, 15.0f, 0.0f, "%" },
        { "mod_depth", "Depth", 0.0f, 100.0f, 0.1f, 30.0f, 0.0f, "%" },
        { "mod_rate", "Rate", 0.05f, 2.0f, 0.01f, 0.18f, 0.20f, "Hz" },
        { "dry", "Dry", 0.0f, 100.0f, 0.1f, 100.0f, 0.0f, "%" },
        { "wet", "Wet", 0.0f, 100.0f, 0.1f, 70.0f, 0.0f, "%" },
        { "card", "Card", 0.0f, 11.0f, 0.01f, 0.0f, 0.0f, "" },
    };

    if (host.byId.size() != std::size(expected))
        fail("parameter count differs from record: " + std::to_string(host.byId.size()));

    for (const auto& e : expected)
    {
        auto* p = host.paramFloat(e.id);
        if (p == nullptr)
        {
            fail(std::string("missing param ") + e.id);
            continue;
        }
        if (p->getName(64) != juce::String(e.name))
            fail(std::string(e.id) + " name mismatch: " + p->getName(64).toStdString());
        const auto range = p->getNormalisableRange();
        if (! approx(range.start, e.start, 1e-6) || ! approx(range.end, e.end, 1e-6))
            fail(std::string(e.id) + " range mismatch");
        if (! approx(range.interval, e.interval, 1e-7))
            fail(std::string(e.id) + " interval mismatch");
        const double defRaw = range.convertFrom0to1(static_cast<const juce::AudioProcessorParameter*>(p)->getDefaultValue());
        if (! approx(defRaw, e.def, std::max(1e-4, static_cast<double>(e.interval) * 0.51)))
            fail(std::string(e.id) + " default mismatch: " + std::to_string(defRaw));
        if (e.centre != 0.0f)
        {
            const double centreRaw = range.convertFrom0to1(0.5f);
            if (! approx(centreRaw, e.centre, std::max(1e-4, static_cast<double>(e.interval) * 0.51)))
                fail(std::string(e.id) + " skew centre mismatch: " + std::to_string(centreRaw));
            if (! (e.centre > e.start && e.centre < e.end))
                fail(std::string(e.id) + " skew centre not interior");
        }
        if (p->getLabel() != juce::String(e.label))
            fail(std::string(e.id) + " label mismatch: " + p->getLabel().toStdString());
    }

    if (host.proc.getNumPrograms() != 1 || host.proc.getProgramName(0) != "Default")
        fail("program name/count mismatch");
    if (! host.proc.supportsDoublePrecisionProcessing())
        fail("double precision not supported");
    if (host.proc.getTailLengthSeconds() < 18.0)
        fail("tail length understates the analytic maximum");
}

// ---- G8 processor neutrals --------------------------------------------------
void testExactNeutrals()
{
    std::printf("[test] exact neutrals through the processor (G8)\n");
    Host host;
    host.setAllDefaults();
    host.setRaw("dry", 100.0f);
    host.setRaw("wet", 0.0f);
    if (! host.configure(44100.0, 512))
        fail("configure failed (dry neutral)");

    auto input = noiseInput(8192, 0.2, 0xABCDEFu);
    auto out = host.run(input);
    checkBounded(statsOf(out), "dry neutral render");
    for (size_t i = 0; i < input.size(); ++i)
    {
        if (static_cast<float>(out[i][0]) != static_cast<float>(input[i][0])
            || static_cast<float>(out[i][1]) != static_cast<float>(input[i][1]))
        {
            fail("Dry 100% / Wet 0% output is not bit-exact dry");
            break;
        }
    }
}

// ---- G1 endpoints + alive probe ---------------------------------------------
void testEndpointsAndAlive()
{
    std::printf("[test] endpoints, all-min/all-max, alive probe (G1/G12)\n");
    const char* ids[] = { "predelay", "early_level", "edge_soft", "wash", "decay", "size",
                          "damp_high", "damp_mid", "damp_low", "harmonics", "mod_depth",
                          "mod_rate", "dry", "wet", "card" };

    for (const char* id : ids)
    {
        for (float norm : { 0.0f, 1.0f })
        {
            Host host;
            host.setAllDefaults();
            host.setNorm(id, norm);
            host.configure(44100.0, 512);
            auto out = host.run(noiseInput(8192, 0.25, 0x1111u));
            checkBounded(statsOf(out), id);
        }
    }

    for (float norm : { 0.0f, 1.0f })
    {
        Host host;
        for (const char* id : ids)
            host.setNorm(id, norm);
        host.configure(44100.0, 512);
        auto out = host.run(noiseInput(16384, 0.25, 0x2222u));
        checkBounded(statsOf(out), norm == 0.0f ? "all-min render" : "all-max render");
    }

    // Alive probe at defaults: driven input must produce audible wet energy.
    {
        Host host;
        host.setAllDefaults();
        host.setRaw("dry", 0.0f);
        host.setRaw("wet", 100.0f);
        host.configure(44100.0, 512);
        auto out = host.run(noiseInput(44100, 0.25, 0x3333u));
        const auto s = statsOf(out, 22050);
        checkBounded(s, "alive probe");
        if (s.rms < 1e-3)
            fail("alive probe silent at defaults (wet rms=" + std::to_string(s.rms) + ")");
    }

    // Mono layout.
    {
        Host host;
        host.setAllDefaults();
        host.configure(44100.0, 512, 1);
        auto out = host.run(noiseInput(8192, 0.25, 0x4444u));
        checkBounded(statsOf(out), "mono render");
        if (statsOf(out, 4096).rms < 1e-4)
            fail("mono render silent");
    }

    // Double precision.
    {
        Host host;
        host.setAllDefaults();
        host.configure(48000.0, 512);
        auto out = host.render<double>(noiseInput(8192, 0.25, 0x5555u), 512);
        checkBounded(statsOf(out), "double render");
        if (statsOf(out).rms < 1e-4)
            fail("double render silent");
    }
}

// ---- G2/G3/G4 through the processor ------------------------------------------
void testWorstCorner()
{
    std::printf("[test] worst-corner decay, DC, sustained level (G2/G3/G4)\n");
    {
        Host host;
        host.setAllDefaults();
        setWorstCorner(host, false);
        host.configure(44100.0, 512);
        auto out = host.run(impulseInput(8 * 44100));
        const auto s0 = statsOf(out, 0, 44100);
        const auto sLate = statsOf(out, static_cast<size_t>(6 * 44100), static_cast<size_t>(7 * 44100));
        const auto sAll = statsOf(out);
        checkBounded(sAll, "worst-corner impulse");
        note("rms0-1=" + std::to_string(s0.rms) + " rms6-7=" + std::to_string(sLate.rms)
             + " dc=" + std::to_string(sAll.mean));
        if (s0.rms <= 0.0)
            fail("worst-corner impulse silent");
        if (sLate.rms >= s0.rms * 1e-2)
            fail("worst-corner tail not decayed by 6-7 s");
        if (std::abs(sAll.mean) >= 1e-3)
            fail("worst-corner DC mean too large");
    }
    {
        Host host;
        host.setAllDefaults();
        setWorstCorner(host, true);
        host.configure(44100.0, 512);
        auto out = host.run(noiseInput(5 * 44100, 0.251, 0x6666u));
        const auto s = statsOf(out, static_cast<size_t>(4 * 44100));
        checkBounded(s, "worst-corner sustained");
        note("sustained rms=" + std::to_string(s.rms));
        if (s.rms > 0.5)
            fail("sustained RMS exceeds 0.5 gate: " + std::to_string(s.rms));
    }
}

// ---- G5/G7 partition + reset --------------------------------------------------
void testPartitionAndReset()
{
    std::printf("[test] partition invariance and reset-equals-fresh (G5/G7)\n");
    const int sr = 44100;
    auto input = noiseInput(6 * sr, 0.25, 0x7777u);

    std::map<int, std::function<void(Host&)>> automate;
    const int sweepAt = 512 * 74; // aligned for 512 and 37 chunking
    automate[sweepAt] = [](Host& h) { h.setRaw("decay", 8.0f); };
    automate[sweepAt + 512 * 74] = [](Host& h) { h.setRaw("card", 8.0f); };

    Host hostA;
    hostA.setAllDefaults();
    hostA.configure(static_cast<double>(sr), 512);
    auto outA = hostA.render<float>(input, 512, automate);

    Host hostB;
    hostB.setAllDefaults();
    hostB.configure(static_cast<double>(sr), 512);
    auto outB = hostB.render<float>(input, 37, automate);

    const double diff = diffRms(outA, outB);
    note("partition diff rms = " + std::to_string(diff));
    if (diff > 1e-4)
        fail("partition invariance exceeded -80 dBFS");

    // Reset-equals-fresh: re-prepare the used instance and compare to fresh.
    Host used;
    used.setAllDefaults();
    used.configure(static_cast<double>(sr), 512);
    (void) used.run(noiseInput(sr, 0.25, 0x8888u));
    used.proc.prepareToPlay(static_cast<double>(sr), 512);
    auto afterReset = used.run(input);
    Host fresh;
    fresh.setAllDefaults();
    fresh.configure(static_cast<double>(sr), 512);
    auto freshOut = fresh.run(input);
    if (diffRms(afterReset, freshOut) > 1e-4)
        fail("reset render differs from fresh render");
}

// ---- G6 processor rate/block robustness ---------------------------------------
void testRatesAndBlocks()
{
    std::printf("[test] sample rates, zero-length and oversized blocks (G6)\n");
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        Host host;
        host.setAllDefaults();
        host.configure(sr, 512);
        const int n = static_cast<int>(sr * 2);
        auto out = host.run(impulseInput(n), 512);
        const auto s = statsOf(out);
        checkBounded(s, "rate impulse");
        if (s.rms <= 0.0)
            fail("rate render silent at sr=" + std::to_string(static_cast<int>(sr)));
    }

    Host host;
    host.setAllDefaults();
    host.configure(44100.0, 512);
    juce::AudioBuffer<float> empty(2, 0);
    host.proc.processBlock(empty, host.midi); // must not crash
    auto out = host.run(impulseInput(8192), 8192); // oversized vs prepared 512
    checkBounded(statsOf(out), "oversized block render");
    if (statsOf(out).rms <= 0.0)
        fail("oversized block render silent");
}

// ---- G10 state -----------------------------------------------------------------
void testState()
{
    std::printf("[test] state round-trip and corrupt state (G10)\n");
    Host host;
    host.setAllDefaults();
    host.setRaw("decay", 5.0f);
    host.setRaw("card", 10.0f);
    host.setRaw("wash", 80.0f);
    host.configure(44100.0, 512);
    auto input = noiseInput(44100, 0.25, 0x9999u);
    auto before = host.run(input);

    juce::MemoryBlock saved;
    host.proc.getStateInformation(saved);

    host.setRaw("decay", 0.5f);
    host.setRaw("card", 1.0f);
    host.setRaw("wash", 5.0f);
    (void) host.run(input);

    host.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    if (! approx(host.rawValue("decay"), 5.0, 0.01) || ! approx(host.rawValue("card"), 10.0, 0.01)
        || ! approx(host.rawValue("wash"), 80.0, 0.1))
        fail("state load did not restore saved values");

    // Load into a fresh instance: the mutated instance above still
    // carries its old tail in the delay lines, so a same-instance render
    // cannot null against the fresh `before` render by construction.
    Host restored;
    restored.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    restored.configure(44100.0, 512);
    auto after = restored.run(input);
    const double diff = diffRms(before, after);
    note("state round-trip diff rms = " + std::to_string(diff));
    if (diff > 1e-4)
        fail("state round-trip does not reproduce the saved render");

    // Wrong tag: ignored.
    {
        auto xml = std::make_unique<juce::XmlElement>("notyoinreverb");
        xml->setAttribute("decay", 9.0);
        juce::MemoryBlock blob;
        XmlBridge::toBinary(*xml, blob);
        const float beforeValue = host.rawValue("decay");
        host.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        if (host.rawValue("decay") != beforeValue)
            fail("wrong-tag state changed a parameter");
    }

    // Out-of-range values degrade to defaults.
    {
        auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
        xml->setAttribute("decay", 9999.0);
        xml->setAttribute("predelay", -50.0);
        juce::MemoryBlock blob;
        XmlBridge::toBinary(*xml, blob);
        host.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        if (! approx(host.rawValue("decay"), 2.8, 0.01))
            fail("out-of-range decay did not degrade to default");
        if (! approx(host.rawValue("predelay"), 20.0, 0.1))
            fail("out-of-range predelay did not degrade to default");
        auto out = host.run(noiseInput(4096, 0.25, 0xAAAAu));
        checkBounded(statsOf(out), "corrupt-state render");
    }
}

// ---- Fuzz -----------------------------------------------------------------------
void testFuzz(int rounds)
{
    std::printf("[test] automation fuzz (%d rounds)\n", rounds);
    const char* ids[] = { "predelay", "early_level", "edge_soft", "wash", "decay", "size",
                          "damp_high", "damp_mid", "damp_low", "harmonics", "mod_depth",
                          "mod_rate", "dry", "wet", "card" };
    std::uniform_real_distribution<float> normDist(0.0f, 1.0f);

    for (int round = 0; round < rounds; ++round)
    {
        Host host;
        for (const char* id : ids)
            host.setNorm(id, normDist(rng));
        host.configure(44100.0, 512);
        auto out = host.run(noiseInput(11025, 0.3, 0x1000u + static_cast<uint32_t>(round)));
        checkBounded(statsOf(out), "fuzz render");

        // Random mid-render automation jumps must stay bounded too.
        std::map<int, std::function<void(Host&)>> jumps;
        jumps[2048] = [&ids](Host& h)
        {
            for (const char* id : ids)
                h.setNorm(id, 1.0f);
        };
        jumps[4096] = [&ids](Host& h)
        {
            for (const char* id : ids)
                h.setNorm(id, 0.0f);
        };
        auto out2 = host.render<float>(noiseInput(8192, 0.3, 0x2000u + static_cast<uint32_t>(round)), 256, jumps);
        checkBounded(statsOf(out2), "fuzz jump render");

        host.setAllDefaults();
        host.proc.prepareToPlay(44100.0, 512);
        auto alive = host.run(impulseInput(8192));
        checkBounded(statsOf(alive), "fuzz recovery render");
        if (statsOf(alive).rms <= 0.0)
            fail("fuzz recovery silent");
    }
}

} // namespace

int main(int argc, char* argv[])
{
    const int fuzzRounds = argc > 1 ? std::max(0, std::atoi(argv[1])) : 1;

    testParameterRecord();
    testExactNeutrals();
    testEndpointsAndAlive();
    testWorstCorner();
    testPartitionAndReset();
    testRatesAndBlocks();
    testState();
    testFuzz(fuzzRounds);

    if (failures == 0)
        std::printf("PASS: YoinReverb processor suite\n");
    else
        std::printf("FAIL: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
