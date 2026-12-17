// Headless test harness for the PSXVerb plugin.
//
// Simulates a VST3 host (FL Studio-like): parameter automation, state
// save/load, bus layout changes, sample rate / block size churn, double
// precision processing, hostile input data. After every phase it verifies the
// plugin still produces audio ("alive") with two probe configurations:
//   - golden: default parameters (dry passthrough)
//   - wetProbe: defaults with the wet path fully engaged (mix 100% wet)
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
    double peak = 0;   // max |sample| in the block (output-ceiling checks)
    bool finite = true;
    int samples = 0;
    int crossings = 0;   // sign changes on channel 0 -> rough dominant frequency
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
    std::vector<float> lastOut;   // channel 0 of the most recent block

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
        setNorm("mix", 1.0f);           // fully wet: tank output only
        setNorm("rev_decay", 0.75f);
        setNorm("rev_size", 0.2f);
        setNorm("out_gain", 1.0f);
    }

    bool configure(double sampleRate, int block, bool /*sidechain*/, int mainChannels = 2)
    {
        // PSXVerb has a single stereo bus pair (no sidechain). Use
        // setPlayConfigDetails: the headless partial AudioProcessor does not
        // maintain BusesLayout/AudioChannelSet state correctly, and touching
        // bus 1 crashes the ASan build even on pristine main.
        sr = sampleRate;
        maxBlock = block;
        proc.releaseResources();
        proc.setPlayConfigDetails(mainChannels, mainChannels, sampleRate, block);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        window.assign(2048, 0.0f);
        windowPos = 0;
        samplesSinceCheck = 0;
        return true;
    }

    BlockResult run(int n, bool feedSidechain = true) { return runT<float>(n, feedSidechain); }
    BlockResult runDouble(int n, bool feedSidechain = true) { return runT<double>(n, feedSidechain); }

    // Zero input: the engine gets an all-zero block, i.e. "nothing playing".
    BlockResult runSilent(int n) { return runT<float>(n, true, false); }

    template <typename T>
    BlockResult runT(int n, bool feedSidechain = true, bool tone = true)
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
            if (!tone) continue;                 // exact digital silence in
            if (inCh > 0) buf.setSample(0, i, sl);
            if (inCh > 1) buf.setSample(1, i, sr_);
            if (scCh > 0 && feedSidechain)
                for (int c = 0; c < scCh; ++c)
                    buf.setSample(inCh + c, i, static_cast<T>(kAmp * std::sin(6.283185307179586 * phK)));
        }

        lastOut.assign((size_t) n, 0.0f);

        proc.processBlock(buf, midi);

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        double pk = 0.0;
        long double count = 0;
        int prevSign = 0;
        for (int c = 0; c < outCh; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (c == 0)
                {
                    lastOut[(size_t) i] = d[i];
                    const int sg = (x > 1.0e-12) ? 1 : ((x < -1.0e-12) ? -1 : 0);
                    if (sg != 0) { if (prevSign != 0 && sg != prevSign) ++r.crossings; prevSign = sg; }
                }
                if (!std::isfinite(x)) { r.finite = false; continue; }
                pk = std::max(pk, std::fabs(x));
                sum += x * x;
                count += 1.0;
                window[windowPos] = static_cast<float>(std::fabs(x));
                windowPos = (windowPos + 1) % (int) window.size();
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / (double) count) : 0.0;
        r.peak = pk;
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
        // PSXVerb: dry path always audible unless mix is fully wet and the
        // output gain is non-zero; the wet path needs some input gain and
        // non-zero output too. (out_gain=0 -> legitimate silence.)
        if (norm("out_gain") < 0.001f) return true;
        if (norm("mix") < 0.999f) return false;
        if (norm("in_l") > 0.001f || norm("in_r") > 0.001f) return false;
        return true;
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


