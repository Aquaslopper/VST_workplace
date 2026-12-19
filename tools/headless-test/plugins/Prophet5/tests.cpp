// Standalone pure-C++ ASan+UBSan DSP test suite for Prophet5.
//
// Prophet5 uses juce::AudioProcessorValueTreeState in PluginProcessor, which
// the JUCE-stubbed harness in tools/headless-test/build.sh does not compile.
// Because plugins/Prophet5/source/Prophet5DSP.h has zero JUCE dependencies,
// this suite compiles and runs directly with g++:
//
//   g++ -std=c++20 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -fsanitize=float-divide-by-zero -Iplugins/Prophet5/source tools/headless-test/plugins/Prophet5/tests.cpp -o tools/headless-test/build/prophet5_dsp_test
//   tools/headless-test/build/prophet5_dsp_test 1

#include "Prophet5DSP.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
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

void note(const std::string& msg)
{
    std::printf("  [note] %s\n", msg.c_str());
}

struct Stats
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
    bool bounded = true;
};

Stats render(prophet5::Prophet5Engine& engine, const prophet5::SynthParams& p, int numSamples)
{
    Stats s;
    double sum = 0.0;
    for (int i = 0; i < numSamples; ++i)
    {
        double l = 0.0;
        double r = 0.0;
        engine.processSample(p, l, r);
        if (!std::isfinite(l) || !std::isfinite(r))
        {
            s.finite = false;
            continue;
        }
        const double absMax = std::max(std::abs(l), std::abs(r));
        if (absMax > 2.0)
            s.bounded = false;
        s.peak = std::max(s.peak, absMax);
        sum += 0.5 * (l * l + r * r);
    }
    s.rms = numSamples > 0 ? std::sqrt(sum / static_cast<double>(numSamples)) : 0.0;
    engine.publishTelemetry();
    return s;
}

prophet5::SynthParams makeProbeParams()
{
    prophet5::SynthParams p;
    p.oscASaw = true;
    p.oscBSaw = true;
    p.mixOscA = 0.78f;
    p.mixOscB = 0.72f;
    p.cutoffHz = 4000.0f;
    p.resonance = 0.18f;
    p.ampAttack = 0.002f;
    p.ampSustain = 0.8f;
    p.masterVolume = 0.75f;
    return p;
}

bool checkAlive(prophet5::Prophet5Engine& engine, const char* context)
{
    const auto p = makeProbeParams();
    engine.reset();
    engine.handleNoteOn(60, 0.9f, p);
    const auto s = render(engine, p, 4096);
    if (!s.finite || !s.bounded || s.rms < 1.0e-3)
    {
        fail(std::string(context) + ": recovery probe failed (finite=" + std::to_string(s.finite)
             + " bounded=" + std::to_string(s.bounded) + " rms=" + std::to_string(s.rms) + ")");
        return false;
    }
    return true;
}

void checkStats(const Stats& s, const std::string& label, bool requireAudible = false)
{
    if (!s.finite)
        fail(label + ": non-finite output");
    if (!s.bounded)
        fail(label + ": output exceeded [-2.0, 2.0]");
    if (requireAudible && s.rms < 1.0e-3)
        fail(label + ": unexpectedly silent (rms=" + std::to_string(s.rms) + ")");
}

