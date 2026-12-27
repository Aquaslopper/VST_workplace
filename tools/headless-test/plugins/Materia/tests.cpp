// Headless test harness for the Materia Chain plugin.
//
// Verifies the parameter record (DESIGN.md), neutral transparency,
// wet-path liveness, endpoint safety, the canonical Bolt feedback-loop
// decay gate, the Limit gauge lifecycle, state round-trip, block-size
// partition invariance, sample-rate/block robustness, hostile input,
// and a random automation fuzz. ASan/UBSan catch memory UB.

#include "PluginProcessor.h"

#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct BlockResult
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
    int samples = 0;
};

enum class Drive { Sine, Silence, Noise };

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int channels = 2;
    double phL = 0.0, phR = 0.0;
    juce::MidiBuffer midi;
    uint32_t noiseSeed = 0x1234567u;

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

    void setRaw(const char* id, double raw)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown param id ") + id); return; }
        auto* f = dynamic_cast<juce::AudioParameterFloat*>(it->second);
        if (f == nullptr) { fail(std::string("not a float param: ") + id); return; }
        f->setValueNotifyingHost(f->getNormalisableRange().convertTo0to1(static_cast<float>(raw)));
    }

    void setChoiceIdx(const char* id, int idx)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown param id ") + id); return; }
        auto* c = dynamic_cast<juce::AudioParameterChoice*>(it->second);
        if (c == nullptr) { fail(std::string("not a choice param: ") + id); return; }
        const int n = c->choices.size();
        c->setValueNotifyingHost(static_cast<float>(idx) / static_cast<float>(juce::jmax(1, n - 1)));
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

    // Default patch pushed harder: every equipped slot clearly audible.
    void setWetProbe()
    {
        setAllDefaults();
        setChoiceIdx("orb_1", 1);            // Fire
        setRaw("amt_1", 70.0); setRaw("lvl_1", 110.0);
        setChoiceIdx("orb_2", 2);            // Bolt
        setRaw("amt_2", 55.0); setRaw("time_2", 375.0); setRaw("lvl_2", 65.0);
        setChoiceIdx("orb_3", 3);            // Water
        setRaw("amt_3", 60.0); setRaw("lvl_3", 100.0);
        setNorm("link_a", 1.0f);
    }

    bool configure(double sampleRate, int block, int ch = 2)
    {
        sr = sampleRate;
        channels = ch;
        (void) block;
        auto layout = proc.getBusesLayout();
        const auto set = ch == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        // Materia has no sidechain bus: bus 1 does not exist in its layout.
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, juce::jmax(1, block));
        proc.prepareToPlay(sr, juce::jmax(1, block));
        phL = phR = 0.0;
        return ok;
    }

    float nextNoise()
    {
        noiseSeed ^= noiseSeed << 13;
        noiseSeed ^= noiseSeed >> 17;
        noiseSeed ^= noiseSeed << 5;
        return static_cast<float>(static_cast<int32_t>(noiseSeed)) / 2147483648.0f * kAmp;
    }

    BlockResult runT(int n, Drive drive)
    {
        juce::AudioBuffer<float> buf(channels, n);
        if (drive == Drive::Sine)
        {
            const double dtL = 440.0 / sr, dtR = 660.0 / sr;
            for (int i = 0; i < n; ++i)
            {
                phL += dtL; if (phL >= 1.0) phL -= 1.0;
                phR += dtR; if (phR >= 1.0) phR -= 1.0;
                buf.setSample(0, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * phL)));
                if (channels > 1)
                    buf.setSample(1, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * phR)));
            }
        }
        else if (drive == Drive::Noise)
        {
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < channels; ++c)
                    buf.setSample(c, i, nextNoise());
        }
        else
        {
            buf.clear();
        }

        proc.processBlock(buf, midi);

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        long double count = 0;
        for (int c = 0; c < channels; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (!std::isfinite(x)) { r.finite = false; continue; }
                sum += x * x;
                ++count;
                r.peak = std::max(r.peak, std::abs(x));
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
        return r;
    }

    BlockResult run(int n) { return runT(n, Drive::Sine); }
    BlockResult runSilence(int n) { return runT(n, Drive::Silence); }
    BlockResult runNoise(int n) { return runT(n, Drive::Noise); }

    void runFor(double seconds, Drive drive)
    {
        const int total = static_cast<int>(seconds * sr);
        for (int done = 0; done < total; done += 512)
            runT(juce::jmin(512, total - done), drive);
    }

    void reprepare()
    {
        // Snap smoothers to the *current* parameter values and zero all
        // DSP state, so a render starts from a fully defined condition.
        proc.prepareToPlay(sr, 512);
    }

    // Render sine from a fresh local phase, discarding the first
    // discardSec (state flush), returning channel-0 output after it.
    // chunkSize is the actual processBlock size (partition test).
    std::vector<float> renderCaptured(double totalSec, double discardSec, int chunkSize = 512)
    {
        std::vector<float> out;
        const int total = static_cast<int>(totalSec * sr);
        const int discard = static_cast<int>(discardSec * sr);
        double pL = 0.0, pR = 0.0;
        for (int done = 0; done < total; done += chunkSize)
        {
            const int n = juce::jmin(chunkSize, total - done);
            juce::AudioBuffer<float> buf(channels, n);
            for (int i = 0; i < n; ++i)
            {
                pL += 440.0 / sr; if (pL >= 1.0) pL -= 1.0;
                pR += 660.0 / sr; if (pR >= 1.0) pR -= 1.0;
                buf.setSample(0, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * pL)));
                if (channels > 1)
                    buf.setSample(1, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * pR)));
            }
            proc.processBlock(buf, midi);
            if (done + n > discard)
            {
                const auto* d = buf.getReadPointer(0);
                const int from = juce::jmax(0, discard - done);
                out.insert(out.end(), d + from, d + n);
            }
        }
        return out;
    }

    bool checkAlive(const char* tag)
    {
        const auto r = run(512);
        if (!r.finite) { fail(std::string(tag) + ": non-finite"); return false; }
        if (r.peak > 2.0) { fail(std::string(tag) + ": peak > 2.0 guard"); return false; }
        return true;
    }
};