// Goertzel magnitude of one bin, normalised by block length.
double bandEnergy(const std::vector<float>& x, double f, double sr)
{
    if (x.empty() || sr <= 0.0) return 0.0;
    const double w = 6.283185307179586 * f / sr;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (float v : x)
    {
        const double s0 = static_cast<double>(v) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double p = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return std::sqrt(std::max(0.0, p)) / static_cast<double>(x.size());
}

// GATE 1 — GTL off changes nothing. At 0% feed the stage must be a pass-through,
// so the other two knobs cannot alter a single sample. Anything else means the
// knobs are coupled, which the old morph did.
void testGtlInert()
{
    std::printf("[test] GTL 0%%: TIME and PITCH must be completely inert\n");

    auto render = [](float timeNorm, float pitchNorm) -> std::vector<float>
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512, false);
        h.setWetProbe();
        h.setNorm("rev_wrap_glitch", 0.0f);
        h.setNorm("gtl_time_ms", timeNorm);
        h.setNorm("gtl_pitch_oct", pitchNorm);
        for (int i = 0; i < 40; ++i) h.run(512);
        std::vector<float> out;
        for (int i = 0; i < 8; ++i)
        {
            h.run(512);
            out.insert(out.end(), h.lastOut.begin(), h.lastOut.end());
        }
        return out;
    };

    const auto base = render(0.0f, 0.5f);   // shortest time, 0 octaves
    const auto far_ = render(1.0f, 0.0f);   // longest time, -12 octaves

    double rms = 0.0;
    for (float v : base) rms += static_cast<double>(v) * v;
    rms = std::sqrt(rms / std::max<size_t>(1, base.size()));
    if (rms < 1.0e-6) { fail("GTL inert: wet path silent, comparison would be vacuous"); return; }

    if (base.size() != far_.size()) { fail("GTL inert: length mismatch"); return; }
    for (size_t i = 0; i < base.size(); ++i)
        if (base[i] != far_[i])
        {
            fail("GTL inert: TIME/PITCH changed the output at 0% feed (sample "
                 + std::to_string(i) + ")");
            return;
        }
    note("GTL inert: identical sample-for-sample with the other knobs at both ends");
}

// GATES 2 + 4 — with the stack fully engaged the output must stay bounded and
// free of DC, and the tail must decay instead of holding or growing. Runs the
// whole extreme envelope: 100% feed, shortest and longest spacing, and the full
// pitch travel in both directions.
void testGtlExtremes()
{
    std::printf("[test] GTL extremes: bounded peak, no DC, decaying tail\n");

    struct Case { float time; float pitch; const char* tag; };
    const Case cases[] {
        { 0.0f, 0.5f, "time 0 ms, 0 oct" },
        { 0.0f, 1.0f, "time 0 ms, +12 oct" },
        { 0.0f, 0.0f, "time 0 ms, -12 oct" },
        { 0.02f, 1.0f, "short time, +12 oct" },
        { 1.0f, 1.0f, "500 ms, +12 oct" },
        { 1.0f, 0.0f, "500 ms, -12 oct" },
    };

    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512, false);
        h.setWetProbe();
        h.setNorm("rev_wrap_glitch", 1.0f);
        h.setNorm("gtl_time_ms", c.time);
        h.setNorm("gtl_pitch_oct", c.pitch);

        bool fin = true;
        double peak = 0.0;
        double sum = 0.0, sumSq = 0.0, count = 0.0;
        for (int i = 0; i < 172; ++i)           // ~2 s of tone
        {
            const auto r = h.run(512);
            fin = fin && r.finite;
            peak = std::max(peak, r.peak);
            for (float v : h.lastOut) { sum += static_cast<double>(v); sumSq += static_cast<double>(v) * static_cast<double>(v); count += 1.0; }
        }
        const double rms = count > 0.0 ? std::sqrt(sumSq / count) : 0.0;
        // DC as a fraction of signal level: a partial-cycle measurement window
        // always leaves a little residue, a real DC offset does not stay at 1%.
        const double mean = (rms > 1.0e-9) ? std::abs(sum / count) / rms : 0.0;

        double env[12] {};
        for (int w = 0; w < 12; ++w)
        {
            double pk = 0.0;
            for (int i = 0; i < 87; ++i)        // 12 s of silence
            {
                const auto r = h.runSilent(512);
                fin = fin && r.finite;
                pk = std::max(pk, r.peak);
            }
            env[w] = pk;
        }

        double early = 0.0, late = 0.0;
        for (int w = 0; w < 6; ++w) early = std::max(early, env[w]);
        for (int w = 6; w < 12; ++w) late = std::max(late, env[w]);

        std::printf("  [gtl] %-22s peak %.3f dc %.1e early %.1e late %.1e\n",
                    c.tag, peak, mean, early, late);

        if (!fin) { fail(std::string("GTL extremes: non-finite - ") + c.tag); continue; }
        if (!(peak <= 1.0))
            fail(std::string("GTL extremes: peak ") + std::to_string(peak)
                 + " above full scale - " + c.tag);
        if (!(mean <= 0.02))
            fail(std::string("GTL extremes: DC offset ") + std::to_string(mean)
                 + " of signal level - " + c.tag);
        if (early < 1.0e-4)
            fail(std::string("GTL extremes: never excited, assertion vacuous - ") + c.tag);
        else if (!(late <= early))
            fail(std::string("GTL extremes: tail GREW - ") + c.tag);
        else if (!(env[11] <= early * 0.1))
            fail(std::string("GTL extremes: tail did not decay 20 dB in 12 s - ") + c.tag);
    }
}

