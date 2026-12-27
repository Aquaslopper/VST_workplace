// Headless test harness for the GlassChoir plugin.
//
// Simulates a VST3 host: parameter automation, state save/load, bus layout
// changes, sample rate / block size churn, double precision processing,
// hostile input data. After every phase it verifies the plugin still
// produces audio ("alive") with two probe configurations:
//   - golden: default parameters (parallel mix, dry + wet)
//   - wetProbe: defaults with the wet (resonator) path fully engaged
// Pass criteria for the GlassChoir-specific tests are pre-registered in
// plugins/GlassChoir/DESIGN.md §5; thresholds are never loosened here.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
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
constexpr double kTwoPi = 6.283185307179586;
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

    // Wet probe: resonators fully engaged at unity trim (0 dB normalised
    // positions: input/output norm 0.8 in their -24..+6 dB ranges).
    void setWetProbe()
    {
        setAllDefaults();
        setNorm("mix", 1.0f);
        setNorm("glow", 0.75f);
        setNorm("input", 0.8f);
        setNorm("output", 0.8f);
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
            if (inCh > 0) buf.setSample(0, i, static_cast<T>(kAmp * std::sin(kTwoPi * phL)));
            if (inCh > 1) buf.setSample(1, i, static_cast<T>(kAmp * std::sin(kTwoPi * phR)));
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
                r.peak = std::max(r.peak, std::fabs(x));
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

    // Processes caller-filled buffers in place, in block-sized chunks.
    template <typename T>
    void runBuffer(std::vector<T>& left, std::vector<T>* right, int block)
    {
        const int chs = right != nullptr ? 2 : 1;
        const size_t total = left.size();
        for (size_t off = 0; off < total; off += static_cast<size_t>(block))
        {
            const int n = static_cast<int>(std::min(static_cast<size_t>(block), total - off));
            juce::AudioBuffer<T> buf(chs, n);
            for (int i = 0; i < n; ++i)
            {
                buf.setSample(0, i, left[off + static_cast<size_t>(i)]);
                if (right != nullptr)
                    buf.setSample(1, i, (*right)[off + static_cast<size_t>(i)]);
            }
            proc.processBlock(buf, midi);
            for (int i = 0; i < n; ++i)
            {
                left[off + static_cast<size_t>(i)] = buf.getSample(0, i);
                if (right != nullptr)
                    (*right)[off + static_cast<size_t>(i)] = buf.getSample(1, i);
            }
        }
    }

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return window.empty() ? 0.0 : s / (double) window.size();
    }

    // No parameter combination silences the Host tones: even Input and
    // Output at -24 dB leave the dry path at ~2e-3, far above the 1e-9
    // silence threshold used by the sweep/fuzz checks.
    bool silenceExplainableByParams() const { return false; }

    bool paramsSane() const
    {
        if (window.empty()) return false;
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
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                std::printf(" %s=%.4f", id->paramID.toRawUTF8(), (double) p->getValue());
        }
        std::printf("\n");
    }
};

// Signal fill helpers (deterministic across renders in this process).
void fillSine(std::vector<float>& v, double freq, float amp, double sr)
{
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = static_cast<float>(amp * std::sin(kTwoPi * freq * (double) i / sr));
}

void fillSquare(std::vector<float>& v, double freq, float amp, double sr)
{
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = static_cast<float>(std::sin(kTwoPi * freq * (double) i / sr) >= 0.0 ? amp : -amp);
}

void fillNoise(std::vector<float>& v, uint32_t seed)
{
    uint32_t state = seed != 0 ? seed : 1u;
    for (auto& x : v)
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        x = static_cast<float>((double) (state >> 8) / 8388608.0 - 1.0);
    }
}