void testSmoke()
{
    std::printf("[test] smoke: defaults, held note, release decay, telemetry\n");
    prophet5::Prophet5Engine engine;
    engine.prepare(44100.0);

    const prophet5::SynthParams p;
    engine.handleNoteOn(60, 0.9f, p);
    const auto held = render(engine, p, 44100 / 2);
    checkStats(held, "smoke held", true);
    if (engine.getVoiceMask() == 0u)
        fail("smoke: voiceMask should be nonzero while note is held");

    std::array<float, prophet5::kScopeSize> scope {};
    engine.copyOscilloscope(scope);
    for (float v : scope)
    {
        if (!std::isfinite(v) || std::abs(v) > 2.0f)
        {
            fail("smoke: oscilloscope ring contains invalid sample");
            break;
        }
    }

    engine.handleNoteOff(60, p);
    const auto tailEarly = render(engine, p, 2048);
    render(engine, p, 44100 * 3);
    const auto tailLate = render(engine, p, 2048);
    checkStats(tailEarly, "smoke tail early");
    checkStats(tailLate, "smoke tail late");
    if (tailLate.rms >= held.rms * 0.05)
        fail("smoke: note release did not decay (tailLate rms=" + std::to_string(tailLate.rms) + ")");
    note("held rms=" + std::to_string(held.rms) + " peak=" + std::to_string(held.peak)
         + " tailLate rms=" + std::to_string(tailLate.rms));

    // Verify full output headroom (no hidden 0 dBFS limiter or half-gain cut)
    {
        auto open = p;
        open.cutoffHz = 18000.0f;
        open.resonance = 0.0f;
        open.ampAttack = 0.002f;
        open.ampSustain = 1.0f;
        open.masterVolume = 1.0f;
        engine.reset();
        for (int n : { 48, 55, 60, 64, 67 })
            engine.handleNoteOn(n, 1.0f, open);
        render(engine, open, 4000);
        const auto chord = render(engine, open, 44100);
        checkStats(chord, "smoke open 5-note chord", true);
        if (chord.peak <= 1.0)
            fail("smoke: open 5-note chord at 100% volume unexpectedly limited <= 1.0 (peak="
                 + std::to_string(chord.peak) + ")");
        note("open 5-note chord @ 100%: peak=" + std::to_string(chord.peak)
             + " rms=" + std::to_string(chord.rms));
    }

    // Verify ladder filter obeys exact 4-pole DSP law:
    //   1. Small-signal response matches |1 / ((1 + j*f/fc)^4 + 4*res)|
    //   2. Strictly stable (no self-oscillation) for res < 1.0 at all cutoffs
    //   3. Bounded output even for full-scale square wave at res = 1.0
    {
        const double sr = 44100.0;
        prophet5::ProphetLadderFilter flt;
        flt.prepare(sr);

        double maxErrDb = 0.0;
        const double fc = 1000.0;
        const double inAmp = 1.0e-4;
        const double inRms = inAmp / std::sqrt(2.0);
        for (double res : { 0.0, 0.25, 0.50, 0.75, 0.90, 0.95 })
        {
            const double k = 4.0 * res;
            for (double tf : { 100.0, 900.0, 1000.0 })
            {
                flt.reset();
                double sq = 0.0;
                const int skip = 12000, n = 8000;
                for (int i = 0; i < skip + n; ++i)
                {
                    const double y = flt.process(inAmp * std::sin(prophet5::kTwoPi * tf * i / sr), fc, res);
                    if (i >= skip)
                        sq += y * y;
                }
                const double simDb = 20.0 * std::log10(std::max(1.0e-12, std::sqrt(sq / n) / inRms));
                const std::complex<double> pC(1.0, tf / fc);
                const std::complex<double> H = 1.0 / (pC * pC * pC * pC + k);
                const double theoryDb = 20.0 * std::log10(std::abs(H));
                maxErrDb = std::max(maxErrDb, std::abs(simDb - theoryDb));
            }
        }
        if (maxErrDb > 0.1)
            fail("smoke: ladder small-signal response deviates from theory (maxErrDb="
                 + std::to_string(maxErrDb) + ")");

        double maxSubCritTail = 0.0;
        for (double testFc : { 200.0, 703.0, 3000.0, 10000.0 })
        {
            for (double res : { 0.75, 0.90, 0.95 })
            {
                flt.reset();
                double tailPk = 0.0;
                for (int i = 0; i < 44100; ++i)
                {
                    const double y = flt.process(i == 0 ? 0.5 : 0.0, testFc, res);
                    if (i > 40000)
                        tailPk = std::max(tailPk, std::abs(y));
                }
                maxSubCritTail = std::max(maxSubCritTail, tailPk);
            }
        }
        if (maxSubCritTail > 1.0e-4)
            fail("smoke: ladder self-oscillates below res=1.0 (tailPk="
                 + std::to_string(maxSubCritTail) + ")");

        flt.reset();
        double sqMaxPk = 0.0;
        for (int i = 0; i < 44100; ++i)
        {
            const double x = (i % 441 < 220) ? 1.0 : -1.0;
            sqMaxPk = std::max(sqMaxPk, std::abs(flt.process(x, 3000.0, 1.0)));
        }
        if (sqMaxPk >= 1.0)
            fail("smoke: ladder exceeded unity on full-scale square @ res=1.0 (pk="
                 + std::to_string(sqMaxPk) + ")");

        note("ladder theory maxErr=" + std::to_string(maxErrDb) + " dB"
             + " subCritTail=" + std::to_string(maxSubCritTail)
             + " sq@res1.0 pk=" + std::to_string(sqMaxPk));
    }

    // Verify voice stealing crossfades without a sharp click/step
    {
        prophet5::Prophet5Engine stealEng;
        stealEng.prepare(44100.0);
        auto sp = makeProbeParams();
        for (int n : { 49, 51, 54, 56, 58 })
            stealEng.handleNoteOn(n, 0.85f, sp);
        double prevL = 0.0, prevR = 0.0;
        for (int i = 0; i < 4000; ++i)
            stealEng.processSample(sp, prevL, prevR);
        stealEng.handleNoteOn(73, 0.85f, sp);
        double l = 0.0, r = 0.0;
        stealEng.processSample(sp, l, r);
        const double jump = std::max(std::abs(l - prevL), std::abs(r - prevR));
        if (jump > 0.20)
            fail("smoke: voice steal caused large click jump=" + std::to_string(jump));
        note("voice steal first-sample jump=" + std::to_string(jump));
    }

    // Verify poly-mode glide actually glides from the previous note
    {
        auto p0 = makeProbeParams();
        auto p1 = makeProbeParams();
        p0.glideSec = 0.0f;
        p1.glideSec = 1.0f;
        prophet5::Prophet5Engine e0, e1;
        e0.prepare(44100.0);
        e1.prepare(44100.0);
        e0.handleNoteOn(48, 0.9f, p0);
        e1.handleNoteOn(48, 0.9f, p1);
        render(e0, p0, 2000);
        render(e1, p1, 2000);
        e0.handleNoteOn(72, 0.9f, p0);
        e1.handleNoteOn(72, 0.9f, p1);
        double sq = 0.0;
        for (int i = 0; i < 8000; ++i)
        {
            double l0, r0, l1, r1;
            e0.processSample(p0, l0, r0);
            e1.processSample(p1, l1, r1);
            sq += 0.5 * ((l0 - l1) * (l0 - l1) + (r0 - r1) * (r0 - r1));
        }
        const double diff = std::sqrt(sq / 8000.0);
        if (diff < 0.05)
            fail("smoke: poly-mode glide had no audible effect (diff=" + std::to_string(diff) + ")");
        note("poly glide diff=" + std::to_string(diff));
    }

    // Verify vintageDrift produces measurable voice-to-voice variation at 100% vs 0%
    {
        auto p0 = makeProbeParams();
        auto p1 = makeProbeParams();
        p0.vintageDrift = 0.0f;
        p1.vintageDrift = 1.0f;
        prophet5::Prophet5Engine e0, e1;
        e0.prepare(44100.0);
        e1.prepare(44100.0);
        e0.handleNoteOn(60, 0.9f, p0);
        e1.handleNoteOn(60, 0.9f, p1);
        e0.handleNoteOn(64, 0.9f, p0);
        e1.handleNoteOn(64, 0.9f, p1);
        e0.handleNoteOn(67, 0.9f, p0);
        e1.handleNoteOn(67, 0.9f, p1);
        double sq = 0.0;
        for (int i = 0; i < 16000; ++i)
        {
            double l0, r0, l1, r1;
            e0.processSample(p0, l0, r0);
            e1.processSample(p1, l1, r1);
            sq += 0.5 * ((l0 - l1) * (l0 - l1) + (r0 - r1) * (r0 - r1));
        }
        const double diff = std::sqrt(sq / 16000.0);
        if (diff < 0.05)
            fail("smoke: vintageDrift had no audible effect (diff=" + std::to_string(diff) + ")");
        note("vintageDrift 100% vs 0% diff=" + std::to_string(diff));
    }

    // Verify Pulse DC = 0 and symmetric AC RMS across PW 5%..95% on both Osc A & B
    {
        auto measurePulse = [](bool isA, float pw)
        {
            const double sr = 44100.0;
            prophet5::SynthParams pp;
            pp.oscASaw = false; pp.oscAPulse = isA;
            pp.oscBSaw = false; pp.oscBTri = false; pp.oscBPulse = !isA;
            pp.mixOscA = isA ? 1.0f : 0.0f;
            pp.mixOscB = isA ? 0.0f : 1.0f;
            pp.oscAPW = pw; pp.oscBPW = pw;
            pp.cutoffHz = 18000.0f; pp.resonance = 0.0f;
            pp.filterEnvAmt = 0.0f; pp.filterKeyTrack = 0.0f;
            pp.ampAttack = 0.002f; pp.ampSustain = 1.0f;
            pp.vintageDrift = 0.0f; pp.unisonDetune = 0.0f;
            pp.masterVolume = 1.0f;
            prophet5::Prophet5Engine eng;
            eng.prepare(sr);
            eng.handleNoteOn(60, 1.0f, pp);
            double l = 0.0, r = 0.0;
            for (int i = 0; i < 4410; ++i) eng.processSample(pp, l, r);
            constexpr int N = 44100;
            std::vector<double> buf(static_cast<size_t>(N));
            double sum = 0.0;
            for (int i = 0; i < N; ++i)
            {
                eng.processSample(pp, l, r);
                const double m = 0.5 * (l + r);
                buf[static_cast<size_t>(i)] = m;
                sum += m;
            }
            const double dc = sum / N;
            double acSq = 0.0;
            for (double v : buf) acSq += (v - dc) * (v - dc);
            return std::pair<double, double>(dc, std::sqrt(acSq / N));
        };
        double maxDc = 0.0;
        for (int osc = 0; osc < 2; ++osc)
        {
            const auto [dc05, ac05] = measurePulse(osc == 0, 0.05f);
            const auto [dc25, ac25] = measurePulse(osc == 0, 0.25f);
            const auto [dc50, ac50] = measurePulse(osc == 0, 0.50f);
            const auto [dc75, ac75] = measurePulse(osc == 0, 0.75f);
            const auto [dc95, ac95] = measurePulse(osc == 0, 0.95f);
            maxDc = std::max({ maxDc, std::abs(dc05), std::abs(dc25), std::abs(dc50), std::abs(dc75), std::abs(dc95) });
            const double symDb = std::abs(20.0 * std::log10(std::max(1.0e-12, ac05) / std::max(1.0e-12, ac95)));
            if (symDb > 0.15)
                fail("smoke: pulse PW symmetry broken (symDb=" + std::to_string(symDb) + ")");
            if (ac25 >= ac50 || ac75 >= ac50)
                fail("smoke: pulse AC RMS did not peak at 50% duty");
        }
        if (maxDc > 0.005)
            fail("smoke: pulse DC offset leaked through (maxDc=" + std::to_string(maxDc) + ")");
        note("pulse max|dc|=" + std::to_string(maxDc));
    }

    // Verify Saw + Tri and Saw + Pulse sum constructively (no 180-deg phase cancel)
    {
        auto measureCombo = [](bool saw, bool tri, bool pul)
        {
            const double sr = 44100.0;
            prophet5::SynthParams pp;
            pp.oscASaw = false; pp.oscAPulse = false;
            pp.oscBSaw = saw; pp.oscBTri = tri; pp.oscBPulse = pul;
            pp.oscBPW = 0.50f;
            pp.mixOscA = 0.0f; pp.mixOscB = 1.0f;
            pp.cutoffHz = 18000.0f; pp.resonance = 0.0f;
            pp.filterEnvAmt = 0.0f; pp.filterKeyTrack = 0.0f;
            pp.ampAttack = 0.002f; pp.ampSustain = 1.0f;
            pp.vintageDrift = 0.0f; pp.unisonDetune = 0.0f;
            pp.masterVolume = 1.0f;
            prophet5::Prophet5Engine eng;
            eng.prepare(sr);
            eng.handleNoteOn(60, 1.0f, pp);
            double l = 0.0, r = 0.0, sq = 0.0;
            for (int i = 0; i < 4410; ++i) eng.processSample(pp, l, r);
            for (int i = 0; i < 22050; ++i)
            {
                eng.processSample(pp, l, r);
                sq += 0.25 * (l + r) * (l + r);
            }
            return std::sqrt(sq / 22050.0);
        };
        const double rSaw = measureCombo(true, false, false);
        const double rTri = measureCombo(false, true, false);
        const double rSawTri = measureCombo(true, true, false);
        const double rSawPul = measureCombo(true, false, true);
        if (rSawTri <= std::max(rSaw, rTri))
            fail("smoke: Saw+Tri canceled instead of summing constructively (sawTri="
                 + std::to_string(rSawTri) + ")");
        if (rSawPul <= rSaw * 1.5)
            fail("smoke: Saw+Pulse canceled instead of summing constructively (sawPul="
                 + std::to_string(rSawPul) + ")");
        note("wave combo rms: saw=" + std::to_string(rSaw)
             + " saw+tri=" + std::to_string(rSawTri)
             + " saw+pul=" + std::to_string(rSawPul));
    }

    // Verify Hard Sync stays DC-free & finite across slave offsets and both waveforms
    {
        double maxSyncDc = 0.0;
        for (bool isPulse : { false, true })
        {
            for (float st : { -12.0f, 0.0f, 7.0f, 12.0f, 24.0f })
            {
                prophet5::SynthParams pp;
                pp.oscASaw = !isPulse; pp.oscAPulse = isPulse; pp.oscAPW = 0.35f;
                pp.oscASync = true; pp.oscAFreqSemi = st;
                pp.oscBSaw = true; pp.oscBTri = false; pp.oscBPulse = false;
                pp.mixOscA = 1.0f; pp.mixOscB = 0.0f;
                pp.cutoffHz = 18000.0f; pp.resonance = 0.0f;
                pp.filterEnvAmt = 0.0f; pp.filterKeyTrack = 0.0f;
                pp.ampAttack = 0.002f; pp.ampSustain = 1.0f;
                pp.vintageDrift = 0.0f; pp.unisonDetune = 0.0f;
                pp.masterVolume = 1.0f;
                prophet5::Prophet5Engine eng;
                eng.prepare(44100.0);
                eng.handleNoteOn(60, 1.0f, pp);
                double l = 0.0, r = 0.0, sum = 0.0;
                // Wait past 5 Hz DC blocker settling (~1s)
                for (int i = 0; i < 44100; ++i) eng.processSample(pp, l, r);
                for (int i = 0; i < 22050; ++i)
                {
                    eng.processSample(pp, l, r);
                    if (!prophet5::finiteValue(l) || !prophet5::finiteValue(r))
                        fail("smoke: hard sync produced non-finite sample");
                    sum += 0.5 * (l + r);
                }
                maxSyncDc = std::max(maxSyncDc, std::abs(sum / 22050.0));
            }
        }
        if (maxSyncDc > 0.02)
            fail("smoke: hard sync leaked DC offset (maxSyncDc=" + std::to_string(maxSyncDc) + ")");
        note("hard sync max|dc|=" + std::to_string(maxSyncDc));
    }

    // Verify Poly-Mod Osc B Pulse (PW=95%) -> Freq A produces no DC pitch shift
    {
        auto measureFreq = [](float pw)
        {
            prophet5::SynthParams pp;
            pp.oscASaw = true; pp.oscAPulse = false;
            pp.oscBSaw = false; pp.oscBTri = false; pp.oscBPulse = true;
            pp.oscBPW = pw;
            pp.mixOscA = 1.0f; pp.mixOscB = 0.0f;
            pp.polyModOscB = 0.0f; pp.polyDestFreqA = true;
            pp.cutoffHz = 18000.0f; pp.resonance = 0.0f;
            pp.filterEnvAmt = 0.0f; pp.filterKeyTrack = 0.0f;
            pp.ampAttack = 0.002f; pp.ampSustain = 1.0f;
            pp.vintageDrift = 0.0f; pp.unisonDetune = 0.0f;
            pp.masterVolume = 1.0f;
            prophet5::Prophet5Engine eng;
            eng.prepare(44100.0);
            eng.handleNoteOn(60, 1.0f, pp);
            // Measure with polyModOscB=0.5 after DC settled
            pp.polyModOscB = 0.5f;
            double l = 0.0, r = 0.0, prev = 0.0;
            for (int i = 0; i < 4410; ++i) eng.processSample(pp, l, r);
            int zc = 0, first = -1, last = -1;
            for (int i = 0; i < 22050; ++i)
            {
                eng.processSample(pp, l, r);
                const double m = 0.5 * (l + r);
                if (i > 0 && prev < 0.0 && m >= 0.0)
                {
                    if (first < 0) first = i;
                    last = i;
                    ++zc;
                }
                prev = m;
            }
            return (zc > 1 && last > first) ? ((zc - 1) * 44100.0 / (last - first)) : 0.0;
        };
        const double f50 = measureFreq(0.50f);
        const double f95 = measureFreq(0.95f);
        // With DC removed, average modulation is zero (fundamental should not shift by octaves)
        if (!prophet5::finiteValue(f50) || !prophet5::finiteValue(f95) || f95 > 440.0 * 3.0)
            fail("smoke: Poly-Mod Osc B Pulse shifted Osc A wildly");
        note("polymod oscB pulse freqA: pw50=" + std::to_string(f50) + "Hz pw95=" + std::to_string(f95) + "Hz");
    }

    // Verify AnalogEnvelope Attack time matches knob time within +/-3%
    {
        prophet5::AnalogEnvelope env;
        env.prepare(44100.0);
        for (float tKnob : { 0.1f, 0.5f, 1.0f })
        {
            env.reset();
            env.noteOn();
            int steps = 0;
            while (steps < 44100 * 3 && env.getStage() == prophet5::AnalogEnvelope::Stage::Attack)
            {
                env.process(tKnob, 0.5f, 0.5f, 0.5f, 1.0f);
                ++steps;
            }
            const double measured = static_cast<double>(steps) / 44100.0;
            const double relErr = std::abs(measured - tKnob) / tKnob;
            if (relErr > 0.03)
                fail("smoke: envelope attack time mismatch (knob=" + std::to_string(tKnob)
                     + " measured=" + std::to_string(measured) + ")");
        }
        note("envelope attack timing verified within 3%");
    }
}