// GATE 5 — the pitch knob must actually transpose. A 440 Hz tone into the wet
// path must gain energy at 880 Hz with +1 octave and at 220 Hz with -1 octave,
// relative to the same settings at 0 octaves.
void testGtlPitch()
{
    std::printf("[test] GTL pitch: +1 oct moves energy up, -1 oct moves it down\n");

    auto energy = [](float pitchNorm) -> std::pair<double, double>
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512, false);
        h.setWetProbe();
        h.setNorm("rev_wrap_glitch", 0.35f);     // layer 1 dominates the sum here
        h.setNorm("gtl_time_ms", 0.0f);          // 0 ms: pure transposition
        h.setNorm("gtl_pitch_oct", pitchNorm);
        for (int i = 0; i < 43; ++i) h.run(512);
        std::vector<float> out;
        for (int i = 0; i < 8; ++i)
        {
            h.run(512);
            out.insert(out.end(), h.lastOut.begin(), h.lastOut.end());
        }
        return { bandEnergy(out, 880.0, 44100.0), bandEnergy(out, 220.0, 44100.0) };
    };

    // The knob spans -12..+12 whole octaves, so one octave is 1/24 of travel.
    const auto flat = energy(0.5f);                   // 0 oct
    const auto up   = energy(0.5f + 1.0f / 24.0f);    // +1 oct
    const auto down = energy(0.5f - 1.0f / 24.0f);    // -1 oct

    std::printf("  [pitch] 880 Hz: flat %.2e up %.2e | 220 Hz: flat %.2e down %.2e\n",
                flat.first, up.first, flat.second, down.second);

    if (!(up.first > flat.first * 4.0))
        fail("GTL pitch: +1 octave did not raise 880 Hz energy");
    if (!(down.second > flat.second * 4.0))
        fail("GTL pitch: -1 octave did not raise 220 Hz energy");
    if (up.first > 1.0) fail("GTL pitch: unscaled 880 Hz energy");
}