// Sum of sines at f0 * (1..13), peak-normalised to just under full scale.
void fillHarmonicStack(std::vector<float>& v, double f0, double sr)
{
    double peak = 0.0;
    for (size_t i = 0; i < v.size(); ++i)
    {
        double s = 0.0;
        for (int k = 1; k <= 13; ++k)
            s += std::sin(kTwoPi * f0 * (double) k * (double) i / sr);
        v[i] = static_cast<float>(s);
        peak = std::max(peak, std::fabs(s));
    }
    const float scale = peak > 0.0 ? static_cast<float>(0.99 / peak) : 0.0f;
    for (auto& x : v) x *= scale;
}

double windowRms(const std::vector<float>& v, double t0, double t1, double sr)
{
    double sq = 0.0;
    long count = 0;
    const size_t a = static_cast<size_t>(t0 * sr), b = std::min(v.size(), static_cast<size_t>(t1 * sr));
    for (size_t i = a; i < b; ++i) { sq += (double) v[i] * (double) v[i]; ++count; }
    return count > 0 ? std::sqrt(sq / (double) count) : 0.0;
}

double windowPeak(const std::vector<float>& v, double t0, double t1, double sr)
{
    double peak = 0.0;
    const size_t a = static_cast<size_t>(t0 * sr), b = std::min(v.size(), static_cast<size_t>(t1 * sr));
    for (size_t i = a; i < b; ++i) peak = std::max(peak, std::fabs((double) v[i]));
    return peak;
}

double windowMean(const std::vector<float>& v, double t0, double t1, double sr)
{
    double s = 0.0;
    const size_t a = static_cast<size_t>(t0 * sr), b = std::min(v.size(), static_cast<size_t>(t1 * sr));
    for (size_t i = a; i < b; ++i) s += (double) v[i];
    return b > a ? s / (double) (b - a) : 0.0;
}

bool allFiniteBounded(const std::vector<float>& v, double bound)
{
    for (float x : v)
        if (!std::isfinite(x) || std::fabs((double) x) > bound)
            return false;
    return true;
}

// Investigate a suspicious silent window: restore golden + wet probe params
// and check whether audio comes back.
bool investigate(Host& h, const char* context)
{
    const bool sane = h.paramsSane();
    const double lvl = h.windowLevel();
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d\n", context, lvl, (int) sane);
    h.dumpParams("suspect");

    h.setAllDefaults();
    for (int i = 0; i < 40; ++i) h.run(512);
    const double goldenAlive = h.windowLevel() > 1.0e-4 && std::isfinite(h.windowLevel());

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    const double wetAlive = h.windowLevel() > 1.0e-4 && std::isfinite(h.windowLevel());

    std::printf("  [recover] golden=%.3e wetProbe=%.3e\n", (double) goldenAlive, (double) wetAlive);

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
         "(engine state dead)");
    h.dumpParams("hard-death");
    return false;
}

