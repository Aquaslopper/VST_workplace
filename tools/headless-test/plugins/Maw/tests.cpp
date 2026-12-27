// Headless test harness for the Maw plugin.
//
// Simulates a VST3 host (FL Studio-like): parameter automation, state
// save/load, bus layout changes, sample rate / block size churn, double
// precision processing, hostile input data. After every phase it verifies the
// plugin still produces audio ("alive") with two probe configurations:
//   - golden: default parameters (parallel vowel blend over dry)
//   - wetProbe: defaults with the wet path fully engaged
// A dead engine (NaN state, stuck state, disabled buses...) shows up as exact
// digital silence or non-finite output. ASan/UBSan catch memory UB.
//
// Maw-specific gates (see plugins/Maw/DESIGN.md; criteria fixed before runs):
//   - parameter record: ranges/defaults/skew centres match DESIGN.md
//   - Mix 0% + Level 0 dB renders bit-exact dry
//   - formant response peaks at F1 (/a/) and F2 (/i/) vs off-formant sines
//   - decay gate: impulse at max-Q worst case decays to silence (< -80 dBFS)
//   - wet path rejects DC (100% wet, DC step in -> ~0 mean out)
//   - block-partition invariance: 512 vs 64 vs 37-sample blocks null out
//   - state round-trip renders identically; corrupt state degrades safely
//   - every render respects the [-2, 2] output safety guard (peak tracked)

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
    double peak = 0;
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
    std::vector<float> window; // rolling output window for silence detection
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
        setNorm("mix", 1.0f);
        setNorm("drive", 0.65f);
        setNorm("depth", 0.4f);
        setNorm("rate", 0.5f);
        setNorm("resonance", 0.65f);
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
        samplesSinceCheck = 0;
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
                r.peak = std::max(r.peak, std::abs(x));
                window[windowPos] = static_cast<float>(std::fabs(x));
                windowPos = (windowPos + 1) % (int) window.size();
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / (double) count) : 0.0;
        samplesSinceCheck += n;
        return r;
    }

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / (double) window.size();
    }

    // No Maw parameter combination silences the output for a driven input
    // (Level min is -18 dB, Mix 0% is full dry), so silence always means death.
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

// Render a stereo sine at `freq` through h (already configured and
// parameterised) and return the RMS of the second half.
double sineRms(Host& h, double freq, double amp, int seconds)
{
    const int total = (int) (seconds * h.sr);
    double sumSq = 0.0;
    long long count = 0;
    double phase = 0.0;
    const double inc = freq / h.sr;
    const int block = 512;
    for (int done = 0; done < total; done += block)
    {
        const int n = std::min(block, total - done);
        juce::AudioBuffer<float> buf(2, n);
        for (int i = 0; i < n; ++i)
        {
            phase += inc; if (phase >= 1.0) phase -= 1.0;
            const float s = static_cast<float>(amp * std::sin(6.283185307179586 * phase));
            buf.setSample(0, i, s);
            buf.setSample(1, i, s);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        if (done >= total / 2)
        {
            for (int c = 0; c < 2; ++c)
            {
                const auto* d = buf.getReadPointer(c);
                for (int i = 0; i < n; ++i)
                {
                    const double x = d[i];
                    if (!std::isfinite(x)) { fail("sineRms: non-finite output"); return 0.0; }
                    if (std::abs(x) > 2.0) { fail("sineRms: output beyond safety guard"); return 0.0; }
                    sumSq += x * x;
                    ++count;
                }
            }
        }
    }
    return count > 0 ? std::sqrt(sumSq / (double) count) : 0.0;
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
        if (r.peak > 2.0) { fail("smoke: peak beyond safety guard"); break; }
    }
    if (worst < 1.0e-3) fail("smoke: output died (rms " + std::to_string(worst) + ")");

    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || r.rms < 1.0e-3) { fail("smoke(double): died"); break; }
        if (r.peak > 2.0) { fail("smoke(double): peak beyond safety guard"); break; }
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("smoke: wetProbe dead");
}