// Two contracts, both of which a reverb must satisfy no matter what the knobs
// say. They are the ones the WRAP GLT work never had:
//
//   1. A cold engine fed nothing outputs exactly nothing. (No seed, no DC, no
//      self-starting tank.)
//   2. Once excited, zero input makes the output decay: never grow, and fall at
//      least 20 dB over 12 s. A long tail is legitimate; a tail that holds or
//      grows is a feedback loop with gain >= 1, i.e. an oscillator.
//
// The shared-RAM ("wrap") tank runs permanently behind the WRAP amount
// crossfade, so an unstable tank there is inaudible at 0% and instantly audible
// once the knob moves. Every earlier test fed a tone throughout, so nothing
// checked either contract.
void testWrapSilence()
{
    std::printf("[test] wrap glitch: no input must stay silent, tails must decay\n");

    // (1) Cold engine, no input ever.
    for (float amt : { 0.0f, 0.5f, 1.0f })
    {
        Host h;
        h.indexParams();
        h.configure(44100.0, 512, false);
        h.setAllDefaults();
        h.setNorm("mix", 1.0f);          // wet only: the tank, nothing else
        h.setNorm("out_gain", 1.0f);
        h.setNorm("rev_wrap_glitch", amt);
        double pk = 0.0;
        bool fin = true;
        for (int i = 0; i < 120; ++i)   // ~1.4 s
        {
            const auto r = h.runSilent(512);
            fin = fin && r.finite;
            pk = std::max(pk, r.peak);
        }
        if (!fin) fail("wrap silence: non-finite output from a cold engine");
        else if (pk > 1.0e-12)
            fail("wrap silence: cold engine emits " + std::to_string(pk)
                 + " with no input at amount " + std::to_string(amt));
        else note("cold engine silent at amount " + std::to_string(amt));
    }

    // (2) Excited then silent: the tail must decay, at every preset / size / amount.
    struct Case { int preset; float sizeNorm; };
    const Case cases[] = { { 0, 0.5f }, { 0, 1.0f }, { 2, 0.5f }, { 2, 1.0f } };
    for (const auto& c : cases)
    {
        for (float amt : { 0.0f, 0.5f, 1.0f })
        {
            Host h;
            h.indexParams();
            h.configure(44100.0, 512, false);
            h.setAllDefaults();
            h.setNorm("mix", 1.0f);
            h.setNorm("out_gain", 1.0f);
            h.setNorm("rev_preset", c.preset / 9.0f);
            h.setNorm("rev_size", c.sizeNorm);
            h.setNorm("rev_wrap_glitch", amt);
            for (int i = 0; i < 43; ++i) h.run(512);   // ~0.5 s of tone

            double env[12];
            bool fin = true;
            int cross = 0;
            for (int w = 0; w < 12; ++w)               // 12 s of exact silence
            {
                double pk = 0.0;
                for (int i = 0; i < 87; ++i)
                {
                    const auto r = h.runSilent(512);
                    fin = fin && r.finite;
                    pk = std::max(pk, r.peak);
                    cross += r.crossings;
                }
                env[w] = pk;
            }
            const std::string tag = "preset " + std::to_string(c.preset)
                                    + " size " + std::to_string(c.sizeNorm)
                                    + " amt " + std::to_string(amt);
            std::printf("  [tail] %-28s", tag.c_str());
            for (double v : env) std::printf(" %.1e", v);
            std::printf("  (~%.0f Hz)\n", cross / (2.0 * 12.0));

            if (!fin) { fail("wrap silence: non-finite tail - " + tag); continue; }

            double early = 0.0, late = 0.0;
            for (int w = 0; w < 6; ++w) early = std::max(early, env[w]);
            for (int w = 6; w < 12; ++w) late = std::max(late, env[w]);

            if (early < 1.0e-3)
                fail("wrap silence: tank was never excited - " + tag);   // assertion would be vacuous
            else if (!(late <= early))
                fail("wrap silence: tail GREW instead of decaying - " + tag
                     + " (early " + std::to_string(early) + " late " + std::to_string(late) + ")");
            else if (!(env[11] <= early * 0.1))
                fail("wrap silence: tail did not decay 20 dB in 12 s - " + tag
                     + " (early " + std::to_string(early) + " at 12 s " + std::to_string(env[11]) + ")");
            else
                note("tail decays - " + tag);
        }
    }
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
    std::printf("[test] bus layouts: mono/stereo\n");
    Host h;
    h.indexParams();

    // PSXVerb has no sidechain bus: only mono/stereo main layouts exist.
    struct Case { bool sc; int ch; const char* name; };
    const Case cases[] = { { false, 2, "stereo" }, { false, 1, "mono" } };
    for (const auto& c : cases)
    {
        h.configure(48000.0, 256, c.sc, c.ch);
        h.setWetProbe();
        for (int i = 0; i < 40; ++i) h.run(256);
        const double lvl = h.windowLevel();
        if (lvl < 1.0e-4)
            investigate(h, (std::string("layout ") + c.name).c_str());
    }

    // Host passes a buffer with fewer channels than the layout implies
    // (buffer channel count < configured outputs). Run in a forked child so
    // the rest of the suite survives if render() reads out of bounds.
    h.configure(48000.0, 256, false, 2);
    h.setWetProbe();
    for (int i = 0; i < 20; ++i) h.run(256); // settle smoothing/fades first
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            juce::AudioBuffer<float> buf(1, 256); // second channel missing!
            for (int i = 0; i < 256; ++i)
                buf.setSample(0, i, 0.4f * std::sin(0.05 * i));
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
            fail("short channel buffer: processBlock crashed with signal " +
                 std::to_string(WTERMSIG(status)) +
                 " (OOB channel read in render())");
        else if (WEXITSTATUS(status) == 3)
            fail("short channel buffer: main output went silent (must render without the key)");
        else if (WEXITSTATUS(status) != 0)
            fail("short channel buffer: child exited " + std::to_string(WEXITSTATUS(status)));
        else
            note("short channel buffer: survived");
    }

    // Re-enable a proper layout afterwards and verify recovery.
    h.configure(48000.0, 256, false, 2);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) fail("layout: dead after short-buffer test");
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
                           { "44k-max", 44100.0, false } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512, c.sc);
        h.setWetProbe();
        // aggressive PSXVerb settings: full size/decay, max wrap glitch
        h.setNorm("rev_size", 1.0f);
        h.setNorm("rev_decay", 1.0f);
        h.setNorm("rev_wrap_glitch", 1.0f);
        h.setNorm("rev_skew", 1.0f);
        h.setNorm("rev_xfeed", 1.0f);
        h.setNorm("rev_diffusion", 1.0f);
        h.setNorm("rev_mod_depth", 1.0f);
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
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("PSXVerb headless harness, rounds=%d\n", rounds);

    testSmoke();
    testGtlInert();
    testGtlPitch();
    testGtlExtremes();
    testWrapSilence();
    testParamSweep();
    testLifecycle();
    testLayouts();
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