double vecRms(const std::vector<float>& v)
{
    if (v.empty()) return 0.0;
    double s = 0.0;
    for (float x : v) s += static_cast<double>(x) * x;
    return std::sqrt(s / static_cast<double>(v.size()));
}

double vecPeak(const std::vector<float>& v)
{
    double p = 0.0;
    for (float x : v) p = std::max(p, std::abs(static_cast<double>(x)));
    return p;
}

bool vecFinite(const std::vector<float>& v)
{
    for (float x : v)
        if (!std::isfinite(x)) return false;
    return true;
}

void testParamRecord()
{
    std::printf("[test] parameter record\n");
    Host h;
    h.indexParams();

    if ((int) h.params.size() != 26)
        fail("expected 26 parameters, got " + std::to_string(h.params.size()));

    const char* ids[] { "orb_1", "amt_1", "time_1", "tone_1", "lvl_1",
                        "orb_2", "amt_2", "time_2", "tone_2", "lvl_2",
                        "orb_3", "amt_3", "time_3", "tone_3", "lvl_3",
                        "orb_4", "amt_4", "time_4", "tone_4", "lvl_4",
                        "link_a", "link_b", "hpf", "mix", "output", "limit_break" };
    for (const char* id : ids)
        if (!h.byId.count(id))
            fail(std::string("missing param ") + id);

    auto* orb2 = dynamic_cast<juce::AudioParameterChoice*>(h.byId["orb_2"]);
    if (orb2 != nullptr)
    {
        const auto& names = orb2->choices;
        const char* want[] { "Empty", "Fire", "Bolt", "Water", "Wind", "Ice", "Earth", "Holy" };
        if (names.size() != 8) fail("orb choice count != 8");
        for (int i = 0; i < 8 && i < names.size(); ++i)
            if (names[i] != want[i]) fail("orb choice order changed at " + std::to_string(i));
        if (orb2->getIndex() != 2) fail("orb_2 default is not Bolt");
    }
    else fail("orb_2 is not a choice");

    auto floatParam = [&](const char* id) {
        return dynamic_cast<juce::AudioParameterFloat*>(h.byId[id]);
    };

    struct Expect { const char* id; double start, end, def; };
    const Expect expects[] {
        { "amt_1", 0, 100, 35 }, { "time_1", 1, 1000, 375 }, { "tone_1", 200, 18000, 12000 },
        { "lvl_2", 0, 125, 35 }, { "time_2", 1, 1000, 800 }, { "hpf", 0, 100, 0 },
        { "mix", 0, 100, 100 }, { "output", -24, 24, 0 },
    };
    for (const auto& e : expects)
    {
        auto* f = floatParam(e.id);
        if (f == nullptr) { fail(std::string(e.id) + " not float"); continue; }
        const auto r = f->getNormalisableRange();
        if (std::abs(r.start - e.start) > 1e-6 || std::abs(r.end - e.end) > 1e-6)
            fail(std::string(e.id) + " range mismatch");
        if (std::abs(static_cast<double>(f->get()) - e.def) > 1e-4)
            fail(std::string(e.id) + " default mismatch: " + std::to_string(f->get()));
    }

    if (auto* f = floatParam("time_1"))
    {
        const double centre = f->getNormalisableRange().convertFrom0to1(0.5);
        if (std::abs(centre - 250.0) > 0.01)
            fail("time skew centre != 250 ms, got " + std::to_string(centre));
    }
    if (auto* f = floatParam("tone_1"))
    {
        const double centre = f->getNormalisableRange().convertFrom0to1(0.5);
        if (std::abs(centre - 4000.0) > 0.01)
            fail("tone skew centre != 4000 Hz, got " + std::to_string(centre));
    }
    if (auto* b = dynamic_cast<juce::AudioParameterBool*>(h.byId["link_a"]))
    {
        if (b->get()) fail("link_a default should be off");
    }
    else fail("link_a not bool");
    if (auto* b = dynamic_cast<juce::AudioParameterBool*>(h.byId["limit_break"]))
    {
        if (b->get()) fail("limit_break default should be off");
    }
    else fail("limit_break not bool");
}

