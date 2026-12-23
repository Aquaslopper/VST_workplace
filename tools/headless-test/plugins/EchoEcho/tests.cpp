// Standalone pure-C++ ASan+UBSan DSP test suite for EchoEcho.
//
// EchoEcho keeps its engine in the JUCE-free header EchoEchoDSP.h (APVTS is
// only used by the thin PluginProcessor wrapper), so - like Prophet5 - this
// suite compiles and runs directly with g++, no JUCE checkout needed:
//
//   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -Wall -Wextra
//       -fsanitize=address,undefined -fno-sanitize-recover=all
//       -fsanitize=float-divide-by-zero
//       -Iplugins/EchoEcho/source
//       tools/headless-test/plugins/EchoEcho/tests.cpp
//       -o tools/headless-test/build/echoecho_dsp_test
//   tools/headless-test/build/echoecho_dsp_test 1

#include "EchoEchoDSP.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace
{
std::mt19937 rng { 0xEC41u };
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg)
{
    std::printf("  [note] %s\n", msg.c_str());
}

constexpr double kBound = 3.0;      // engine output bound for normal-range input
constexpr double kBoundHot = 4.1;   // input sanitiser clamps hostile samples to +/-4

struct Stats
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
    bool bounded = true;
};

// Process in <=512-sample blocks (a host would never hand over more than the
// prepared block size) and collect output statistics.
Stats processCapture(echo_echo::Engine<float>& engine, const echo_echo::Params& p,
                     const std::vector<float>& inL, const std::vector<float>& inR,
                     std::vector<float>* outLSink = nullptr, std::vector<float>* outRSink = nullptr,
                     double bound = kBound)
{
    Stats s;
    const int n = static_cast<int>(inL.size());
    std::vector<float> oL(static_cast<size_t>(n), 0.0f), oR(static_cast<size_t>(n), 0.0f);
    for (int off = 0; off < n; off += 512)
    {
        const int m = std::min(512, n - off);
        engine.process(p, inL.data() + off, inR.data() + off, oL.data() + off, oR.data() + off, m);
    }
    double sum = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double l = oL[static_cast<size_t>(i)];
        const double r = oR[static_cast<size_t>(i)];
        if (!std::isfinite(l) || !std::isfinite(r))
        {
            s.finite = false;
            continue;
        }
        const double pk = std::max(std::abs(l), std::abs(r));
        s.peak = std::max(s.peak, pk);
        if (pk > bound)
            s.bounded = false;
        sum += 0.5 * (l * l + r * r);
    }
    s.rms = n > 0 ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
    if (outLSink != nullptr) *outLSink = std::move(oL);
    if (outRSink != nullptr) *outRSink = std::move(oR);
    return s;
}

void checkStats(const Stats& s, const std::string& label, bool requireAudible = false,
                double bound = kBound)
{
    if (!s.finite)
        fail(label + ": non-finite output");
    if (!s.bounded)
        fail(label + ": output exceeded bound (peak=" + std::to_string(s.peak)
             + " bound=" + std::to_string(bound) + ")");
    if (requireAudible && s.rms < 1.0e-4)
        fail(label + ": unexpectedly silent (rms=" + std::to_string(s.rms) + ")");
}

std::vector<float> makeSilence(int n) { return std::vector<float>(static_cast<size_t>(n), 0.0f); }

std::vector<float> makeImpulse(int n, int at = 0, float amp = 1.0f)
{
    std::vector<float> v = makeSilence(n);
    if (at >= 0 && at < n)
        v[static_cast<size_t>(at)] = amp;
    return v;
}