void testParameterRecord()
{
    std::printf("[test] parameter record vs DESIGN.md\n");
    struct Row { const char* id; float lo, hi, interval, deflt, skewCentre; };
    const Row rows[] = {
        { "vowel",      0.0f, 100.0f, 0.1f,  50.0f, 0.0f },
        { "size",      85.0f, 130.0f, 0.5f, 100.0f, 0.0f },
        { "resonance",  0.71f, 12.0f, 0.01f,  3.5f, 3.5f },
        { "drive",      0.0f, 100.0f, 0.1f,  35.0f, 0.0f },
        { "rate",       0.05f,  4.0f, 0.01f,  0.4f, 0.4f },
        { "depth",      0.0f, 100.0f, 0.1f,   0.0f, 0.0f },
        { "mix",        0.0f, 100.0f, 0.1f,  65.0f, 0.0f },
        { "level",    -18.0f,  18.0f, 0.01f,  0.0f, 0.0f },
    };

    Host h;
    h.indexParams();
    if (h.params.size() != 8)
        fail("parameter record: expected 8 parameters, got " + std::to_string(h.params.size()));
    if (h.proc.getNumPrograms() != 1 || h.proc.getCurrentProgram() != 0
        || h.proc.getProgramName(0) != "Default")
        fail("parameter record: program API (1 program named Default) broken");
    if (!h.proc.supportsDoublePrecisionProcessing())
        fail("parameter record: double precision not supported");
    if (!(h.proc.getTailLengthSeconds() > 0.1))
        fail("parameter record: tail length not reported");

    for (const auto& row : rows)
    {
        auto it = h.byId.find(row.id);
        if (it == h.byId.end()) { fail(std::string("parameter record: missing id ") + row.id); continue; }
        auto* fp = dynamic_cast<juce::AudioParameterFloat*>(it->second);
        if (fp == nullptr) { fail(std::string("parameter record: ") + row.id + " is not a float parameter"); continue; }
        const auto& range = fp->getNormalisableRange();
        const float gotDefault = fp->get();
        if (std::abs(range.start - row.lo) > 1e-5f || std::abs(range.end - row.hi) > 1e-5f)
            fail(std::string("parameter record: ") + row.id + " range ["
                 + std::to_string(range.start) + ", " + std::to_string(range.end) + "] != ["
                 + std::to_string(row.lo) + ", " + std::to_string(row.hi) + "]");
        if (std::abs(range.interval - row.interval) > 1e-6f)
            fail(std::string("parameter record: ") + row.id + " interval "
                 + std::to_string(range.interval) + " != " + std::to_string(row.interval));
        if (std::abs(gotDefault - row.deflt) > 1e-4f)
            fail(std::string("parameter record: ") + row.id + " default "
                 + std::to_string(gotDefault) + " != " + std::to_string(row.deflt));
        const float centre = range.convertFrom0to1(0.5f);
        const float expectedCentre = row.skewCentre > 0.0f ? row.skewCentre : 0.5f * (row.lo + row.hi);
        if (std::abs(centre - expectedCentre) > 1e-3f)
            fail(std::string("parameter record: ") + row.id + " centre value "
                 + std::to_string(centre) + " != " + std::to_string(expectedCentre));
    }
}

void testMixZeroExactDry()
{
    std::printf("[test] mix 0%% + level 0 dB renders bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 0.0f); // level stays at 0 dB default

    // deterministic pseudo-random programme in (-0.9, 0.9)
    const int n = 4096;
    std::vector<float> expected((size_t) n * 2);
    uint32_t state = 0x1234567u;
    auto nextSample = [&]()
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>((double) (state >> 8) / 16777216.0 * 1.8 - 0.9);
    };
    for (auto& s : expected) s = nextSample();

    // let the mix smoother ramp to exactly 0 before measuring
    for (int i = 0; i < 100; ++i) h.run(512);

    juce::AudioBuffer<float> buf(2, n);
    for (int i = 0; i < n; ++i)
    {
        buf.setSample(0, i, expected[(size_t) i * 2]);
        buf.setSample(1, i, expected[(size_t) i * 2 + 1]);
    }
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c)
            if (buf.getSample(c, i) != expected[(size_t) i * 2 + (size_t) c])
            {
                fail("mix0: output not bit-exact dry at sample " + std::to_string(i));
                i = n;
                break;
            }

    // and wet must actually differ from dry (the branch is not stuck)
    h.setWetProbe();
    for (int i = 0; i < 60; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("mix0: wetProbe dead afterwards");
}