void testParamRecord()
{
    std::printf("[test] parameter record: ids, ranges, defaults, skew centre (DESIGN.md section 6)\n");
    Host h;
    h.indexParams();
    if (h.params.size() != 9) { fail("expected exactly 9 parameters"); return; }

    const struct { const char* id; float def; } floatDefaults[] = {
        { "input", 0.0f }, { "bow", 35.0f }, { "glow", 2.5f }, { "spread", 35.0f },
        { "colour", 0.0f }, { "mix", 60.0f }, { "output", 0.0f },
    };
    for (const auto& c : floatDefaults)
    {
        auto* p = dynamic_cast<juce::AudioParameterFloat*>(h.byId[c.id]);
        if (p == nullptr) { fail(std::string("missing float param ") + c.id); continue; }
        if (std::fabs(p->get() - c.def) > 1.0e-3f)
            fail(std::string("param ") + c.id + " default " + std::to_string(p->get())
                 + " != " + std::to_string(c.def));
    }

    if (auto* glow = dynamic_cast<juce::AudioParameterFloat*>(h.byId["glow"]))
    {
        const auto range = glow->getNormalisableRange();
        const float centre = range.convertFrom0to1(0.5f);
        std::printf("  glow skew centre = %.4f (expect 1.2), endpoints %.3f..%.3f\n",
                    (double) centre, (double) range.convertFrom0to1(0.0f), (double) range.convertFrom0to1(1.0f));
        if (std::fabs(centre - 1.2f) > 0.02f)
            fail("glow skew centre moved from the DESIGN record (1.2 s)");
        if (!(range.start < centre && centre < range.end))
            fail("glow skew centre is not strictly interior");
    }
    else fail("missing glow param");

    if (auto* root = dynamic_cast<juce::AudioParameterInt*>(h.byId["root"]))
    {
        if (root->getRange().getStart() != 36 || root->getRange().getEnd() != 84 || root->get() != 48)
            fail("root int range/default changed from the DESIGN record (36..84, 48)");
    }
    else fail("missing root param");

    if (auto* tuning = dynamic_cast<juce::AudioParameterChoice*>(h.byId["tuning"]))
    {
        const char* expected[] { "Harmonic", "Major", "Minor", "Major Pentatonic",
                                 "Minor Pentatonic", "Whole Tone", "Chromatic" };
        if (tuning->choices.size() != 7 || tuning->getIndex() != 3)
            fail("tuning choice list/default changed from the DESIGN record");
        for (int i = 0; i < 7 && i < tuning->choices.size(); ++i)
            if (tuning->choices[i] != expected[i])
                fail(std::string("tuning choice order changed at index ") + std::to_string(i));
    }
    else fail("missing tuning param");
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
        if (!r.finite || r.peak > 2.0) { fail("smoke: non-finite or over-clamp output"); break; }
    }
    if (worst < 1.0e-3) fail("smoke: output died (rms " + std::to_string(worst) + ")");

    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || r.rms < 1.0e-3 || r.peak > 2.0) { fail("smoke(double): died or over-clamp"); break; }
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("smoke: wetProbe dead");
}