void testTransparency()
{
    std::printf("[test] neutral transparency (bit-exact)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (const char* id : { "orb_1", "orb_2", "orb_3", "orb_4" })
        h.setChoiceIdx(id, 0);
    h.setNorm("limit_break", 1.0f); // gauge empty: must stay transparent

    // Compare against the exact samples fed in (same accumulated-phase
    // generation), not an analytic sine: phase accumulation differs
    // from a direct multiplication by ~1e-7 and is not plugin error.
    std::vector<float> input, out;
    {
        double pL = 0.0, pR = 0.0;
        for (int done = 0; done < 22050; done += 512)
        {
            const int n = juce::jmin(512, 22050 - done);
            juce::AudioBuffer<float> buf(2, n);
            for (int i = 0; i < n; ++i)
            {
                pL += 440.0 / 44100.0; if (pL >= 1.0) pL -= 1.0;
                pR += 660.0 / 44100.0; if (pR >= 1.0) pR -= 1.0;
                const float s = static_cast<float>(kAmp * std::sin(6.283185307179586 * pL));
                buf.setSample(0, i, s);
                buf.setSample(1, i, static_cast<float>(kAmp * std::sin(6.283185307179586 * pR)));
                input.push_back(s);
            }
            h.proc.processBlock(buf, h.midi);
            const auto* d = buf.getReadPointer(0);
            out.insert(out.end(), d, d + n);
        }
    }
    if (out.empty() || out.size() != input.size()) { fail("transparency: no output"); return; }

    double p = 0.0;
    for (size_t i = 0; i < out.size(); ++i)
        p = std::max(p, std::abs(static_cast<double>(out[i]) - static_cast<double>(input[i])));
    if (p != 0.0)
        fail("transparency: max diff " + std::to_string(p) + " != 0");
    else
        note("transparency: bit-exact");
}

void testDefaultAlive()
{
    std::printf("[test] default patch alive\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.runFor(1.0, Drive::Sine);
    const auto r = h.run(512);
    if (!r.finite || r.peak > 2.0) fail("default patch: non-finite or over guard");
    if (r.rms < 0.05) fail("default patch: wet output too quiet, rms=" + std::to_string(r.rms));
}

void testEndpoints()
{
    std::printf("[test] per-parameter endpoints\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    std::vector<std::string> ids;
    for (auto& kv : h.byId)
        ids.push_back(kv.first);

    for (const auto& id : ids)
    {
        h.setWetProbe();
        h.setNorm(id.c_str(), 0.0f);
        h.runFor(0.1, Drive::Noise);
        auto r = h.run(256);
        if (!r.finite || r.peak > 2.0)
            fail("endpoint min: " + id);

        h.setWetProbe();
        h.setNorm(id.c_str(), 1.0f);
        h.runFor(0.1, Drive::Noise);
        r = h.run(256);
        if (!r.finite || r.peak > 2.0)
            fail("endpoint max: " + id);
    }
}

void testAllMaxSafety()
{
    std::printf("[test] all-max safety + silence decay\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();
    h.setChoiceIdx("orb_1", 1); h.setRaw("amt_1", 100.0); h.setRaw("lvl_1", 125.0); h.setRaw("tone_1", 18000.0);
    h.setChoiceIdx("orb_2", 2); h.setRaw("amt_2", 100.0); h.setRaw("time_2", 1.0); h.setRaw("lvl_2", 125.0);
    h.setChoiceIdx("orb_3", 6); h.setRaw("amt_3", 100.0); h.setRaw("time_3", 1000.0); h.setRaw("lvl_3", 125.0);
    h.setChoiceIdx("orb_4", 5); h.setRaw("amt_4", 100.0); h.setRaw("time_4", 200.0); h.setRaw("lvl_4", 125.0);
    h.setNorm("link_a", 1.0f); h.setNorm("link_b", 1.0f);
    h.setRaw("output", 24.0);

    double peak = 0.0, rmsSum = 0.0;
    int blocks = 0;
    for (int i = 0; i < 88; ++i) // ~1 s of noise burst
    {
        const auto r = h.runNoise(512);
        if (!r.finite) { fail("all-max: non-finite during burst"); return; }
        peak = std::max(peak, r.peak);
        rmsSum += r.rms;
        ++blocks;
    }
    if (peak > 2.0) fail("all-max: peak over guard " + std::to_string(peak));
    const double burstRms = rmsSum / juce::jmax(1, blocks);
    if (burstRms > 1.4) fail("all-max: sustained plateau rms=" + std::to_string(burstRms));

    h.runFor(3.0, Drive::Silence);
    const auto tail = h.runSilence(512);
    if (!tail.finite || tail.peak > 2.0) fail("all-max: tail unhealthy");
    if (tail.rms > 0.02) fail("all-max: tail does not decay, rms=" + std::to_string(tail.rms));
}

void testDelayDecayGate()
{
    std::printf("[test] Bolt feedback loop decay gate\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (const char* id : { "orb_1", "orb_3", "orb_4" })
        h.setChoiceIdx(id, 0);
    h.setChoiceIdx("orb_2", 2);
    h.setRaw("amt_2", 100.0);     // feedback 85 %
    h.setRaw("time_2", 10.0);     // 10 ms loop
    h.setRaw("lvl_2", 100.0);
    h.setRaw("tone_2", 18000.0);

    h.runFor(0.5, Drive::Sine);
    const auto tailVec = [&] {
        std::vector<float> v;
        for (int i = 0; i < 4; ++i) // 1 s silence, keep last 0.1 s
        {
            const auto before = v.size();
            (void) before;
            juce::AudioBuffer<float> buf(2, 11025);
            buf.clear();
            h.proc.processBlock(buf, h.midi);
            const auto* d = buf.getReadPointer(0);
            v.insert(v.end(), d, d + 11025);
        }
        return v;
    }();
    const std::vector<float> last(tailVec.end() - 4410, tailVec.end());
    const double tailRms = vecRms(last);
    if (!vecFinite(tailVec) || vecPeak(tailVec) > 2.0) fail("delay gate: unhealthy tail");
    if (tailRms > 1.0e-3)
        fail("delay gate: tail not decayed after 0.9 s silence, rms=" + std::to_string(tailRms));
    else
        note("delay gate: tail rms " + std::to_string(tailRms));

    // 1 ms loop at max feedback with loud input: bounded, no plateau blow-up.
    h.setRaw("time_2", 1.0);
    h.runFor(1.0, Drive::Sine);
    const auto r = h.run(512);
    if (!r.finite || r.peak > 2.0 || r.rms > 1.2)
        fail("delay gate: 1 ms loop unhealthy (peak=" + std::to_string(r.peak)
             + " rms=" + std::to_string(r.rms) + ")");
}

void testLimitLifecycle()
{
    std::printf("[test] Limit gauge lifecycle\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();

    if (h.proc.getLimitMeter() > 0.01f) fail("limit: gauge not empty at start");
    if (h.proc.isLimitActive()) fail("limit: active at start");

    h.runFor(3.0, Drive::Sine);
    const float filled = h.proc.getLimitMeter();
    if (filled < 0.3f) fail("limit: gauge did not fill from loud input, meter=" + std::to_string(filled));

    h.setNorm("limit_break", 1.0f);
    h.runFor(0.25, Drive::Sine);
    if (!h.proc.isLimitActive()) fail("limit: not active after engaging with filled gauge");
    const float whileBreaking = h.proc.getLimitMeter();
    h.runFor(1.0, Drive::Sine);
    const float later = h.proc.getLimitMeter();
    if (!(later < whileBreaking))
        fail("limit: gauge did not drain while breaking (" + std::to_string(whileBreaking)
             + " -> " + std::to_string(later) + ")");

    // Passive leak: 60 s of silence empties the gauge and disengages.
    h.runFor(60.0, Drive::Silence);
    if (h.proc.getLimitMeter() > 0.05f)
        fail("limit: gauge did not leak to near-zero in silence, meter="
             + std::to_string(h.proc.getLimitMeter()));
    if (h.proc.isLimitActive()) fail("limit: still active with empty gauge");
    if (!h.checkAlive("limit: post-silence")) return;
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    h.setAllDefaults();
    h.setChoiceIdx("orb_3", 0);
    h.setChoiceIdx("orb_4", 0);
    h.setChoiceIdx("orb_1", 1);
    h.setChoiceIdx("orb_2", 2);
    h.setRaw("amt_1", 42.0);
    h.setRaw("time_2", 123.0);
    h.setRaw("amt_2", 47.0);
    h.setRaw("output", -3.5);
    h.setNorm("link_a", 1.0f);
    h.setRaw("mix", 80.0);

    std::map<std::string, float> saved;
    for (auto& kv : h.byId)
        saved[kv.first] = kv.second->getValue();

    // 2 s discard: the Bolt loop's feedback memory (123 ms repeats at
    // fb ~0.4) needs several repeats before pre-load history is gone.
    const auto ref = h.renderCaptured(2.5, 2.0);

    juce::MemoryBlock blob;
    h.proc.getStateInformation(blob);

    h.setAllDefaults();
    h.setChoiceIdx("orb_1", 0);
    h.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

    for (auto& kv : h.byId)
    {
        const float now = kv.second->getValue();
        if (std::abs(now - saved[kv.first]) > 1.0e-6f)
            fail("state: param " + kv.first + " mismatch " + std::to_string(now)
                 + " vs " + std::to_string(saved[kv.first]));
    }

    const auto again = h.renderCaptured(2.5, 2.0);
    if (again.size() != ref.size()) { fail("state: render length mismatch"); return; }
    double maxDiff = 0.0;
    for (size_t i = 0; i < ref.size(); ++i)
        maxDiff = std::max(maxDiff, std::abs(static_cast<double>(again[i] - ref[i])));
    if (maxDiff > 1.0e-5)
        fail("state: render mismatch after load, max diff " + std::to_string(maxDiff));
}

void testPartitionInvariance()
{
    std::printf("[test] block partition invariance (B1)\n");
    Host h;
    h.indexParams();

    // Identical initial conditions for both renders: set parameters,
    // then re-prepare so smoothers snap to them and state zeroes.
    // (Snapping at configure-time, before setting params, would give
    // the two renders different ramp trajectories - not a B1 failure.)
    h.configure(44100.0, 512);
    h.setWetProbe();
    h.reprepare();
    const auto a = h.renderCaptured(1.0, 0.1, 512);

    h.configure(44100.0, 64);
    h.setWetProbe();
    h.reprepare();
    const auto b = h.renderCaptured(1.0, 0.1, 64);

    if (a.size() != b.size()) { fail("partition: length mismatch"); return; }
    double maxDiff = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        maxDiff = std::max(maxDiff, std::abs(static_cast<double>(a[i] - b[i])));
    if (maxDiff > 1.0e-4)
        fail("partition: block 64 vs 512 max diff " + std::to_string(maxDiff));
    else
        note("partition: max diff " + std::to_string(maxDiff));
}

void testRatesAndBlocks()
{
    std::printf("[test] rates / blocks / layouts robustness (B2, B4)\n");
    Host h;
    h.indexParams();

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        h.configure(sr, 512);
        h.setWetProbe();
        h.runFor(0.25, Drive::Sine);
        const auto r = h.run(256);
        if (!r.finite || r.peak > 2.0)
            fail("rate " + std::to_string(sr) + ": unhealthy");
    }

    h.configure(44100.0, 512, 1); // mono
    h.setWetProbe();
    h.runFor(0.25, Drive::Sine);
    if (!h.checkAlive("mono")) return;

    h.configure(44100.0, 512);
    h.setWetProbe();
    for (int block : { 1, 63, 512, 8192 })
    {
        const auto r = h.run(block);
        if (!r.finite || r.peak > 2.0)
            fail("block size " + std::to_string(block) + ": unhealthy");
    }

    // Zero-length block must be a no-op, not a crash.
    juce::AudioBuffer<float> empty(2, 0);
    h.proc.processBlock(empty, h.midi);
    if (!h.checkAlive("after zero-length block")) return;
}

void testHostileInput()
{
    std::printf("[test] hostile input + foreign state\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    juce::AudioBuffer<float> buf(2, 512);
    const float nasties[] { 1.0e30f, -1.0e30f,
                            std::numeric_limits<float>::infinity(),
                            -std::numeric_limits<float>::infinity(),
                            std::numeric_limits<float>::quiet_NaN(),
                            0.5f, -0.5f, 0.0f };
    for (int i = 0; i < 512; ++i)
        for (int c = 0; c < 2; ++c)
            buf.setSample(c, i, nasties[(i + c) % 8]);

    h.proc.processBlock(buf, h.midi);
    bool ok = true;
    for (int c = 0; c < 2; ++c)
    {
        const auto* d = buf.getReadPointer(c);
        for (int i = 0; i < 512; ++i)
            if (!std::isfinite(d[i]) || std::abs(d[i]) > 2.0f)
                ok = false;
    }
    if (!ok) fail("hostile: non-finite or over-guard output");
    if (!h.checkAlive("hostile: recovery")) return;

    const char* garbage = "this is not xml state at all";
    h.proc.setStateInformation(garbage, static_cast<int>(std::strlen(garbage)));
    if (!h.checkAlive("hostile: foreign state")) return;
}

void testFuzz(unsigned seed, int iterations)
{
    std::printf("[test] fuzz seed=%u iterations=%d\n", seed, iterations);
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    std::mt19937 rng { seed };
    std::uniform_real_distribution<float> uni { 0.0f, 1.0f };

    for (int it = 0; it < iterations; ++it)
    {
        for (auto* p : h.params)
            p->setValueNotifyingHost(uni(rng));
        const auto r = (it % 3 == 0) ? h.runNoise(128) : h.run(128);
        if (!r.finite || r.peak > 2.0)
        {
            fail("fuzz: unhealthy at iteration " + std::to_string(it)
                 + " peak=" + std::to_string(r.peak));
            return;
        }
    }

    h.setWetProbe();
    h.runFor(0.25, Drive::Sine);
    const auto r = h.run(512);
    if (!r.finite || r.rms < 0.01)
        fail("fuzz: wet probe dead after fuzz, rms=" + std::to_string(r.rms));
}

} // namespace

int main(int argc, char** argv)
{
    // Pin FTZ/DAZ so baselines do not flip between runners (realtime doc).
    _mm_setcsr(_mm_getcsr() | 0x8040);
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Materia headless harness, rounds=%d\n", rounds);

    testParamRecord();
    testTransparency();
    testDefaultAlive();
    testEndpoints();
    testAllMaxSafety();
    testDelayDecayGate();
    testLimitLifecycle();
    testStateRoundTrip();
    testPartitionInvariance();
    testRatesAndBlocks();
    testHostileInput();
    for (int r = 0; r < rounds; ++r)
        testFuzz(1000u + static_cast<unsigned>(r) * 7u, 300);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