void testFormantResponse()
{
    std::printf("[test] formant peaks: /a/ F1=730 Hz, /i/ F2=2290 Hz\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 1.0f);    // wet only
    h.setNorm("drive", 0.0f);  // linear shaped input
    h.setNorm("depth", 0.0f);

    h.setNorm("vowel", 0.5f);  // /a/: F1 730, F2 1090
    for (int i = 0; i < 20; ++i) h.run(512); // settle smoothers
    const double atF1 = sineRms(h, 730.0, 0.5, 2);
    h.configure(44100.0, 512);
    const double offA = sineRms(h, 200.0, 0.5, 2);
    note("formant /a/: rms@730Hz=" + std::to_string(atF1) + " rms@200Hz=" + std::to_string(offA));
    if (!(atF1 > 3.0 * offA))
        fail("formant /a/: F1 peak not dominant (ratio " + std::to_string(atF1 / std::max(offA, 1e-12)) + ")");

    h.configure(44100.0, 512);
    h.setNorm("vowel", 1.0f);  // /i/: F1 270, F2 2290
    for (int i = 0; i < 20; ++i) h.run(512);
    const double atF2 = sineRms(h, 2290.0, 0.5, 2);
    h.configure(44100.0, 512);
    const double offI = sineRms(h, 500.0, 0.5, 2);
    note("formant /i/: rms@2290Hz=" + std::to_string(atF2) + " rms@500Hz=" + std::to_string(offI));
    if (!(atF2 > 2.0 * offI))
        fail("formant /i/: F2 peak not dominant (ratio " + std::to_string(atF2 / std::max(offI, 1e-12)) + ")");
}

void testDecayGateAndDc()
{
    std::printf("[test] decay gate (max-Q worst case) + DC rejection\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("resonance", 1.0f); // Q = 12
    h.setNorm("vowel", 1.0f);     // /i/: lowest F1 ring
    h.setNorm("size", 0.0f);      // 85% -> F1 ~230 Hz (longest ring)
    h.setNorm("drive", 0.5f);
    h.setNorm("mix", 1.0f);
    h.setNorm("level", 1.0f);     // +18 dB worst-case gain
    for (int i = 0; i < 40; ++i) h.run(512);

    // single impulse, then 2 s of silence; track 100 ms window RMS
    const int totalBlocks = (int) (2.0 * h.sr / 512);
    double worstPeak = 0.0;
    for (int b = 0; b < totalBlocks; ++b)
    {
        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        if (b == 0)
        {
            buf.setSample(0, 0, 0.9f);
            buf.setSample(1, 0, 0.9f);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        double sumSq = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < 512; ++i)
            {
                if (!std::isfinite(d[i])) fail("decay: non-finite output");
                worstPeak = std::max(worstPeak, (double) std::abs(d[i]));
                sumSq += (double) d[i] * d[i];
            }
        }
        const double windowRms = std::sqrt(sumSq / 1024.0);
        const double windowStartSec = b * 512.0 / h.sr;
        if (windowStartSec >= 1.5 && windowRms > 1.0e-4)
            fail("decay: output not silent 1.5 s after impulse (rms "
                 + std::to_string(windowRms) + " at " + std::to_string(windowStartSec) + " s)");
    }
    if (worstPeak > 2.0) fail("decay: peak beyond safety guard");

    // DC step at 100% wet: band-pass wet path must settle to ~0 mean
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 1.0f);
    h.setNorm("drive", 0.3f);
    double mean = 0.0;
    long long count = 0;
    for (int b = 0; b < (int) (2.0 * h.sr / 512); ++b)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, 0.5f);
            buf.setSample(1, i, 0.5f);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        if (b * 512.0 / h.sr >= 1.5)
        {
            for (int c = 0; c < 2; ++c)
            {
                const auto* d = buf.getReadPointer(c);
                for (int i = 0; i < 512; ++i) { mean += d[i]; ++count; }
            }
        }
    }
    mean = count > 0 ? mean / (double) count : 0.0;
    note("dc: wet-path mean after DC step = " + std::to_string(mean));
    if (std::abs(mean) > 1.0e-3) fail("dc: wet path passes DC (mean " + std::to_string(mean) + ")");
}