void testMixNullAndSilence()
{
    std::printf("[test] mix 0%% null (exact dry) and silence-in exact-silence-out (DESIGN s5.5, s5.7)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 0.0f);

    const size_t total = 44100;
    std::vector<float> io(total), orig(total);
    fillSine(orig, 440.0, 0.5f, 44100.0);
    io = orig;
    std::vector<float> ioR = io;
    h.runBuffer(io, &ioR, 512);

    long mismatches = 0;
    for (size_t i = total / 4; i < total; ++i)
        if (io[i] != orig[i]) ++mismatches;
    if (mismatches != 0)
        fail("mix 0%: output != input after settling (" + std::to_string(mismatches) + " samples)");

    // Fresh prepare + silent input (every tuning): exact digital silence,
    // no autonomous resonance.
    for (int t = 0; t < 7; ++t)
    {
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setNorm("tuning", (float) t / 6.0f);
        h.setNorm("mix", 1.0f);
        std::vector<float> sil(22050, 0.0f), silR(22050, 0.0f);
        h.runBuffer(sil, &silR, 512);
        for (float x : sil)
            if (x != 0.0f) { fail("silence-in: non-zero output from zero state"); break; }
    }
}

void testDecayGate()
{
    std::printf("[test] decay gate: burst then silence at default and max glow (DESIGN s5.2)\n");
    Host h;
    h.indexParams();

    struct Case { const char* name; float rootNorm; float tuningNorm; float glowNorm;
                  double freq; double totalSec; double t60; };
    const Case cases[] = {
        { "default-glow", 0.5f, 0.5f, -1.0f, 130.8127826502993, 4.5, 2.5 },  // glowNorm<0 = leave default
        { "max-glow",     0.0f, 0.0f,  1.0f,  65.40639132514966, 12.0, 8.0 },
    };
    for (const auto& c : cases)
    {
        h.configure(44100.0, 512);
        h.setAllDefaults(); // root 48 norm = (48-36)/48 = 0.25, so set explicitly below
        h.setNorm("root", c.name[0] == 'd' ? 0.25f : c.rootNorm);
        h.setNorm("tuning", c.tuningNorm == 0.5f ? 0.5f : c.tuningNorm); // default case: index 3 norm 0.5
        if (c.glowNorm >= 0.0f) h.setNorm("glow", c.glowNorm);
        h.setNorm("mix", 1.0f);
        h.setNorm("output", 0.8f);

        const size_t total = (size_t) (c.totalSec * 44100.0);
        std::vector<float> sig(total, 0.0f);
        const size_t burst = 22050; // 0.5 s
        std::vector<float> burstSig(burst);
        fillSine(burstSig, c.freq, 1.0f, 44100.0);
        std::copy(burstSig.begin(), burstSig.end(), sig.begin());
        std::vector<float> sigR = sig;
        h.runBuffer(sig, &sigR, 512);

        const double first = windowRms(sig, 0.5, 1.0, 44100.0);
        const double mid = windowRms(sig, 0.5 + 0.5 * c.t60, 1.0 + 0.5 * c.t60, 44100.0);
        const double last = windowRms(sig, c.totalSec - 0.5, c.totalSec, 44100.0);
        std::printf("  [%s] first=%.5f mid=%.2e last=%.2e\n", c.name, first, mid, last);
        if (first < 1.0e-3) { fail(std::string(c.name) + ": burst produced no wet signal"); continue; }
        if (last >= 1.0e-3)
            fail(std::string(c.name) + ": tail not below -60 dBFS after 1.25xT60 silence (last rms "
                 + std::to_string(last) + ")");
        if (mid >= 0.1 * first)
            fail(std::string(c.name) + ": mid-decay window not 20 dB below first window");
    }
}

void testSustainedWorstCase()
{
    std::printf("[test] sustained worst case levels (DESIGN s5.1)\n");
    Host h;
    h.indexParams();

    const double f0 = 65.40639132514966; // root 36
    auto steady = [&](int kind, float spreadNorm, float colourNorm, float outputNorm,
                      const char* label, double peakBound)
    {
        h.configure(44100.0, 512);
        h.setAllDefaults();
        h.setNorm("root", 0.0f);
        h.setNorm("tuning", 0.0f); // Harmonic
        h.setNorm("glow", 1.0f);
        h.setNorm("bow", 1.0f);
        h.setNorm("input", 1.0f);
        h.setNorm("spread", spreadNorm);
        h.setNorm("colour", colourNorm);
        h.setNorm("mix", 1.0f);
        h.setNorm("output", outputNorm);

        const size_t total = (size_t) (4.0 * 44100.0);
        std::vector<float> sig(total);
        if (kind == 0) fillSine(sig, f0, 1.0f, 44100.0);
        else if (kind == 1) fillSquare(sig, f0, 1.0f, 44100.0);
        else if (kind == 2) fillNoise(sig, 12345u);
        else fillHarmonicStack(sig, f0, 44100.0);
        std::vector<float> sigR = sig;
        h.runBuffer(sig, &sigR, 512);

        const double peak = windowPeak(sig, 3.0, 4.0, 44100.0);
        const double rms = windowRms(sig, 3.0, 4.0, 44100.0);
        std::printf("  [%s] peak=%.3f rms=%.3f\n", label, peak, rms);
        if (!allFiniteBounded(sig, 2.0)) { fail(std::string(label) + ": non-finite or over-clamp output"); return; }
        if (peak > peakBound)
            fail(std::string(label) + ": peak " + std::to_string(peak) + " > " + std::to_string(peakBound));
        if (outputNorm < 0.99f && rms > 0.75)
            fail(std::string(label) + ": sustained RMS " + std::to_string(rms) + " > 0.75 at 0 dB output");
    };

    // Print settings: Spread 100%, Colour +12 dB.
    steady(0, 1.0f, 1.0f, 0.8f, "sine spread1 colour+12", 1.0);
    steady(1, 1.0f, 1.0f, 0.8f, "square spread1 colour+12", 1.0);
    steady(2, 1.0f, 1.0f, 0.8f, "noise spread1 colour+12", 1.0);
    steady(3, 1.0f, 1.0f, 0.8f, "stack spread1 colour+12", 1.0);
    // Coherent worst case: Spread 0%, Colour 0 dB (pair members coincident).
    steady(0, 0.0f, 0.5f, 0.8f, "sine spread0 colour0", 1.0);
    steady(1, 0.0f, 0.5f, 0.8f, "square spread0 colour0", 1.0);
    steady(3, 0.0f, 0.5f, 0.8f, "stack spread0 colour0", 1.0);
    // Output endpoint: only the final clamp bound applies.
    steady(3, 0.0f, 0.5f, 1.0f, "stack spread0 output+6dB", 2.0);
}

void testDcAndHeadroom()
{
    std::printf("[test] DC rejection and +/-2 headroom guard (DESIGN s5.3)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("mix", 1.0f);

    std::vector<float> sig((size_t) (2.0 * 44100.0), 0.5f), sigR = sig;
    h.runBuffer(sig, &sigR, 512);
    const double mean = windowMean(sig, 1.0, 2.0, 44100.0);
    std::printf("  DC tail mean=%.2e\n", mean);
    if (std::fabs(mean) >= 1.0e-3) fail("DC: output DC mean not ~0");

    // Mix 0% (exact dry): 1.5 must pass untouched (no hidden 0 dBFS brickwall),
    // 3.0 must hit the final +/-2 clamp exactly.
    h.configure(44100.0, 16);
    h.setAllDefaults();
    h.setNorm("mix", 0.0f);
    h.proc.reset(); // snap the mix smoother to 0% (reset() contract), so the
                    // 4-sample probes below measure the settled dry path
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
        if (buffer.getSample(0, 0) != static_cast<Sample>(1.5)
            || buffer.getSample(1, 0) != static_cast<Sample>(-1.5))
            fail(std::string(precision) + ": above-0dBFS dry signal lost headroom at mix 0%");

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

void testBlockInvarianceAndState()
{
    std::printf("[test] block-size invariance and state round-trip (DESIGN s5.6, s5.8)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();

    const auto makeSignal = [](std::vector<float>& L, std::vector<float>& R)
    {
        for (size_t i = 0; i < L.size(); ++i)
        {
            const double t = (double) i / 44100.0;
            L[i] = static_cast<float>(0.4 * std::sin(kTwoPi * 196.0 * t) + 0.2 * std::sin(kTwoPi * 523.25 * t));
            R[i] = static_cast<float>(0.4 * std::sin(kTwoPi * 220.0 * t));
        }
    };
    const size_t total = 44100;
    std::vector<float> baseL(total), baseR(total);
    makeSignal(baseL, baseR);

    std::vector<float> refL, refR;
    {
        std::vector<float> L = baseL, R = baseR;
        h.proc.reset();
        h.runBuffer(L, &R, 512);
        refL = L; refR = R;
    }
    for (int block : { 64, 1023 })
    {
        std::vector<float> L = baseL, R = baseR;
        h.proc.reset();
        h.runBuffer(L, &R, block);
        double maxDiff = 0.0;
        for (size_t i = 0; i < total; ++i)
        {
            maxDiff = std::max(maxDiff, std::fabs((double) L[i] - (double) refL[i]));
            maxDiff = std::max(maxDiff, std::fabs((double) R[i] - (double) refR[i]));
        }
        if (maxDiff > 1.0e-6)
            fail("block invariance: block " + std::to_string(block) + " differs by "
                 + std::to_string(maxDiff));
    }

    // State round-trip: distinctive values -> save -> scramble -> load ->
    // same normalised values and (after reset) the same render.
    const float distinctive[] = { 0.13f, 0.87f, 0.42f, 0.71f, 0.05f, 0.95f, 0.5f, 0.33f, 0.66f };
    for (size_t i = 0; i < h.params.size() && i < 9; ++i)
        h.params[i]->setValueNotifyingHost(distinctive[i]);
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    std::vector<float> savedValues;
    for (auto* p : h.params) savedValues.push_back(p->getValue());

    {
        std::vector<float> L = baseL, R = baseR;
        h.proc.reset();
        h.runBuffer(L, &R, 512);
        refL = L; refR = R;
    }

    for (auto* p : h.params) p->setValueNotifyingHost(1.0f - p->getValue());
    h.proc.setStateInformation(state.getData(), (int) state.getSize());
    for (size_t i = 0; i < h.params.size(); ++i)
        if (std::fabs(h.params[i]->getValue() - savedValues[i]) > 1.0e-6f)
            fail("state round-trip: parameter value changed across save/load");

    {
        std::vector<float> L = baseL, R = baseR;
        h.proc.reset();
        h.runBuffer(L, &R, 512);
        double maxDiff = 0.0;
        for (size_t i = 0; i < total; ++i)
            maxDiff = std::max(maxDiff, std::fabs((double) L[i] - (double) refL[i]));
        if (maxDiff > 1.0e-6)
            fail("state round-trip: render after load differs by " + std::to_string(maxDiff));
    }

    // Corrupt / wrong-tag state must leave parameters sane and audio alive.
    {
        const char* garbage = "this is not plugin state at all";
        h.proc.setStateInformation(garbage, (int) std::strlen(garbage));
        juce::XmlElement wrong("nottheglasschoirtag");
        juce::MemoryBlock wrongState;
        juce::AudioProcessor::copyXmlToBinary(wrong, wrongState);
        h.proc.setStateInformation(wrongState.getData(), (int) wrongState.getSize());
        for (size_t i = 0; i < h.params.size(); ++i)
            if (std::fabs(h.params[i]->getValue() - savedValues[i]) > 1.0e-6f)
                fail("corrupt/wrong-tag state changed a parameter value");
        h.proc.reset();
        for (int i = 0; i < 20; ++i) h.run(512);
        if (h.windowLevel() < 1.0e-4) fail("corrupt state: engine dead afterwards");
    }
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
                if (!r.finite || r.peak > 2.0)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite/over-clamp output");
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
        if (!r.finite || r.peak > 2.0) { fail("all-params-max: non-finite/over-clamp output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
        investigate(h, "all-params-max");

    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || r.peak > 2.0) { fail("all-params-min: non-finite/over-clamp output"); break; }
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
                case 1:
                    h.proc.reset();
                    break;
                case 2:
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    break;
                case 3:
                {
                    const double newSr = rates[eventDist(rng) % 6];
                    const int newBlock = 64 << (eventDist(rng) % 4);
                    h.configure(newSr, newBlock);
                    break;
                }
                case 4:
                    h.configure(h.sr, h.maxBlock, (eventDist(rng) & 1) != 0 ? 1 : 2);
                    break;
                default:
                    break;
            }
        }

        const auto r = h.run(n);
        if (!r.finite || r.peak > 2.0)
        {
            fail(std::string("fuzz non-finite/over-clamp @ it ") + std::to_string(it));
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
        h.configure(44100.0, 128 + 64 * (round % 7), (round & 1) != 0 ? 1 : 2);
        for (int i = 0; i < 10; ++i)
        {
            const auto r = h.run(128);
            if (!r.finite || r.peak > 2.0) { fail("lifecycle: non-finite/over-clamp output"); return; }
        }
        if (h.windowLevel() < 1.0e-9)
        {
            investigate(h, "lifecycle");
            h.setWetProbe();
        }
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
    std::printf("[test] bus layouts: mono/stereo and short host buffers\n");
    Host h;
    h.indexParams();

    struct Case { int ch; const char* name; };
    const Case cases[] = { { 2, "stereo" }, { 1, "mono" } };
    for (const auto& c : cases)
    {
        h.configure(48000.0, 256, c.ch);
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(256);
        if (h.windowLevel() < 1.0e-4)
            investigate(h, (std::string("layout ") + c.name).c_str());
    }

    // Host passes a shorter buffer (1 channel) than the stereo layout
    // implies: processBlock must survive (in a forked child so the suite
    // survives a crash) and keep rendering normally afterwards.
    h.configure(48000.0, 256, 2);
    h.setWetProbe();
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            juce::AudioBuffer<float> buf(1, 256);
            for (int i = 0; i < 256; ++i)
                buf.setSample(0, i, 0.4f * std::sin(0.05 * (float) i));
            juce::MidiBuffer midi;
            h.proc.processBlock(buf, midi);
            _exit(0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFSIGNALED(status))
            fail("short buffer: processBlock crashed with signal " + std::to_string(WTERMSIG(status)));
        else if (WEXITSTATUS(status) != 0)
            fail("short buffer: child exited " + std::to_string(WEXITSTATUS(status)));
        else
            note("short buffer: survived");
    }

    h.configure(48000.0, 256, 2);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) fail("layout: dead after short-buffer test");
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
            buf.setSample(0, i, nasty ? std::nanf("") : 0.3f * std::sin(0.1f * (float) i));
            buf.setSample(1, i, (i % 89) == 0 ? std::numeric_limits<float>::infinity()
                                              : 0.3f * std::cos(0.1f * (float) i));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i)
            if (!std::isfinite(buf.getSample(0, i)) || !std::isfinite(buf.getSample(1, i))
                || std::fabs(buf.getSample(0, i)) > 2.0f || std::fabs(buf.getSample(1, i)) > 2.0f)
            { fail("hostile input: non-finite/over-clamp output leaked"); break; }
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
            buf.setSample(0, s, 1000.0f * std::sin(0.11f * (float) s));
            buf.setSample(1, s, -1000.0f * std::sin(0.13f * (float) s));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int s = 0; s < 512; ++s)
            if (!std::isfinite(buf.getSample(0, s)) || std::fabs(buf.getSample(0, s)) > 2.0f)
            { fail("hot input: non-finite/over-clamp output"); i = 100; break; }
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
    std::printf("[test] long-run stability at extreme settings/rates\n");
    struct Case { const char* name; double sr; double seconds; };
    const Case cases[] = { { "192k-max", 192000.0, 4.0 },
                           { "8k-max", 8000.0, 10.0 },
                           { "44k-max", 44100.0, 10.0 } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512);
        h.setWetProbe();
        h.setNorm("glow", 1.0f);
        h.setNorm("root", 0.0f);
        h.setNorm("tuning", 0.0f);
        h.setNorm("spread", 1.0f);
        h.setNorm("colour", 1.0f);
        h.setNorm("bow", 1.0f);
        h.setNorm("input", 1.0f);
        const int blocks = (int) (c.seconds * c.sr / 512.0);
        for (int i = 0; i < blocks; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || r.peak > 2.0)
            {
                fail(std::string("longrun ") + c.name + ": non-finite/over-clamp at block "
                     + std::to_string(i));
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

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals; // pin FTZ/DAZ for reproducible renders
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("GlassChoir headless harness, rounds=%d\n", rounds);

    testParamRecord();
    testSmoke();
    testMixNullAndSilence();
    testDecayGate();
    testSustainedWorstCase();
    testDcAndHeadroom();
    testBlockInvarianceAndState();
    testParamSweep();
    testLifecycle();
    testLayouts();
    testHostWeirdness();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + (unsigned) r * 7u, 2500);
        testFuzz("B", 2000u + (unsigned) r * 13u, 2500);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}