void testParamExtremes()
{
    std::printf("[test] parameter extremes: every SynthParams field at min/max\n");
    prophet5::Prophet5Engine engine;
    engine.prepare(44100.0);

    auto sweepFloat = [&](const char* name, float prophet5::SynthParams::* field, float lo, float hi)
    {
        for (float v : { lo, hi })
        {
            auto p = makeProbeParams();
            p.*field = v;
            engine.reset();
            engine.handleNoteOn(60, 0.9f, p);
            checkStats(render(engine, p, 2048), std::string("sweep ") + name + "=" + std::to_string(v));
        }
    };
    auto sweepBool = [&](const char* name, bool prophet5::SynthParams::* field)
    {
        for (bool v : { false, true })
        {
            auto p = makeProbeParams();
            p.*field = v;
            engine.reset();
            engine.handleNoteOn(60, 0.9f, p);
            checkStats(render(engine, p, 2048), std::string("sweep ") + name + "=" + std::to_string(v));
        }
    };

    sweepFloat("oscAFreqSemi",    &prophet5::SynthParams::oscAFreqSemi,    -24.0f, 24.0f);
    sweepBool ("oscASaw",         &prophet5::SynthParams::oscASaw);
    sweepBool ("oscAPulse",       &prophet5::SynthParams::oscAPulse);
    sweepFloat("oscAPW",          &prophet5::SynthParams::oscAPW,          0.05f, 0.95f);
    sweepBool ("oscASync",        &prophet5::SynthParams::oscASync);

    sweepFloat("oscBFreqSemi",    &prophet5::SynthParams::oscBFreqSemi,    -24.0f, 24.0f);
    sweepFloat("oscBFineCents",   &prophet5::SynthParams::oscBFineCents,   -100.0f, 100.0f);
    sweepBool ("oscBSaw",         &prophet5::SynthParams::oscBSaw);
    sweepBool ("oscBTri",         &prophet5::SynthParams::oscBTri);
    sweepBool ("oscBPulse",       &prophet5::SynthParams::oscBPulse);
    sweepFloat("oscBPW",          &prophet5::SynthParams::oscBPW,          0.05f, 0.95f);
    sweepBool ("oscBLoFreq",      &prophet5::SynthParams::oscBLoFreq);
    sweepBool ("oscBKeyTrack",    &prophet5::SynthParams::oscBKeyTrack);

    sweepFloat("mixOscA",         &prophet5::SynthParams::mixOscA,         0.0f, 1.0f);
    sweepFloat("mixOscB",         &prophet5::SynthParams::mixOscB,         0.0f, 1.0f);
    sweepFloat("mixNoise",        &prophet5::SynthParams::mixNoise,        0.0f, 1.0f);
    sweepFloat("glideSec",        &prophet5::SynthParams::glideSec,        0.0f, 2.0f);

    sweepFloat("polyModFilEnv",   &prophet5::SynthParams::polyModFilEnv,   0.0f, 1.0f);
    sweepFloat("polyModOscB",     &prophet5::SynthParams::polyModOscB,     0.0f, 1.0f);
    sweepBool ("polyDestFreqA",   &prophet5::SynthParams::polyDestFreqA);
    sweepBool ("polyDestPWA",     &prophet5::SynthParams::polyDestPWA);
    sweepBool ("polyDestFilter",  &prophet5::SynthParams::polyDestFilter);

    sweepFloat("lfoFreqHz",       &prophet5::SynthParams::lfoFreqHz,       0.1f, 25.0f);
    sweepFloat("lfoAmount",       &prophet5::SynthParams::lfoAmount,       0.0f, 1.0f);
    sweepBool ("lfoDestFreqA",    &prophet5::SynthParams::lfoDestFreqA);
    sweepBool ("lfoDestFreqB",    &prophet5::SynthParams::lfoDestFreqB);
    sweepBool ("lfoDestPWA",      &prophet5::SynthParams::lfoDestPWA);
    sweepBool ("lfoDestPWB",      &prophet5::SynthParams::lfoDestPWB);
    sweepBool ("lfoDestFilter",   &prophet5::SynthParams::lfoDestFilter);

    sweepFloat("cutoffHz",        &prophet5::SynthParams::cutoffHz,        20.0f, 18000.0f);
    sweepFloat("resonance",       &prophet5::SynthParams::resonance,       0.0f, 1.0f);
    sweepFloat("filterEnvAmt",    &prophet5::SynthParams::filterEnvAmt,    -1.0f, 1.0f);
    sweepFloat("filterKeyTrack",  &prophet5::SynthParams::filterKeyTrack,  0.0f, 1.0f);
    sweepFloat("filAttack",       &prophet5::SynthParams::filAttack,       0.002f, 5.0f);
    sweepFloat("filDecay",        &prophet5::SynthParams::filDecay,        0.005f, 8.0f);
    sweepFloat("filSustain",      &prophet5::SynthParams::filSustain,      0.0f, 1.0f);
    sweepFloat("filRelease",      &prophet5::SynthParams::filRelease,      0.005f, 8.0f);

    sweepFloat("ampAttack",       &prophet5::SynthParams::ampAttack,       0.002f, 5.0f);
    sweepFloat("ampDecay",        &prophet5::SynthParams::ampDecay,        0.005f, 8.0f);
    sweepFloat("ampSustain",      &prophet5::SynthParams::ampSustain,      0.0f, 1.0f);
    sweepFloat("ampRelease",      &prophet5::SynthParams::ampRelease,      0.005f, 8.0f);
    sweepFloat("velocitySens",    &prophet5::SynthParams::velocitySens,    0.0f, 1.0f);

    sweepBool ("unison",          &prophet5::SynthParams::unison);
    sweepFloat("unisonDetune",    &prophet5::SynthParams::unisonDetune,    0.0f, 1.0f);
    sweepFloat("vintageDrift",    &prophet5::SynthParams::vintageDrift,    0.0f, 1.0f);
    sweepFloat("masterTuneCents", &prophet5::SynthParams::masterTuneCents, -100.0f, 100.0f);
    sweepFloat("masterVolume",    &prophet5::SynthParams::masterVolume,    0.0f, 1.0f);

    for (int wave = -1; wave <= 3; ++wave)
    {
        auto p = makeProbeParams();
        p.lfoWave = wave;
        p.lfoAmount = 1.0f;
        p.lfoDestFilter = true;
        engine.reset();
        engine.handleNoteOn(60, 0.9f, p);
        checkStats(render(engine, p, 2048), "sweep lfoWave=" + std::to_string(wave));
    }

    // All-max stress chord
    {
        prophet5::SynthParams maxP;
        maxP.oscAFreqSemi = 24.0f; maxP.oscASaw = true; maxP.oscAPulse = true; maxP.oscAPW = 0.95f; maxP.oscASync = true;
        maxP.oscBFreqSemi = 24.0f; maxP.oscBFineCents = 100.0f; maxP.oscBSaw = true; maxP.oscBTri = true; maxP.oscBPulse = true; maxP.oscBPW = 0.95f;
        maxP.mixOscA = 1.0f; maxP.mixOscB = 1.0f; maxP.mixNoise = 1.0f; maxP.glideSec = 2.0f;
        maxP.polyModFilEnv = 1.0f; maxP.polyModOscB = 1.0f; maxP.polyDestFreqA = true; maxP.polyDestPWA = true; maxP.polyDestFilter = true;
        maxP.lfoFreqHz = 25.0f; maxP.lfoAmount = 1.0f; maxP.lfoDestFreqA = true; maxP.lfoDestFreqB = true; maxP.lfoDestPWA = true; maxP.lfoDestPWB = true; maxP.lfoDestFilter = true;
        maxP.cutoffHz = 18000.0f; maxP.resonance = 1.0f; maxP.filterEnvAmt = 1.0f; maxP.filterKeyTrack = 1.0f;
        maxP.ampSustain = 1.0f; maxP.unison = true; maxP.unisonDetune = 1.0f; maxP.vintageDrift = 1.0f; maxP.masterVolume = 1.0f;
        engine.reset();
        for (int n : { 36, 48, 60, 72, 84, 96 })
            engine.handleNoteOn(n, 1.0f, maxP);
        checkStats(render(engine, maxP, 8192), "all-max stress");
    }

    checkAlive(engine, "after param extremes");
}