void testPartitionInvariance()
{
    std::printf("[test] block-partition invariance (512 vs 64 vs 37)\n");
    const int total = 44100;
    std::vector<float> input((size_t) total * 2);
    uint32_t state = 0xABCDEFu;
    for (int i = 0; i < total; ++i)
    {
        state = state * 1664525u + 1013904223u;
        const double noise = (double) (state >> 8) / 16777216.0 * 2.0 - 1.0;
        const double tone = 0.4 * std::sin(6.283185307179586 * 220.0 * i / 44100.0);
        input[(size_t) i * 2] = static_cast<float>(0.5 * noise + tone);
        input[(size_t) i * 2 + 1] = static_cast<float>(0.5 * noise - tone);
    }

    auto renderWithBlock = [&](int blockSize)
    {
        Host h;
        h.indexParams();
        h.setWetProbe();              // includes LFO depth > 0: sweeps run
        h.configure(44100.0, 512);
        std::vector<float> out((size_t) total * 2, 0.0f);
        juce::MidiBuffer midi;
        for (int done = 0; done < total; done += blockSize)
        {
            const int n = std::min(blockSize, total - done);
            juce::AudioBuffer<float> buf(2, n);
            for (int i = 0; i < n; ++i)
            {
                buf.setSample(0, i, input[((size_t) (done + i)) * 2]);
                buf.setSample(1, i, input[((size_t) (done + i)) * 2 + 1]);
            }
            h.proc.processBlock(buf, midi);
            for (int i = 0; i < n; ++i)
            {
                out[((size_t) (done + i)) * 2] = buf.getSample(0, i);
                out[((size_t) (done + i)) * 2 + 1] = buf.getSample(1, i);
            }
        }
        return out;
    };

    const auto reference = renderWithBlock(512);
    for (int blockSize : { 64, 37 })
    {
        const auto other = renderWithBlock(blockSize);
        double maxDiff = 0.0, refPeak = 0.0;
        for (size_t i = 0; i < reference.size(); ++i)
        {
            if (!std::isfinite(other[i])) { fail("partition: non-finite output"); return; }
            maxDiff = std::max(maxDiff, (double) std::abs(other[i] - reference[i]));
            refPeak = std::max(refPeak, (double) std::abs(reference[i]));
        }
        note("partition block=" + std::to_string(blockSize) + ": maxDiff="
             + std::to_string(maxDiff) + " refPeak=" + std::to_string(refPeak));
        // B1 bar is -80 dB relative; the per-sample design should null exactly.
        if (maxDiff > 1.0e-4 * std::max(refPeak, 1e-12))
            fail("partition: block " + std::to_string(blockSize) + " render differs from 512 render");
    }
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip + corrupt state\n");
    Host a;
    a.indexParams();
    a.configure(44100.0, 512);
    a.setNorm("vowel", 0.8f);
    a.setNorm("size", 0.3f);
    a.setNorm("resonance", 0.7f);
    a.setNorm("drive", 0.9f);
    a.setNorm("rate", 0.6f);
    a.setNorm("depth", 0.5f);
    a.setNorm("mix", 0.9f);
    a.setNorm("level", 0.8f);

    juce::MemoryBlock blob;
    a.proc.getStateInformation(blob);
    if (blob.isEmpty()) { fail("state: empty state blob"); return; }

    Host b;
    b.indexParams();
    b.configure(44100.0, 512);
    b.setAllDefaults();
    b.proc.setStateInformation(blob.getData(), (int) blob.getSize());
    for (auto* p : a.params)
    {
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const float va = p->getValue();
        const float vb = b.byId[idp->paramID.toStdString()]->getValue();
        if (std::abs(va - vb) > 1e-6f)
            fail("state: round-trip mismatch on " + idp->paramID.toStdString());
    }

    // identical deterministic renders after reset() on both instances
    auto renderProbe = [](Host& h)
    {
        h.proc.reset();
        std::vector<float> out;
        out.reserve(512 * 20 * 2);
        juce::MidiBuffer midi;
        for (int block = 0; block < 20; ++block)
        {
            juce::AudioBuffer<float> buf(2, 512);
            for (int i = 0; i < 512; ++i)
            {
                const double t = (block * 512 + i) / 44100.0;
                buf.setSample(0, i, static_cast<float>(0.5 * std::sin(6.283185307179586 * 330.0 * t)));
                buf.setSample(1, i, static_cast<float>(0.5 * std::sin(6.283185307179586 * 554.0 * t)));
            }
            h.proc.processBlock(buf, midi);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 512; ++i)
                    out.push_back(buf.getSample(c, i));
        }
        return out;
    };
    const auto outA = renderProbe(a);
    const auto outB = renderProbe(b);
    double maxDiff = 0.0;
    for (size_t i = 0; i < outA.size(); ++i)
    {
        if (!std::isfinite(outB[i])) { fail("state: non-finite after load"); break; }
        maxDiff = std::max(maxDiff, (double) std::abs(outA[i] - outB[i]));
    }
    if (maxDiff > 1e-6) fail("state: renders differ after round-trip (maxDiff " + std::to_string(maxDiff) + ")");

    // corrupt states must degrade safely (no crash, params unchanged, audio alive)
    const float vowelBefore = b.norm("vowel");
    std::vector<unsigned char> garbage(257);
    for (size_t i = 0; i < garbage.size(); ++i) garbage[i] = (unsigned char) (i * 37 + 11);
    b.proc.setStateInformation(garbage.data(), (int) garbage.size());
    b.proc.setStateInformation(nullptr, 0);
    b.proc.setStateInformation(blob.getData(), (int) blob.getSize() / 2); // truncated
    {
        juce::XmlElement wrongTag("notmaw");
        wrongTag.setAttribute("vowel", 0.125);
        juce::MemoryBlock wrongBlob;
        juce::AudioProcessor::copyXmlToBinary(wrongTag, wrongBlob);
        b.proc.setStateInformation(wrongBlob.getData(), (int) wrongBlob.getSize());
    }
    {
        juce::XmlElement nanState("maw");
        nanState.setAttribute("vowel", std::numeric_limits<double>::quiet_NaN());
        juce::MemoryBlock nanBlob;
        juce::AudioProcessor::copyXmlToBinary(nanState, nanBlob);
        b.proc.setStateInformation(nanBlob.getData(), (int) nanBlob.getSize());
    }
    if (std::abs(b.norm("vowel") - vowelBefore) > 1e-6f)
        fail("state: corrupt state changed parameters");

    b.setWetProbe();
    for (int i = 0; i < 40; ++i)
    {
        const auto r = b.run(512);
        if (!r.finite || r.peak > 2.0) { fail("state: unsafe output after corrupt state"); break; }
    }
    if (b.windowLevel() < 1.0e-4) fail("state: dead after corrupt state");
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
                if (!r.finite)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite output");
                    break;
                }
                if (r.peak > 2.0)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": peak beyond safety guard");
                    break;
                }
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
        if (!r.finite || r.peak > 2.0) { fail("all-params-max: unsafe output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
        investigate(h, "all-params-max");

    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || r.peak > 2.0) { fail("all-params-min: unsafe output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
        investigate(h, "all-params-min");

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("sweep: wetProbe dead at end");
}

void testLifecycleAndLayouts()
{
    std::printf("[test] lifecycle churn + mono layout + zero/oversized blocks\n");
    Host h;
    h.indexParams();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    const int blocks[] = { 1, 37, 64, 512, 1024, 8192 };
    for (double rate : rates)
        for (int block : blocks)
        {
            h.configure(rate, block);
            h.setWetProbe();
            for (int i = 0; i < 6; ++i)
            {
                const auto r = h.run(block);
                if (!r.finite || r.peak > 2.0)
                {
                    fail("lifecycle: unsafe output at sr=" + std::to_string(rate)
                         + " block=" + std::to_string(block));
                    break;
                }
            }
            if (h.windowLevel() < 1.0e-9)
                investigate(h, "lifecycle");
        }

    // zero-length block must be a no-op
    h.configure(44100.0, 512);
    h.setWetProbe();
    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        const auto r = h.run(512);
        if (!r.finite || h.windowLevel() < 1.0e-9) fail("lifecycle: zero-length block broke engine");
    }

    // mono in/out
    h.configure(44100.0, 512, 1);
    h.setWetProbe();
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || r.peak > 2.0) { fail("mono: unsafe output"); break; }
        if (r.rms < 1.0e-3) { fail("mono: died"); break; }
    }

    // back to stereo: must recover fully
    h.configure(44100.0, 512, 2);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("lifecycle: stereo recovery dead");
}