std::vector<float> makeSine(int n, double freqHz, double sr, float amp = 1.0f)
{
    std::vector<float> v(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
        v[static_cast<size_t>(i)] = static_cast<float>(
            amp * std::sin(6.28318530717958647692 * freqHz * static_cast<double>(i) / sr));
    return v;
}

double windowRms(const std::vector<float>& v, int a, int b)
{
    a = std::max(0, a);
    b = std::min(static_cast<int>(v.size()), b);
    if (b <= a) return 0.0;
    double sum = 0.0;
    for (int i = a; i < b; ++i)
        sum += static_cast<double>(v[static_cast<size_t>(i)]) * v[static_cast<size_t>(i)];
    return std::sqrt(sum / static_cast<double>(b - a));
}

double windowPeak(const std::vector<float>& v, int a, int b)
{
    a = std::max(0, a);
    b = std::min(static_cast<int>(v.size()), b);
    double pk = 0.0;
    for (int i = a; i < b; ++i)
        pk = std::max(pk, std::abs(static_cast<double>(v[static_cast<size_t>(i)])));
    return pk;
}

int peakIndex(const std::vector<float>& v, int a, int b)
{
    a = std::max(0, a);
    b = std::min(static_cast<int>(v.size()), b);
    int best = -1;
    double pk = 0.0;
    for (int i = a; i < b; ++i)
    {
        const double m = std::abs(static_cast<double>(v[static_cast<size_t>(i)]));
        if (m > pk) { pk = m; best = i; }
    }
    return best;
}

echo_echo::Params baseParams(double sr)
{
    echo_echo::Params p;
    p.timeMs = 250.0;
    p.feedback = 0.5f;
    p.dryWet = 1.0f;      // wet-only: echoes are easy to measure
    p.filterFreqHz = 2000.0f;
    p.filterReso = 0.0f;
    p.drive = 0.0f;
    (void) sr;
    return p;
}

// Warm the control smoothers (20 ms knobs) with silence, then run `capture`
// samples of `input`. Returns captured output.
std::vector<float> warmupAndCapture(echo_echo::Engine<float>& engine, const echo_echo::Params& p,
                                     const std::vector<float>& input, int warmSamples, int captureSamples)
{
    const auto silence = makeSilence(warmSamples);
    processCapture(engine, p, silence, silence);
    std::vector<float> outL, outR;
    processCapture(engine, p, input, input, &outL, &outR);
    (void) captureSamples;
    return outL;
}

//==============================================================================
void testSmoke()
{
    std::printf("[test] smoke: default echo arrival, dry passthrough, sync math\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    engine.reset();

    // Default time = 250 ms -> single impulse echo at 12000 samples.
    {
        auto p = baseParams(sr);
        p.feedback = 0.0f;
        const auto out = warmupAndCapture(engine, p, makeImpulse(24000), 24000, 24000);
        const int at = peakIndex(out, 6000, 20000);
        if (at < 0 || std::abs(at - 12000) > 960) // +/-10 ms
            fail("smoke: default 250 ms echo arrived at " + std::to_string(at) + " (want ~12000)");
        const double pk = windowPeak(out, 12000 - 960, 12000 + 960);
        if (pk < 0.05)
            fail("smoke: echo too quiet pk=" + std::to_string(pk));
        note("default echo peak index=" + std::to_string(at) + " pk=" + std::to_string(pk));
    }

    // Dry passthrough: dryWet=0 must reproduce the input after smoothing settles.
    {
        engine.reset();
        auto p = baseParams(sr);
        p.dryWet = 0.0f;
        p.feedback = 0.0f;
        const auto in = makeSine(48000, 997.0, sr, 0.8f);
        std::vector<float> outL, outR;
        const auto s = processCapture(engine, p, in, in, &outL, &outR);
        checkStats(s, "smoke dry passthrough");
        double maxErr = 0.0;
        for (size_t i = 24000; i < in.size(); ++i)
            maxErr = std::max(maxErr, std::abs(static_cast<double>(in[i]) - outL[i]));
        if (maxErr > 1.0e-3)
            fail("smoke: dry passthrough error " + std::to_string(maxErr));
        note("dry passthrough maxErr=" + std::to_string(maxErr));
    }

    // Sync division helpers (the processor resolves Time via these at 120 bpm).
    {
        if (std::abs(echo_echo::divisionSeconds(10, 120.0) - 1.0) > 1.0e-12)
            fail("smoke: 1/2 note at 120 bpm must be 1.0 s");
        if (std::abs(echo_echo::divisionSeconds(0, 120.0) - 0.015625) > 1.0e-12)
            fail("smoke: 1/128 note at 120 bpm must be 0.015625 s");
        if (echo_echo::normalizedToDivision(0.0f) != 0
            || echo_echo::normalizedToDivision(1.0f) != 10
            || echo_echo::normalizedToDivision(0.5f) != 5
            || echo_echo::normalizedToDivision(std::numeric_limits<float>::quiet_NaN()) != 0)
            fail("smoke: normalizedToDivision mapping broken");
        if (echo_echo::kDivisionLabels.size() != 11u)
            fail("smoke: expected 11 sync division labels");
        note("sync math ok (1/2@120=" + std::to_string(echo_echo::divisionSeconds(10, 120.0)) + "s)");
    }

    // Hostile sample rates must stay finite (bufferSize derives from sr).
    for (double badSr : { 0.0, -44100.0, 1.0e300,
                          std::numeric_limits<double>::quiet_NaN(),
                          std::numeric_limits<double>::infinity() })
    {
        echo_echo::Engine<float> e2;
        e2.prepare(badSr, 512);
        e2.reset();
        const auto p = baseParams(sr);
        const auto in = makeSine(1024, 500.0, sr, 0.5f);
        checkStats(processCapture(e2, p, in, in), "smoke bad sr=" + std::to_string(badSr));
    }
}

//==============================================================================
void testEchoArrivalSync()
{
    std::printf("[test] sync echo arrival at 120 bpm for several divisions\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    for (int idx : { 0, 3, 5, 7, 10 })
    {
        engine.reset();
        const double sec = echo_echo::divisionSeconds(idx, 120.0);
        auto p = baseParams(sr);
        p.timeMs = sec * 1000.0;
        p.feedback = 0.0f;
        p.keepPitch = true;

        const auto silence = makeSilence(24000); // 0.5 s: let the 20 ms smoothers settle
        processCapture(engine, p, silence, silence);

        std::vector<float> outL, outR;
        const int capture = static_cast<int>(sec * sr) * 3 + 24000;
        const auto imp = makeImpulse(capture);
        const auto s = processCapture(engine, p, imp, imp, &outL, &outR);
        checkStats(s, "sync idx=" + std::to_string(idx), true);

        const int want = static_cast<int>(sec * sr);
        const int at = peakIndex(outL, std::max(0, want - 1920), want + 1920); // +/-20 ms
        if (at < 0)
            fail("sync idx=" + std::to_string(idx) + ": no echo near " + std::to_string(want));
        else if (std::abs(at - want) > 960)
            fail("sync idx=" + std::to_string(idx) + ": echo at " + std::to_string(at)
                 + " want " + std::to_string(want));
        note("division idx=" + std::to_string(idx) + " (" + echo_echo::kDivisionLabels[idx]
             + ") arrival=" + std::to_string(at) + "/" + std::to_string(want));
    }

    // The supported 20 BPM floor makes a half-note 6 s long; Time and
    // Offset R can both be set to that value, so the right echo must arrive
    // at 12 s rather than wrapping/clamping at a shorter buffer boundary.
    {
        constexpr double slowSr = 8000.0;
        echo_echo::Engine<float> slowEngine;
        slowEngine.prepare(slowSr, 512);
        auto p = baseParams(slowSr);
        p.timeMs = echo_echo::divisionSeconds(10, 20.0) * 1000.0;
        p.offsetMs = echo_echo::divisionSeconds(10, 20.0) * 1000.0;
        p.feedback = 0.0f;
        processCapture(slowEngine, p, makeSilence(4000), makeSilence(4000));

        std::vector<float> outL, outR;
        const auto impulse = makeImpulse(static_cast<int>(slowSr * 13.0));
        checkStats(processCapture(slowEngine, p, impulse, impulse, &outL, &outR),
                   "20 BPM max synced delay", true);
        const int wantL = static_cast<int>(slowSr * 6.0);
        const int wantR = static_cast<int>(slowSr * 12.0);
        const int atL = peakIndex(outL, wantL - 160, wantL + 160);
        const int atR = peakIndex(outR, wantR - 160, wantR + 160);
        if (atL < 0 || std::abs(atL - wantL) > 80)
            fail("20 BPM max sync: L arrival " + std::to_string(atL) + " want " + std::to_string(wantL));
        if (atR < 0 || std::abs(atR - wantR) > 80)
            fail("20 BPM max sync + Offset R: R arrival " + std::to_string(atR)
                 + " want " + std::to_string(wantR));
        note("20 BPM half-note + half-note offset: L/R=" + std::to_string(atL)
             + "/" + std::to_string(atR));
    }
}

//==============================================================================
void testFeedbackDecay()
{
    std::printf("[test] feedback decay: 50%% repeats shrink, 0%% gives one echo\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.5f;
        std::vector<float> outL, outR;
        processCapture(engine, p, makeSilence(24000), makeSilence(24000)); // settle
        const auto s = processCapture(engine, p, makeImpulse(60000), makeImpulse(60000),
                                      &outL, &outR);
        checkStats(s, "fb decay", true);
        const int d = 2400; // 50 ms @48k
        const double e1 = windowPeak(outL, d - 240, d + 240);
        const double e2 = windowPeak(outL, 2 * d - 240, 2 * d + 240);
        const double e3 = windowPeak(outL, 3 * d - 240, 3 * d + 240);
        if (!(e2 < e1 && e3 < e2))
            fail("fb decay: echoes not decreasing (e1=" + std::to_string(e1)
                 + " e2=" + std::to_string(e2) + " e3=" + std::to_string(e3));
        if (e2 > e1 * 0.85 || e3 > e1 * 0.5)
            fail("fb decay: decay too slow (e2/e1=" + std::to_string(e2 / std::max(1e-12, e1))
                 + " e3/e1=" + std::to_string(e3 / std::max(1e-12, e1)));
        note("echo peaks e1=" + std::to_string(e1) + " e2=" + std::to_string(e2)
             + " e3=" + std::to_string(e3));
    }

    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.0f;
        std::vector<float> outL, outR;
        processCapture(engine, p, makeSilence(24000), makeSilence(24000));
        processCapture(engine, p, makeImpulse(48000), makeImpulse(48000), &outL, &outR);
        const int d = 2400;
        const double e1 = windowPeak(outL, d - 240, d + 240);
        const double e5 = windowPeak(outL, 5 * d - 240, 5 * d + 240);
        if (e5 > e1 * 0.05)
            fail("fb=0 must produce a single echo (e5/e1=" + std::to_string(e5 / std::max(1e-12, e1)));
        note("fb=0 e1=" + std::to_string(e1) + " e5=" + std::to_string(e5));
    }

    // The bipolar Offset R adds to/subtracts from the right line's feedback
    // only; at +50%, R should repeat more strongly than L.
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.5f;
        p.feedbackOffsetR = 0.5f;
        std::vector<float> outL, outR;
        processCapture(engine, p, makeSilence(24000), makeSilence(24000));
        processCapture(engine, p, makeImpulse(30000), makeImpulse(30000), &outL, &outR);
        const int d = 2400;
        const double secondL = windowPeak(outL, 2 * d - 240, 2 * d + 240);
        const double secondR = windowPeak(outR, 2 * d - 240, 2 * d + 240);
        if (secondR < secondL * 1.5)
            fail("Feedback Offset R +50% should raise only R repeats (L/R="
                 + std::to_string(secondL) + "/" + std::to_string(secondR) + ")");
        note("feedback offset R: second-repeat L/R=" + std::to_string(secondL)
             + "/" + std::to_string(secondR));
    }
}

//==============================================================================
void testPingPong()
{
    std::printf("[test] ping-pong alternates L/R; pan picks the first side\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    auto echoes = [&](bool pingPong, float pan)
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.7f;
        p.pingPong = pingPong;
        p.pan = pan;
        std::vector<float> outL, outR;
        processCapture(engine, p, makeSilence(24000), makeSilence(24000));
        processCapture(engine, p, makeImpulse(30000), makeImpulse(30000), &outL, &outR);
        const int d = 2400;
        struct Echoes { double l1, r1, l2, r2; };
        return Echoes {
            windowPeak(outL, d - 240, d + 240),   windowPeak(outR, d - 240, d + 240),
            windowPeak(outL, 2 * d - 240, 2 * d + 240), windowPeak(outR, 2 * d - 240, 2 * d + 240)
        };
    };

    {
        const auto e = echoes(true, -1.0f); // first repeat hard left
        if (e.l1 < e.r1 * 4.0)
            fail("ping-pong pan=-1: first echo should be L-dominant (l1=" + std::to_string(e.l1)
                 + " r1=" + std::to_string(e.r1) + ")");
        if (e.r2 < e.l2 * 4.0)
            fail("ping-pong pan=-1: second echo should be R-dominant (l2=" + std::to_string(e.l2)
                 + " r2=" + std::to_string(e.r2) + ")");
        note("ping-pong L: e1 l/r=" + std::to_string(e.l1) + "/" + std::to_string(e.r1)
             + " e2 l/r=" + std::to_string(e.l2) + "/" + std::to_string(e.r2));
    }
    {
        const auto e = echoes(true, 1.0f); // mirrored
        if (e.r1 < e.l1 * 4.0)
            fail("ping-pong pan=+1: first echo should be R-dominant");
        if (e.l2 < e.r2 * 4.0)
            fail("ping-pong pan=+1: second echo should be L-dominant");
    }
    {
        const auto e = echoes(false, 0.0f); // normal stereo: both sides equal
        const double ratio = e.l1 / std::max(1e-12, e.r1);
        if (ratio < 0.5 || ratio > 2.0)
            fail("stereo echo should be balanced (l1/r1=" + std::to_string(ratio) + ")");
        note("stereo balance l1/r1=" + std::to_string(ratio));
    }
}

//==============================================================================
void testRollSustain()
{
    std::printf("[test] roll mode: input gate closes but repeats sustain at unity\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    engine.reset();

    auto p = baseParams(sr);
    p.mode = 2;              // Roll
    p.roll = 1.0f;
    p.timeMs = 100.0;
    p.feedback = 0.5f;       // roll lifts internal feedback to max(unity, 0.5)
    p.filterFreqHz = 2000.0f;

    const auto in = makeSine(static_cast<int>(sr * 5.0), 2000.0, sr, 1.0f);
    std::vector<float> outL, outR;
    const auto s = processCapture(engine, p, in, in, &outL, &outR);
    checkStats(s, "roll sustain", true);

    const double early = windowRms(outL, static_cast<int>(sr * 1.5), static_cast<int>(sr * 2.5));
    const double late = windowRms(outL, static_cast<int>(sr * 3.5), static_cast<int>(sr * 4.5));
    if (late < 1.0e-4)
        fail("roll: repeats died out (late rms=" + std::to_string(late) + ")");
    if (late < early * 0.5)
        fail("roll: repeats decaying (early=" + std::to_string(early)
             + " late=" + std::to_string(late) + ")");
    note("roll rms early=" + std::to_string(early) + " late=" + std::to_string(late));
}

//==============================================================================
void testTrigGate()
{
    std::printf("[test] triggered mode: Trig gates the delay input\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    engine.reset();

    auto p = baseParams(sr);
    p.mode = 1;              // Triggered
    p.timeMs = 50.0;
    p.feedback = 0.5f;

    const auto sine = makeSine(static_cast<int>(sr * 0.5), 2000.0, sr, 1.0f);
    const auto silence = makeSilence(static_cast<int>(sr * 0.5));
    std::vector<float> outL, outR;

    // Gate open: echoes build.
    p.trig = true;
    processCapture(engine, p, sine, sine, &outL, &outR);
    const double openRms = windowRms(outL, static_cast<int>(sr * 0.3), static_cast<int>(sr * 0.5));

    // Gate closed: existing echoes decay away (feedback 0.5 -> ~30 repeats to -60 dB).
    p.trig = false;
    processCapture(engine, p, silence, silence, &outL, &outR);
    const double closedRms = windowRms(outL, static_cast<int>(sr * 0.3), static_cast<int>(sr * 0.5));

    // Gate reopens: echoes return.
    p.trig = true;
    processCapture(engine, p, sine, sine, &outL, &outR);
    const double reopenRms = windowRms(outL, static_cast<int>(sr * 0.3), static_cast<int>(sr * 0.5));

    if (openRms < 1.0e-3)
        fail("trig: gate-open rms too low " + std::to_string(openRms));
    if (closedRms > openRms * 0.05)
        fail("trig: gate did not close (closed=" + std::to_string(closedRms)
             + " open=" + std::to_string(openRms) + ")");
    if (reopenRms < openRms * 0.5)
        fail("trig: gate reopen failed (reopen=" + std::to_string(reopenRms)
             + " open=" + std::to_string(openRms) + ")");
    note("trig rms open=" + std::to_string(openRms) + " closed=" + std::to_string(closedRms)
         + " reopen=" + std::to_string(reopenRms));
}

//==============================================================================
void testDriveBounded()
{
    std::printf("[test] drive: all four Color types stay bounded and audible\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    for (int type = 0; type <= 3; ++type)
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.drive = 1.0f;
        p.driveType = type;
        p.filterFreqHz = 1500.0f;
        const auto in = makeSine(static_cast<int>(sr), 1500.0, sr, 1.0f);
        const auto s = processCapture(engine, p, in, in);
        checkStats(s, "drive type=" + std::to_string(type), true);
        note("drive type=" + std::to_string(type) + " rms=" + std::to_string(s.rms)
             + " peak=" + std::to_string(s.peak));
    }

    // Hot input (sanitised to +/-4): still bounded by the sanitiser ceiling.
    engine.reset();
    auto p = baseParams(sr);
    p.drive = 1.0f;
    p.driveType = 3;
    p.dryWet = 0.0f;
    const auto hot = makeSine(static_cast<int>(sr * 0.5), 800.0, sr, 4.0f);
    checkStats(processCapture(engine, p, hot, hot, nullptr, nullptr, kBoundHot), "drive hot input", false, kBoundHot);

    // Drive is the amount of the selected algorithm. With it at zero, even
    // the LIM selection must be identical to a transparent zero-drive mode.
    auto renderDrive = [&](int type, float amount)
    {
        engine.reset();
        auto neutral = baseParams(sr);
        neutral.timeMs = 50.0;
        neutral.feedback = 0.0f;
        neutral.drive = amount;
        neutral.driveType = type;
        neutral.filterFreqHz = 2000.0f;
        const auto hotTone = makeSine(static_cast<int>(sr), 2000.0, sr, 2.0f);
        processCapture(engine, neutral, makeSilence(24000), makeSilence(24000));
        std::vector<float> outL, outR;
        processCapture(engine, neutral, hotTone, hotTone, &outL, &outR);
        return outL;
    };
    const auto limiterZero = renderDrive(0, 0.0f);
    const auto overdriveZero = renderDrive(1, 0.0f);
    const auto overdriveFull = renderDrive(1, 1.0f);
    double zeroDriveDifference = 0.0;
    double driveAmountDifference = 0.0;
    for (size_t i = 0; i < limiterZero.size(); ++i)
    {
        zeroDriveDifference = std::max(zeroDriveDifference,
            std::abs(static_cast<double>(limiterZero[i]) - overdriveZero[i]));
        driveAmountDifference = std::max(driveAmountDifference,
            std::abs(static_cast<double>(overdriveZero[i]) - overdriveFull[i]));
    }
    if (zeroDriveDifference > 1.0e-5)
        fail("drive=0 should bypass every Color algorithm (LIM/OVDR diff="
             + std::to_string(zeroDriveDifference) + ")");
    if (driveAmountDifference < 1.0e-3)
        fail("Drive should change the selected Color algorithm (diff="
             + std::to_string(driveAmountDifference) + ")");
}

//==============================================================================
void testDiffusionAndFilterControls()
{
    std::printf("[test] diffusion/filter controls: Amount, Spread, Freq, Reso\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    const auto impulse = makeImpulse(static_cast<int>(sr * 0.5));

    auto renderDiffusion = [&](bool enabled, float amount, float spread)
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.0f;
        p.diffusionOn = enabled;
        p.diffusionAmount = amount;
        p.diffusionSpread = spread;
        processCapture(engine, p, makeSilence(24000), makeSilence(24000));
        std::vector<float> outL, outR;
        processCapture(engine, p, impulse, impulse, &outL, &outR);
        return outL;
    };

    const auto diffusionOff = renderDiffusion(false, 1.0f, 0.5f);
    const auto zeroAmountOn = renderDiffusion(true, 0.0f, 0.5f);
    const auto amountLow = renderDiffusion(true, 1.0f, 0.0f);
    const auto amountHigh = renderDiffusion(true, 1.0f, 1.0f);
    double zeroAmountDifference = 0.0;
    double amountDifference = 0.0;
    double spreadDifference = 0.0;
    for (size_t i = 0; i < impulse.size(); ++i)
    {
        zeroAmountDifference = std::max(zeroAmountDifference,
            std::abs(static_cast<double>(diffusionOff[i]) - zeroAmountOn[i]));
        amountDifference = std::max(amountDifference,
            std::abs(static_cast<double>(zeroAmountOn[i]) - amountLow[i]));
        spreadDifference = std::max(spreadDifference,
            std::abs(static_cast<double>(amountLow[i]) - amountHigh[i]));
    }
    if (zeroAmountDifference > 1.0e-6)
        fail("Diffusion Amount=0 should be transparent (diff=" + std::to_string(zeroAmountDifference) + ")");
    if (amountDifference < 1.0e-3)
        fail("Diffusion Amount should introduce smear (diff=" + std::to_string(amountDifference) + ")");
    if (spreadDifference < 1.0e-3)
        fail("Diffusion Spread should change the smear timing (diff=" + std::to_string(spreadDifference) + ")");

    auto renderFilter = [&](float cutoff, float reso)
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.0f;
        p.filterFreqHz = cutoff;
        p.filterReso = reso;
        const auto tone = makeSine(static_cast<int>(sr * 1.5), 800.0, sr, 0.7f);
        processCapture(engine, p, makeSilence(24000), makeSilence(24000));
        std::vector<float> outL, outR;
        processCapture(engine, p, tone, tone, &outL, &outR);
        return windowRms(outL, static_cast<int>(sr * 0.5), static_cast<int>(sr * 1.4));
    };
    const double centered = renderFilter(800.0f, 0.0f);
    const double highCutoff = renderFilter(4000.0f, 0.0f);
    const double highReso = renderFilter(1000.0f, 1.0f);
    const double lowReso = renderFilter(1000.0f, 0.0f);
    if (std::abs(centered - highCutoff) < 1.0e-3)
        fail("Filter Freq should move the bandpass center (rms=" + std::to_string(centered)
             + "/" + std::to_string(highCutoff) + ")");
    if (std::abs(highReso - lowReso) < 1.0e-3)
        fail("Filter Reso should alter the bandpass resonance (rms=" + std::to_string(lowReso)
             + "/" + std::to_string(highReso) + ")");
}

//==============================================================================
void testFilterSelfOsc()
{
    std::printf("[test] filter: Q map bounded (no self-oscillation at reso=1)\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    engine.reset();

    auto p = baseParams(sr);
    p.timeMs = 50.0;
    p.feedback = 0.0f;
    p.filterFreqHz = 1000.0f;
    p.filterReso = 1.0f;     // Q = 8.0 (repository-safe cap)
    p.drive = 0.0f;

    std::vector<float> outL, outR;
    processCapture(engine, p, makeSilence(24000), makeSilence(24000));
    const auto s = processCapture(engine, p, makeImpulse(static_cast<int>(sr * 3)),
                                  makeImpulse(static_cast<int>(sr * 3)), &outL, &outR);
    checkStats(s, "filter self-osc");
    const double tail = windowPeak(outL, static_cast<int>(sr * 2.5), static_cast<int>(sr * 3.0));
    if (tail > 1.0e-3)
        fail("filter: resonant tail did not decay (tailPk=" + std::to_string(tail) + ")");
    note("reso=1 tail peak=" + std::to_string(tail));
}

//==============================================================================
void testModulation()
{
    std::printf("[test] modulation: LFO / wobble / env measurably change the wet path\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    auto captureWith = [&](float lfo, float wobble, float env) -> std::vector<float>
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 100.0;
        p.feedback = 0.6f;
        p.lfoAmount = lfo;
        p.lfoRateHz = 5.0f;
        p.wobble = wobble;
        p.env = env;
        const auto in = makeSine(static_cast<int>(sr * 3.0), 2000.0, sr, 1.0f);
        std::vector<float> outL, outR;
        const auto s = processCapture(engine, p, in, in, &outL, &outR);
        checkStats(s, "mod lfo=" + std::to_string(lfo) + " wobble=" + std::to_string(wobble)
                     + " env=" + std::to_string(env), true);
        return outL;
    };

    const auto ref = captureWith(0.0f, 0.0f, 0.0f);
    const auto lfo = captureWith(1.0f, 0.0f, 0.0f);
    const auto wob = captureWith(0.0f, 1.0f, 0.0f);
    const auto env = captureWith(0.0f, 0.0f, 1.0f);

    auto diff = [](const std::vector<float>& a, const std::vector<float>& b)
    {
        double acc = 0.0;
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = n / 2; i < n; ++i) // second half: modulation has settled in
            acc += std::abs(static_cast<double>(a[i]) - b[i]);
        return acc / static_cast<double>(n - n / 2);
    };

    const double dLfo = diff(ref, lfo);
    const double dWob = diff(ref, wob);
    const double dEnv = diff(ref, env);
    if (dLfo < 1.0e-3) fail("modulation: LFO had no effect (diff=" + std::to_string(dLfo) + ")");
    if (dWob < 1.0e-4) fail("modulation: wobble had no effect (diff=" + std::to_string(dWob) + ")");
    if (dEnv < 1.0e-4) fail("modulation: env had no effect (diff=" + std::to_string(dEnv) + ")");
    note("mod mean|diff| lfo=" + std::to_string(dLfo) + " wobble=" + std::to_string(dWob)
         + " env=" + std::to_string(dEnv));
}

//==============================================================================
void testDucking()
{
    std::printf("[test] ducking: wet is attenuated under sustained input, recovers after\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    auto run = [&](float ducking, const std::vector<float>& in) -> std::vector<float>
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.8f;
        p.ducking = ducking;
        std::vector<float> outL, outR;
        const auto s = processCapture(engine, p, in, in, &outL, &outR);
        checkStats(s, "ducking=" + std::to_string(ducking), true);
        return outL;
    };

    const int n = static_cast<int>(sr * 2.5);
    auto in = makeSine(n, 2000.0, sr, 1.0f);
    for (size_t i = static_cast<size_t>(sr * 1.5); i < in.size(); ++i)
        in[i] = 0.0f; // burst then silence

    const auto open = run(0.0f, in);
    const auto ducked = run(1.0f, in);

    const double openMid = windowRms(open, static_cast<int>(sr * 1.0), static_cast<int>(sr * 1.4));
    const double duckMid = windowRms(ducked, static_cast<int>(sr * 1.0), static_cast<int>(sr * 1.4));
    const double duckTail = windowRms(ducked, static_cast<int>(sr * 2.0), static_cast<int>(sr * 2.4));

    if (duckMid > openMid * 0.5)
        fail("ducking: wet not attenuated under input (duck=" + std::to_string(duckMid)
             + " open=" + std::to_string(openMid) + ")");
    if (duckTail < 1.0e-4)
        fail("ducking: wet did not recover after input stopped (tail=" + std::to_string(duckTail) + ")");
    note("duck rms mid open=" + std::to_string(openMid) + " ducked=" + std::to_string(duckMid)
         + " tail=" + std::to_string(duckTail));
}

//==============================================================================
void testKeepPitch()
{
    std::printf("[test] keep-pitch: time jumps land on the new delay time (both modes)\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);

    for (bool keep : { true, false })
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 50.0;
        p.feedback = 0.0f;
        p.keepPitch = keep;
        processCapture(engine, p, makeSilence(24000), makeSilence(24000)); // settle at 50 ms

        p.timeMs = 300.0;                                                 // jump
        processCapture(engine, p, makeSilence(28800), makeSilence(28800)); // 0.6 s: xfade/glide done

        std::vector<float> outL, outR;
        const auto s = processCapture(engine, p, makeImpulse(48000), makeImpulse(48000),
                                      &outL, &outR);
        checkStats(s, std::string("keepPitch=") + (keep ? "true" : "false"), true);
        const int want = static_cast<int>(0.300 * sr);
        const int at = peakIndex(outL, want - 1920, want + 1920);
        if (at < 0 || std::abs(at - want) > 960)
            fail(std::string("keepPitch=") + (keep ? "true" : "false")
                 + ": echo did not land at 300 ms (at=" + std::to_string(at) + ")");
        note(std::string("keepPitch=") + (keep ? "true" : "false") + " arrival=" + std::to_string(at));
    }
}

//==============================================================================
void testParamExtremes()
{
    std::printf("[test] parameter extremes: every Params field at min/max\n");
    constexpr double sr = 48000.0;
    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    const auto in = makeSine(4096, 1200.0, sr, 1.0f);

    auto sweepFloat = [&](const char* name, auto field, auto lo, auto hi)
    {
        using T = std::decay_t<decltype(lo)>;
        for (T v : { lo, hi })
        {
            engine.reset();
            auto p = baseParams(sr);
            p.*field = v;
            checkStats(processCapture(engine, p, in, in),
                       std::string("sweep ") + name + "=" + std::to_string(v), true);
        }
    };
    auto sweepBool = [&](const char* name, bool echo_echo::Params::* field)
    {
        for (bool v : { false, true })
        {
            engine.reset();
            auto p = baseParams(sr);
            p.*field = v;
            checkStats(processCapture(engine, p, in, in),
                       std::string("sweep ") + name + "=" + (v ? "true" : "false"), true);
        }
    };

    sweepFloat("timeMs",           &echo_echo::Params::timeMs,           1.0f, 6000.0f);
    sweepFloat("offsetMs",         &echo_echo::Params::offsetMs,         0.0f, 6000.0f);
    sweepFloat("roll",             &echo_echo::Params::roll,             0.0f, 1.0f);
    sweepFloat("pan",              &echo_echo::Params::pan,              -1.0f, 1.0f);
    sweepFloat("feedback",         &echo_echo::Params::feedback,         0.0f, 2.0f);
    sweepFloat("feedbackOffsetR",  &echo_echo::Params::feedbackOffsetR,  -1.0f, 1.0f);
    sweepFloat("diffusionSpread",  &echo_echo::Params::diffusionSpread,  0.0f, 1.0f);
    sweepFloat("diffusionAmount",  &echo_echo::Params::diffusionAmount,  0.0f, 1.0f);
    sweepFloat("drive",            &echo_echo::Params::drive,            0.0f, 1.0f);
    sweepFloat("filterFreqHz",     &echo_echo::Params::filterFreqHz,     20.0f, 20000.0f);
    sweepFloat("filterReso",       &echo_echo::Params::filterReso,       0.0f, 1.0f);
    sweepFloat("env",              &echo_echo::Params::env,              -1.0f, 1.0f);
    sweepFloat("wobble",           &echo_echo::Params::wobble,           0.0f, 1.0f);
    sweepFloat("lfoRateHz",        &echo_echo::Params::lfoRateHz,        0.02f, 20.0f);
    sweepFloat("lfoAmount",        &echo_echo::Params::lfoAmount,        0.0f, 1.0f);
    sweepFloat("dryWet",           &echo_echo::Params::dryWet,           0.0f, 1.0f);
    sweepFloat("ducking",          &echo_echo::Params::ducking,          0.0f, 1.0f);

    sweepBool("trig",              &echo_echo::Params::trig);
    sweepBool("keepPitch",         &echo_echo::Params::keepPitch);
    sweepBool("pingPong",          &echo_echo::Params::pingPong);
    sweepBool("diffusionOn",       &echo_echo::Params::diffusionOn);

    for (int mode : { 0, 1, 2 })
        for (bool trig : { false, true })
        {
            engine.reset();
            auto p = baseParams(sr);
            p.mode = mode;
            p.trig = trig;
            checkStats(processCapture(engine, p, in, in),
                       "sweep mode=" + std::to_string(mode) + " trig=" + std::to_string(trig), true);
        }

    for (int type = 0; type <= 3; ++type)
    {
        engine.reset();
        auto p = baseParams(sr);
        p.drive = 1.0f;
        p.driveType = type;
        checkStats(processCapture(engine, p, in, in), "sweep driveType=" + std::to_string(type), true);
    }

    // All-max stress: everything hot at once for a longer stretch.
    {
        engine.reset();
        echo_echo::Params p;
        p.mode = 2; p.trig = true; p.roll = 1.0f;
        p.timeMs = 1.0f; p.offsetMs = 6000.0f;
        p.keepPitch = false; p.pingPong = true; p.pan = 1.0f;
        p.feedback = 2.0f; p.feedbackOffsetR = 1.0f;
        p.diffusionOn = true; p.diffusionSpread = 1.0f; p.diffusionAmount = 1.0f;
        p.drive = 1.0f; p.driveType = 3;
        p.filterFreqHz = 20000.0f; p.filterReso = 1.0f;
        p.env = 1.0f; p.wobble = 1.0f; p.lfoRateHz = 20.0f; p.lfoAmount = 1.0f;
        p.dryWet = 1.0f; p.ducking = 1.0f;
        const auto big = makeSine(static_cast<int>(sr * 2.0), 1500.0, sr, 1.0f);
        checkStats(processCapture(engine, p, big, big), "all-max stress");
        note("all-max stress done");
    }
}

//==============================================================================
void testHostileInputs()
{
    std::printf("[test] hostile inputs: NaN/Inf params and samples, absurd values\n");
    constexpr double sr = 48000.0;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    echo_echo::Engine<float> engine;
    engine.prepare(sr, 512);
    const auto in = makeSine(4096, 997.0, sr, 1.0f);

    for (float bad : { nan, inf, -inf, 1.0e30f, -1.0e30f })
    {
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = bad;
        p.offsetMs = bad;
        p.roll = bad;
        p.pan = bad;
        p.feedback = bad;
        p.feedbackOffsetR = bad;
        p.diffusionSpread = bad;
        p.diffusionAmount = bad;
        p.drive = bad;
        p.filterFreqHz = bad;
        p.filterReso = bad;
        p.env = bad;
        p.wobble = bad;
        p.lfoRateHz = bad;
        p.lfoAmount = bad;
        p.dryWet = bad;
        p.ducking = bad;
        p.mode = (bad == inf) ? 99 : -7;
        p.driveType = (bad == inf) ? -4 : 11;
        checkStats(processCapture(engine, p, in, in),
                   "hostile param=" + std::to_string(bad), true);
    }

    // Hostile samples: NaN -> silent, +/-inf -> sanitised to +/-4.
    {
        engine.reset();
        auto p = baseParams(sr);
        p.dryWet = 0.0f;
        std::vector<float> nans(4096, nan);
        checkStats(processCapture(engine, p, nans, nans), "hostile samples NaN", false, kBound);
    }
    {
        engine.reset();
        auto p = baseParams(sr);
        p.dryWet = 0.0f;
        std::vector<float> infs(4096, inf);
        checkStats(processCapture(engine, p, infs, infs, nullptr, nullptr, kBoundHot), "hostile samples +inf", false, kBoundHot);
        engine.reset();
        std::vector<float> minus(4096, -inf);
        checkStats(processCapture(engine, p, minus, minus, nullptr, nullptr, kBoundHot), "hostile samples -inf", false, kBoundHot);
    }
    {
        engine.reset();
        auto p = baseParams(sr);
        p.dryWet = 0.5f;
        std::vector<float> mix(4096);
        for (size_t i = 0; i < mix.size(); ++i)
            mix[i] = (i % 3 == 0) ? nan : ((i % 3 == 1) ? inf : 1.0e30f);
        checkStats(processCapture(engine, p, mix, mix, nullptr, nullptr, kBoundHot), "hostile samples mixed", false, kBoundHot);
    }

    // Null/invalid process calls must be no-ops, not crashes.
    {
        engine.reset();
        auto p = baseParams(sr);
        engine.process(p, nullptr, nullptr, nullptr, nullptr, 1024);
        std::vector<float> a(16, 0.0f), b(16, 0.0f);
        engine.process(p, a.data(), b.data(), a.data(), b.data(), 0);
        engine.process(p, a.data(), b.data(), a.data(), b.data(), -5);
        checkStats(processCapture(engine, p, in, in), "after invalid process calls", true);
    }
}

//==============================================================================
void testLifecycle()
{
    std::printf("[test] lifecycle: multi-rate prepare/reset/re-prepare churn\n");
    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    echo_echo::Engine<float> engine;

    for (double sr : rates)
    {
        engine.prepare(sr, 512);
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 120.0;
        const auto in = makeSine(4096, 1000.0, sr, 1.0f);
        checkStats(processCapture(engine, p, in, in), "lifecycle sr=" + std::to_string(sr), true);

        // Impulse at this rate: arrival must track timeMs.
        engine.reset();
        std::vector<float> outL, outR;
        processCapture(engine, p, makeSilence(static_cast<int>(sr * 0.5)),
                       makeSilence(static_cast<int>(sr * 0.5)));
        const auto imp = makeImpulse(static_cast<int>(sr * 0.5));
        processCapture(engine, p, imp, imp, &outL, &outR);
        const int want = static_cast<int>(0.120 * sr);
        const int at = peakIndex(outL, std::max(0, want - static_cast<int>(0.02 * sr)),
                                 want + static_cast<int>(0.02 * sr));
        if (at < 0 || std::abs(at - want) > static_cast<int>(0.02 * sr))
            fail("lifecycle sr=" + std::to_string(sr) + ": arrival " + std::to_string(at)
                 + " want " + std::to_string(want));
    }

    // Re-prepare churn on one instance (host style: rate changes, block changes).
    for (int i = 0; i < 8; ++i)
    {
        engine.prepare(rates[i % 6], 64 + i * 128);
        engine.reset();
        auto p = baseParams(rates[i % 6]);
        const auto in = makeSine(1024, 700.0 + 100.0 * i, rates[i % 6], 0.9f);
        checkStats(processCapture(engine, p, in, in), "churn i=" + std::to_string(i), true);
    }
    note("lifecycle churn ok");
}

//==============================================================================
void testLongRun()
{
    std::printf("[test] long-run stability: feedback 1.5 + drive for 2 s per rate\n");
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        echo_echo::Engine<float> engine;
        engine.prepare(sr, 512);
        engine.reset();
        auto p = baseParams(sr);
        p.timeMs = 40.0;
        p.feedback = 1.5f;
        p.drive = 1.0f;
        p.driveType = 2;
        p.diffusionOn = true;
        p.filterReso = 0.8f;
        p.dryWet = 0.5f;

        const int n = static_cast<int>(sr * 2.0);
        auto in = makeSine(n, 1400.0, sr, 1.0f);
        for (int i = 0; i < n; i += 977) // sprinkle impulses
            in[static_cast<size_t>(i)] += (i % 2 == 0 ? 1.0f : -1.0f);

        std::vector<float> outL, outR;
        const auto s = processCapture(engine, p, in, in, &outL, &outR);
        checkStats(s, "longrun sr=" + std::to_string(sr));

        const double earlyPk = windowPeak(outL, static_cast<int>(sr * 0.5), static_cast<int>(sr * 1.0));
        const double latePk = windowPeak(outL, static_cast<int>(sr * 1.5), static_cast<int>(sr * 2.0));
        if (latePk > earlyPk * 2.0 + 0.5)
            fail("longrun sr=" + std::to_string(sr) + ": output growing (early=" +
                 std::to_string(earlyPk) + " late=" + std::to_string(latePk));
        note("longrun sr=" + std::to_string(sr) + " earlyPk=" + std::to_string(earlyPk)
             + " latePk=" + std::to_string(latePk));
    }
}

//==============================================================================
void testFuzz(unsigned seed, int iterations)
{
    std::printf("[test] fuzz seed=%u iterations=%d\n", seed, iterations);
    rng.seed(seed);
    echo_echo::Engine<float> engine;
    engine.prepare(44100.0, 512);

    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::uniform_real_distribution<float> sineFreq(50.0f, 6000.0f);
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> eventDist(0, 99);
    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };

    echo_echo::Params p = baseParams(44100.0);
    double peakFirst = 0.0, peakLast = 0.0;
    const int quarter = std::max(1, iterations / 4);

    for (int it = 0; it < iterations; ++it)
    {
        p.mode = eventDist(rng) % 3;
        p.trig = (eventDist(rng) & 1) != 0;
        p.roll = u01(rng);
        p.timeMs = 1.0 + u01(rng) * 999.0;
        p.offsetMs = u01(rng) * 1000.0;
        p.keepPitch = (eventDist(rng) & 1) != 0;
        p.pingPong = (eventDist(rng) & 1) != 0;
        p.pan = u01(rng) * 2.0f - 1.0f;
        p.feedback = u01(rng) * 2.0f;
        p.feedbackOffsetR = u01(rng) * 2.0f - 1.0f;
        p.diffusionOn = (eventDist(rng) & 1) != 0;
        p.diffusionSpread = u01(rng);
        p.diffusionAmount = u01(rng);
        p.drive = u01(rng);
        p.driveType = eventDist(rng) % 4;
        p.filterFreqHz = 20.0f + u01(rng) * 8000.0f;
        p.filterReso = u01(rng);
        p.env = u01(rng) * 2.0f - 1.0f;
        p.wobble = u01(rng);
        p.lfoRateHz = 0.02f + u01(rng) * 19.98f;
        p.lfoAmount = u01(rng);
        p.dryWet = u01(rng);
        p.ducking = u01(rng);
        if (eventDist(rng) < 3) // occasional hostile value: sanitiser must hold
        {
            const float bad = (eventDist(rng) & 1) ? std::numeric_limits<float>::quiet_NaN()
                                                   : 1.0e30f;
            p.feedback = bad;
            p.filterFreqHz = bad;
        }

        const int n = blockDist(rng);
        std::vector<float> inL(static_cast<size_t>(n)), inR(static_cast<size_t>(n));
        const double f = sineFreq(rng);
        const double srNow = rates[eventDist(rng) % 6];
        for (int i = 0; i < n; ++i)
        {
            const float v = static_cast<float>(std::sin(6.28318530717958647692 * f * i / srNow));
            inL[static_cast<size_t>(i)] = v;
            inR[static_cast<size_t>(i)] = (eventDist(rng) & 1) ? v : -v;
            if (eventDist(rng) < 2)
                inL[static_cast<size_t>(i)] = std::numeric_limits<float>::quiet_NaN();
        }

        const auto s = processCapture(engine, p, inL, inR);
        if (!s.finite || !s.bounded)
        {
            fail("fuzz it=" + std::to_string(it) + ": invalid output (finite="
                 + std::to_string(s.finite) + " bounded=" + std::to_string(s.bounded)
                 + " peak=" + std::to_string(s.peak) + ")");
            break;
        }
        if (it < quarter)
            peakFirst = std::max(peakFirst, s.peak);
        if (it >= iterations - quarter)
            peakLast = std::max(peakLast, s.peak);

        const int ev = eventDist(rng);
        if (ev == 98)
            engine.reset();
        else if (ev == 99)
            engine.prepare(rates[eventDist(rng) % 6], 512);
    }

    if (peakLast > peakFirst + 1.0)
        fail("fuzz: output growing over time (first=" + std::to_string(peakFirst)
             + " last=" + std::to_string(peakLast) + ")");
    note("fuzz peak first=" + std::to_string(peakFirst) + " last=" + std::to_string(peakLast));
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("EchoEcho pure-DSP ASan+UBSan suite, rounds=%d\n", rounds);

    testSmoke();
    testEchoArrivalSync();
    testFeedbackDecay();
    testPingPong();
    testRollSustain();
    testTrigGate();
    testDriveBounded();
    testDiffusionAndFilterControls();
    testFilterSelfOsc();
    testModulation();
    testDucking();
    testKeepPitch();
    testParamExtremes();
    testHostileInputs();
    testLifecycle();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
        testFuzz(1000u + static_cast<unsigned>(r) * 17u, 2000);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