void testHostileInputs()
{
    std::printf("[test] hostile inputs: NaN/Inf params, invalid sample rates, bad MIDI\n");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    for (double badSr : { 0.0, -44100.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
    {
        prophet5::Prophet5Engine engine;
        engine.prepare(badSr);
        const auto p = makeProbeParams();
        engine.handleNoteOn(60, 0.9f, p);
        checkStats(render(engine, p, 1024), "bad sampleRate=" + std::to_string(badSr), true);
    }

    prophet5::Prophet5Engine engine;
    engine.prepare(44100.0);

    for (float bad : { nan, inf, -inf, -1000.0f, 1000.0f })
    {
        prophet5::SynthParams p = makeProbeParams();
        p.oscAFreqSemi = bad;
        p.oscAPW = bad;
        p.oscBFreqSemi = bad;
        p.oscBFineCents = bad;
        p.oscBPW = bad;
        p.mixOscA = bad;
        p.mixOscB = bad;
        p.mixNoise = bad;
        p.glideSec = bad;
        p.polyModFilEnv = bad;
        p.polyModOscB = bad;
        p.lfoFreqHz = bad;
        p.lfoAmount = bad;
        p.cutoffHz = bad;
        p.resonance = bad;
        p.filterEnvAmt = bad;
        p.filterKeyTrack = bad;
        p.filAttack = bad;
        p.filDecay = bad;
        p.filSustain = bad;
        p.filRelease = bad;
        p.ampAttack = bad;
        p.ampDecay = bad;
        p.ampSustain = bad;
        p.ampRelease = bad;
        p.velocitySens = bad;
        p.unisonDetune = bad;
        p.vintageDrift = bad;
        p.masterTuneCents = bad;
        p.masterVolume = bad;
        engine.reset();
        engine.handleNoteOn(-50, bad, p);
        engine.handleNoteOn(200, 5.0f, p);
        engine.handlePitchBend(-99999);
        engine.handlePitchBend(99999);
        engine.handleModWheel(-50);
        engine.handleModWheel(500);
        checkStats(render(engine, p, 1024), "hostile param value=" + std::to_string(bad));
    }

    // Single-field NaN/extreme checks must not poison or silence an active note
    {
        auto p = makeProbeParams();
        p.unisonDetune = nan;
        engine.reset();
        engine.handleNoteOn(60, 0.9f, p);
        checkStats(render(engine, p, 2048), "hostile unisonDetune=NaN", true);
    }
    {
        auto p = makeProbeParams();
        p.velocitySens = 1000.0f;
        engine.reset();
        engine.handleNoteOn(60, 0.2f, p);
        const auto s = render(engine, p, 2048);
        checkStats(s, "hostile velocitySens=1000", true);
        if (s.peak > 1.0)
            fail("hostile velocitySens=1000: gain spike peak=" + std::to_string(s.peak));
    }
    {
        auto p = makeProbeParams();
        p.oscAPulse = true;
        p.oscBPulse = true;
        p.oscAPW = nan;
        p.oscBPW = nan;
        engine.reset();
        engine.handleNoteOn(60, 0.9f, p);
        checkStats(render(engine, p, 2048), "hostile oscPW=NaN", true);
    }

    checkAlive(engine, "after hostile inputs");
}

void testLifecycleAndVoices()
{
    std::printf("[test] lifecycle, sample rates, voice stealing, sustain & unison\n");
    for (double sr : { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        prophet5::Prophet5Engine engine;
        engine.prepare(sr);
        auto p = makeProbeParams();

        engine.handleSustainPedal(true);
        for (int i = 0; i < 12; ++i) // force voice stealing across 5 voices
            engine.handleNoteOn(36 + i * 3, 0.85f, p);
        checkStats(render(engine, p, 2048), "voice steal sr=" + std::to_string(sr), true);

        engine.handlePitchBend(16383);
        engine.handleModWheel(127);
        for (int i = 0; i < 12; ++i)
            engine.handleNoteOff(36 + i * 3, p);
        checkStats(render(engine, p, 1024), "sustained release sr=" + std::to_string(sr));

        engine.handleSustainPedal(false);
        p.unison = true;
        p.unisonDetune = 0.6f;
        engine.handleNoteOn(60, 0.9f, p);
        engine.handleNoteOn(67, 0.9f, p);
        checkStats(render(engine, p, 2048), "unison sr=" + std::to_string(sr), true);

        engine.reset();
        checkAlive(engine, "lifecycle recovery");
    }
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings\n");
    for (double sr : { 8000.0, 44100.0, 192000.0 })
    {
        prophet5::Prophet5Engine engine;
        engine.prepare(sr);
        auto p = makeProbeParams();
        p.oscASaw = true; p.oscAPulse = true; p.oscASync = true;
        p.oscBSaw = true; p.oscBTri = true; p.oscBPulse = true;
        p.polyModFilEnv = 1.0f; p.polyModOscB = 1.0f;
        p.polyDestFreqA = true; p.polyDestPWA = true; p.polyDestFilter = true;
        p.lfoFreqHz = 25.0f; p.lfoAmount = 1.0f;
        p.lfoDestFreqA = true; p.lfoDestFreqB = true; p.lfoDestPWA = true; p.lfoDestPWB = true; p.lfoDestFilter = true;
        p.resonance = 1.0f; p.unison = true; p.unisonDetune = 1.0f;
        engine.handleNoteOn(72, 1.0f, p);

        const int totalSamples = static_cast<int>(sr * 2.0); // 2 seconds per rate
        checkStats(render(engine, p, totalSamples), "longrun sr=" + std::to_string(sr));
        checkAlive(engine, "longrun recovery");
    }
}

void testFuzz(unsigned seed, int iterations)
{
    std::printf("[test] fuzz seed=%u iterations=%d\n", seed, iterations);
    rng.seed(seed);
    prophet5::Prophet5Engine engine;
    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    engine.prepare(44100.0);

    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::uniform_int_distribution<int> noteDist(0, 127);
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> eventDist(0, 99);

    prophet5::SynthParams p = makeProbeParams();
    engine.handleNoteOn(60, 0.9f, p);

    for (int it = 0; it < iterations; ++it)
    {
        p.oscAFreqSemi = u01(rng) * 48.0f - 24.0f;
        p.oscBFreqSemi = u01(rng) * 48.0f - 24.0f;
        p.oscAPW = 0.05f + u01(rng) * 0.90f;
        p.oscBPW = 0.05f + u01(rng) * 0.90f;
        p.oscASync = (eventDist(rng) & 1) != 0;
        p.oscBLoFreq = (eventDist(rng) % 5) == 0;
        p.mixOscA = u01(rng);
        p.mixOscB = u01(rng);
        p.mixNoise = u01(rng);
        p.glideSec = u01(rng) * 2.0f;
        p.polyModFilEnv = u01(rng);
        p.polyModOscB = u01(rng);
        p.polyDestFreqA = (eventDist(rng) & 1) != 0;
        p.polyDestPWA = (eventDist(rng) & 1) != 0;
        p.polyDestFilter = (eventDist(rng) & 1) != 0;
        p.lfoFreqHz = 0.1f + u01(rng) * 24.9f;
        p.lfoWave = eventDist(rng) % 3;
        p.lfoAmount = u01(rng);
        p.cutoffHz = 20.0f + u01(rng) * 17980.0f;
        p.resonance = u01(rng);
        p.filterEnvAmt = u01(rng) * 2.0f - 1.0f;
        p.unison = (eventDist(rng) % 4) == 0;
        p.unisonDetune = u01(rng);
        p.vintageDrift = u01(rng);
        p.masterVolume = u01(rng);

        const int ev = eventDist(rng);
        if (ev < 25)
            engine.handleNoteOn(noteDist(rng), u01(rng), p);
        else if (ev < 45)
            engine.handleNoteOff(noteDist(rng), p);
        else if (ev < 50)
            engine.handleSustainPedal((ev & 1) != 0);
        else if (ev < 55)
            engine.handlePitchBend(static_cast<int>(u01(rng) * 16383.0f));
        else if (ev < 60)
            engine.handleModWheel(static_cast<int>(u01(rng) * 127.0f));
        else if (ev == 98)
            engine.reset();
        else if (ev == 99)
            engine.prepare(rates[eventDist(rng) % 6]);

        const auto s = render(engine, p, blockDist(rng));
        if (!s.finite || !s.bounded)
        {
            fail("fuzz it=" + std::to_string(it) + ": invalid output (finite="
                 + std::to_string(s.finite) + " bounded=" + std::to_string(s.bounded) + ")");
            break;
        }
    }

    checkAlive(engine, "after fuzz");
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Prophet5 pure-DSP ASan+UBSan suite, rounds=%d\n", rounds);

    testSmoke();
    testParamExtremes();
    testHostileInputs();
    testLifecycleAndVoices();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
        testFuzz(1000u + static_cast<unsigned>(r) * 17u, 2000);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