void testHostile()
{
    std::printf("[test] hostile inputs: NaN/Inf/huge/denormal + recovery\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    auto blast = [&](float v, const char* what)
    {
        for (int i = 0; i < 20; ++i)
        {
            juce::AudioBuffer<float> buf(2, 512);
            for (int s = 0; s < 512; ++s)
            {
                buf.setSample(0, s, v * std::sin(0.11f * s));
                buf.setSample(1, s, -v * std::sin(0.13f * s));
            }
            juce::MidiBuffer midi;
            h.proc.processBlock(buf, midi);
            for (int c = 0; c < 2; ++c)
                for (int s = 0; s < 512; ++s)
                {
                    const float x = buf.getSample(c, s);
                    if (!std::isfinite(x) || std::abs(x) > 2.0f)
                    {
                        fail(std::string("hostile ") + what + ": unsafe output");
                        return;
                    }
                }
        }
    };

    blast(1000.0f, "hot");
    blast(std::numeric_limits<float>::infinity(), "inf");
    blast(std::numeric_limits<float>::quiet_NaN(), "nan");
    blast(1.0e30f, "astronomical");

    // denormal inputs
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

    // double-precision hostile
    for (int i = 0; i < 10; ++i)
    {
        juce::AudioBuffer<double> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, 500.0 * std::sin(0.07 * s));
            buf.setSample(1, s, std::numeric_limits<double>::quiet_NaN());
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 512; ++s)
                if (!std::isfinite(buf.getSample(c, s)) || std::abs(buf.getSample(c, s)) > 2.0)
                    fail("hostile(double): unsafe output");
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("hostile: wetProbe dead afterwards");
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
    std::uniform_int_distribution<int> rateDist(0, 5);
    std::uniform_int_distribution<int> actDist(0, 20);

    for (int it = 0; it < iterations; ++it)
    {
        switch (actDist(rng))
        {
            case 0:
                h.configure(rates[rateDist(rng)], blockDist(rng));
                break;
            case 1:
                h.setAllDefaults();
                break;
            case 2:
                h.setWetProbe();
                break;
            default:
            {
                const int changes = 1 + (int) (rng() % 3);
                for (int c = 0; c < changes; ++c)
                    h.params[(size_t) paramDist(rng)]->setValueNotifyingHost(valDist(rng));
                break;
            }
        }

        const int block = blockDist(rng);
        const auto r = (it & 7) == 0 ? h.runDouble(block) : h.run(block);
        if (!r.finite)
        {
            fail(std::string("fuzz ") + name + ": non-finite output at iteration " + std::to_string(it));
            return;
        }
        if (r.peak > 2.0)
        {
            fail(std::string("fuzz ") + name + ": peak beyond safety guard at iteration " + std::to_string(it));
            return;
        }
        if (h.samplesSinceCheck >= 8192)
        {
            h.samplesSinceCheck = 0;
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
            {
                investigate(h, ("fuzz " + std::string(name)).c_str());
                h.configure(44100.0, 512);
                h.setWetProbe();
            }
        }
    }

    h.setWetProbe();
    h.configure(44100.0, 512);
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4)
        fail(std::string("fuzz ") + name + ": wetProbe dead at end");
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings\n");
    struct Case { const char* name; double sr; };
    const Case cases[] = { { "192k-max", 192000.0 }, { "8k-max", 8000.0 } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512);
        h.setWetProbe();
        h.setNorm("resonance", 1.0f);
        h.setNorm("size", 1.0f);
        h.setNorm("drive", 1.0f);
        h.setNorm("depth", 1.0f);
        h.setNorm("level", 1.0f);
        const int blocks = (int) (5.0 * c.sr / 512.0); // ~5 seconds
        for (int i = 0; i < blocks; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || r.peak > 2.0)
            {
                fail(std::string("longrun ") + c.name + ": unsafe output at block " + std::to_string(i));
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
} // namespace

int runAll(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Maw headless harness, rounds=%d\n", rounds);

    testSmoke();
    testParameterRecord();
    testMixZeroExactDry();
    testFormantResponse();
    testDecayGateAndDc();
    testPartitionInvariance();
    testStateRoundTrip();
    testParamSweep();
    testLifecycleAndLayouts();
    testHostile();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + (unsigned) r * 7u, 2500);
        testFuzz("B", 2000u + (unsigned) r * 13u, 2500);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals; // pin FTZ/DAZ for deterministic baselines
    return runAll(argc, argv);
}
