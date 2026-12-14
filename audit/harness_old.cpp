// Audit harness: compiles the DSP under audit and the reference VERBATIM
// (via extract.sh .inc files) and measures every parameter. Only shims,
// test drivers and metrics live here.
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <vector>
#include <algorithm>
#include <bit>
#include <string>

// ---- minimal shims for the JUCE utilities the extracted code references ----
namespace juce {
template <typename T> T jlimit(T lo, T hi, T v) noexcept { return v < lo ? lo : (hi < v ? hi : v); }
template <typename T> T jmax(T a, T b) noexcept { return a > b ? a : b; }
struct Decibels { static float decibelsToGain(float db) { return std::pow(10.0f, db / 20.0f); } };
}

#include "p1_finitevalue.inc"

class PluginProcessor {
public:
#include "p2_paramenum.inc"
    struct Engine;
};

#include "p3_dspcore.inc"
#include "p4_engine.inc"

using Values = PluginProcessor::Values;
using Engine = PluginProcessor::Engine;
using enum PluginProcessor::Param;

template <typename T>
static void renderBlock(Engine& e, T* l, T* r, const T* keyL, const T* keyR,
                        int frames, const Values& raw)
{
    const auto next = e.mapped(raw);
    const auto end = e.coefficients(next);
    const float inv = 1.0f / static_cast<float>(frames);
    const float dt = 1.0f / (44100.0f * e.scale);
    const auto advance = [&](float value, float target)
    {
        return value + juce::jlimit(-e.fadeStep, e.fadeStep, target - value);
    };
#include "p5_renderloop.inc"
    e.previous = next;
    e.filters = end;
}

namespace refimpl {
#include "ref_all.inc"
}

// ---- drivers (glue only) ----
static void engineInit(Engine& e, float scale, const Values& raw)
{
    e.scale = scale;
    e.left.prepare(e.scale);
    e.right.prepare(e.scale);
    e.rise = e.timed(0.0004f);
    e.fall = e.timed(0.0008f);
    e.effectSpeed = e.timed(0.001f);
    e.roomRise = e.timed(0.011274f);
    e.roomFall = e.timed(0.000113f);
    e.fadeStep = 1.0f / (220.5f * e.scale);
    e.meterSpeed = -std::expm1(-4.60517f / (13230.0f * e.scale));
    e.left.clear(); e.right.clear();
    e.chorusFilter = {};
    e.bassEnv = e.roomEnv = e.keyEnv = e.phase = 0;
    e.rev = e.bass = e.chorus = 0;
    e.room = 0.5f;
    e.level = e.signalHold = e.peakHold = 0;
    e.previous = e.mapped(raw);
    e.filters = e.coefficients(e.previous);
    e.wet = e.previous[active];
    e.extMix = e.previous[external];
}

static void runPlugin(Engine& e, std::vector<float>& L, std::vector<float>& R,
                      const Values& raw, const std::vector<float>* key = nullptr, int block = 256)
{
    const int n = (int)L.size();
    for (int i = 0; i < n; i += block)
    {
        const int f = std::min(block, n - i);
        float* l = L.data() + i;
        float* r = R.empty() ? nullptr : R.data() + i;
        const float* kl = key ? key->data() + i : nullptr;
        renderBlock(e, l, r, kl, kl, f, raw);
    }
}

static void runRef(std::vector<float>& L, std::vector<float>& R,
                   float chorus, float bass, float room, float rev)
{
    const unsigned frames = (unsigned)L.size();
    std::vector<float> inter(frames * 2u);
    for (unsigned i = 0; i < frames; ++i) { inter[2*i] = L[i]; inter[2*i+1] = R[i]; }
    refimpl::reset_music_dsp();
    refimpl::s_effect_cur[0] = 0.0f; refimpl::s_effect_cur[1] = 0.0f; refimpl::s_effect_cur[2] = 0.5f;
    refimpl::s_bass_env = 0; refimpl::s_sc_env = 0;
    refimpl::audio_set_effects(chorus, bass, room);
    refimpl::audio_set_reverb(rev);
    refimpl::music_reverb_processor_impl(inter.data(), nullptr, frames);
    for (unsigned i = 0; i < frames; ++i) { L[i] = inter[2*i]; R[i] = inter[2*i+1]; }
}

// ---- metrics ----
static uint32_t rngs = 1;
static float frand() { rngs = rngs * 1664525u + 1013904223u; return (float)((rngs >> 8) & 0xffff) / 32768.0f - 1.0f; }
static double rms(const std::vector<float>& v, int a, int b) {
    double s = 0; for (int i = a; i < b; ++i) s += (double)v[i] * v[i];
    return std::sqrt(s / std::max(1, b - a));
}
static double peakv(const std::vector<float>& v, int a, int b) {
    double p = 0; for (int i = a; i < b; ++i) p = std::max(p, std::fabs((double)v[i]));
    return p;
}
static double dbv(double g) { return 20.0 * std::log10(std::max(g, 1e-30)); }
static int firstArrival(const std::vector<float>& v, int from, double eps) {
    for (int i = from; i < (int)v.size(); ++i) if (std::fabs((double)v[i]) > eps) return i;
    return -1;
}
static void sinePair(std::vector<float>& L, std::vector<float>& R, double f, double sr,
                     float amp, double phaseL = 0, double phaseR = 0) {
    for (size_t i = 0; i < L.size(); ++i) {
        L[i] = amp * (float)std::sin(2 * M_PI * f * i / sr + phaseL);
        R[i] = amp * (float)std::sin(2 * M_PI * f * i / sr + phaseR);
    }
}

static Values defaults()
{
    Values v {};
    v[boost]=0; v[bassFreq]=0; v[shelfGain]=0; v[bassThreshold]=0.5f; v[ratio]=100; v[bassAttack]=100; v[bassRelease]=100;
    v[space]=50; v[sizeTrim]=100; v[decay]=0; v[damping]=0; v[predelay]=25; v[diffusionTrim]=0; v[early]=12;
    v[roomHP]=0; v[roomLP]=0; v[lowReturn]=100;
    v[chorusAmount]=0; v[chorusRate]=0.6f; v[chorusDepth]=100; v[delayA]=0; v[delayB]=0; v[chorusHP]=0; v[chorusReturn]=100;
    v[threshold]=0.08f; v[duck]=2.2f; v[attack]=100; v[release]=100; v[external]=0;
    v[input]=0; v[synergy]=0; v[output]=0; v[active]=1;
    return v;
}

static int fails = 0;
static void check(bool ok, const char* what) {
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++fails;
}

// T1: default-position equivalence with the reference
static void T1()
{
    printf("== T1 default-chain equivalence vs references/ui_audio.c ==\n");
    const int SR = 44100, N = 2 * SR;
    std::vector<float> L(N), R(N), L2, R2;
    for (int i = 0; i < N; ++i) {
        double t = (double)i / SR;
        L[i] = 0.30f*(float)std::sin(2*M_PI*110*t) + 0.20f*(float)std::sin(2*M_PI*440*t + 0.3)
             + 0.10f*(float)std::sin(2*M_PI*3000*t) + 0.12f*frand();
        R[i] = 0.30f*(float)std::sin(2*M_PI*110*t + 0.7) + 0.20f*(float)std::sin(2*M_PI*440*t)
             + 0.10f*(float)std::sin(2*M_PI*2200*t) + 0.12f*frand();
        if (t > 0.5 && t < 0.7) { L[i] += 0.55f*(float)std::sin(2*M_PI*37*t); R[i] += 0.55f*(float)std::sin(2*M_PI*37*t); }
    }
    struct Case { const char* name; float ch, ba, ro; float b, s, c; } cases[] = {
        { "A macros 0/50/0 + rev 100", 0.0f, 0.0f, 0.5f, 0, 50, 0 },
        { "B macros 100/100/100 + rev 100", 1.0f, 1.0f, 1.0f, 100, 100, 100 },
    };
    for (auto& cs : cases) {
        L2 = L; R2 = R;
        runRef(L2, R2, cs.ch, cs.ba, cs.ro, 1.0f);
        Values raw = defaults();
        raw[synergy] = 100; raw[boost] = cs.b; raw[space] = cs.s; raw[chorusAmount] = cs.c;
        Engine e; engineInit(e, 1.0f, raw);
        std::vector<float> PL = L, PR = R;
        runPlugin(e, PL, PR, raw);
        double md = 0;
        for (int i = 0; i < N; ++i) md = std::max(md, std::fabs((double)PL[i] - L2[i]) + std::fabs((double)PR[i] - R2[i]));
        printf("  case %s: max |plugin-ref| = %.3g\n", cs.name, md);
        check(md < 1e-5, cs.name);
    }
}

// Master section: input, output, active, synergy
static void T2_master()
{
    printf("== T2 master: input/output/active/synergy ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N), L0, R0;
    Values raw = defaults(); raw[synergy] = 100;
    Engine e; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0);
    L0 = L; R0 = R;
    runPlugin(e, L, R, raw);
    check(std::fabs(dbv(rms(L, SR/2, N) / rms(L0, SR/2, N))) < 0.01, "input=0 dB, output=0 dB -> unity");

    raw = defaults(); raw[output] = -6; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L; R0 = R;
    runPlugin(e, L, R, raw);
    double d = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    printf("  output -6 dB -> %.3f dB\n", d);
    check(std::fabs(d + 6.0) < 0.02, "output knob is dB gain");

    raw = defaults(); raw[input] = -6; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L; R0 = R;
    runPlugin(e, L, R, raw);
    d = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    printf("  input -6 dB -> %.3f dB\n", d);
    check(std::fabs(d + 6.0) < 0.02, "input knob is dB gain");

    raw = defaults(); raw[active] = 0; raw[boost] = 100; raw[space] = 100; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L; R0 = R;
    runPlugin(e, L, R, raw);
    double md = 0; for (int i = 0; i < N; ++i) md = std::max(md, std::fabs((double)L[i]-L0[i]));
    check(md == 0.0, "active=0 is bit-exact dry compare");

    // synergy gates the effect chain exactly as rev in the reference
    double g[3];
    for (int k = 0; k < 3; ++k) {
        raw = defaults(); raw[synergy] = k * 50.0f; raw[boost] = 100;
        engineInit(e, 1.0f, raw);
        sinePair(L, R, 50, SR, 0.05f, 0, 1.0); L0 = L; R0 = R;
        runPlugin(e, L, R, raw);
        g[k] = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    }
    printf("  boost=100 %% LF gain at synergy 0/50/100 %%: %.2f / %.2f / %.2f dB\n", g[0], g[1], g[2]);
    check(std::fabs(g[0]) < 0.05 && std::fabs(g[1]-10) < 0.1 && std::fabs(g[2]-20) < 0.1,
          "synergy = rev quantized x1e6 (bass_amount = bass*rev)");
}

// Bass group
static void T2_bass()
{
    printf("== T2 bass: boost/bassFreq/shelfGain/bassThreshold/ratio/atk/rel ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N), L0, R0;
    Engine e;
    auto lfGain = [&](Values raw) {
        engineInit(e, 1.0f, raw);
        sinePair(L, R, 50, SR, 0.05f, 0, 1.0); L0 = L;
        runPlugin(e, L, R, raw);
        return dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    };
    Values raw = defaults(); raw[synergy] = 100;
    double g0 = lfGain(raw);
    raw[boost] = 50; double g50 = lfGain(raw);
    raw[boost] = 100; double g100 = lfGain(raw);
    printf("  boost 0/50/100 %% LF gain: %.2f / %.2f / %.2f dB\n", g0, g50, g100);
    check(std::fabs(g50-10) < 0.1 && std::fabs(g100-20) < 0.1, "boost %% -> 0..+20 dB LF (reference shelf_mix)");

    // shelfGain: total LF = 20*log10(1 + 9*(10^((10+g)/20)-1)/2.16227766) at boost 100
    double expect[3] { 6.353, 20.0, 23.757 }; float gs[3] { -8, 0, 3 };
    bool ok = true;
    for (int k = 0; k < 3; ++k) {
        raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[shelfGain] = gs[k];
        double m = lfGain(raw);
        printf("  shelfGain %+0.0f dB -> %.2f dB LF (expect %.2f)\n", gs[k], m, expect[k]);
        ok = ok && std::fabs(m - expect[k]) < 0.15;
    }
    check(ok, "shelf gain trim = shelf becomes (10+g) dB");

    // bassFreq: half-gain midpoint must scale 2^oct
    auto midpoint = [&](float oct) {
        raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[bassFreq] = oct;
        double lo = 0, hi = 0, fmid = 0;
        double f;
        for (f = 20; f < 6000; f *= 1.05) {
            engineInit(e, 1.0f, raw);
            sinePair(L, R, f, SR, 0.05f, 0, 1.0); L0 = L;
            runPlugin(e, L, R, raw);
            double g = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
            if (f < 60) lo = g;
            if (f > 3000) hi = g;
            if (!fmid && g < (lo + hi) / 2 && lo > 15) fmid = f;
        }
        return fmid;
    };
    double m0 = midpoint(0), m1 = midpoint(-1), m2 = midpoint(2);
    printf("  shelf midpoint at oct -1/0/+2: %.0f / %.0f / %.0f Hz (expect ~70/140/560)\n", m1, m0, m2);
    check(std::fabs(m0-140)/140 < 0.1 && std::fabs(m1/m0 - 0.5) < 0.1 && std::fabs(m2/m0 - 4.0) < 0.15,
          "shelf frequency shifts by 2^octave, base 140 Hz");

    // bassThreshold / ratio: gain reduction on a loud 55 Hz burst
    auto burstGain = [&](Values rw) {
        engineInit(e, 1.0f, rw);
        for (int i = 0; i < N; ++i) {
            float on = (i > SR/10 && i < SR/2) ? 1.0f : 0.0f;
            L[i] = R[i] = on * 0.45f * (float)std::sin(2*M_PI*55*i/SR);
        }
        L0 = L;
        runPlugin(e, L, R, rw);
        return dbv(rms(L, SR/4, SR/2) / rms(L0, SR/4, SR/2));
    };
    raw = defaults(); raw[synergy] = 100; raw[boost] = 100;
    double b0 = burstGain(raw);
    Values r1 = raw; r1[bassThreshold] = 0.8f; double b1 = burstGain(r1);
    Values r2 = raw; r2[ratio] = 0; double b2 = burstGain(r2);
    Values r3 = raw; r3[ratio] = 200; double b3 = burstGain(r3);
    Values r4 = raw; r4[bassThreshold] = 1.0f; double b4 = burstGain(r4);
    printf("  loud burst LF gain: default %.2f, thr 0.8 %.2f, ratio 0 %.2f, ratio 200 %.2f, thr 1 %.2f dB\n", b0, b1, b2, b3, b4);
    check(b2 > b0 - 0.01 && std::fabs(b2 - b4) < 0.05, "bass ratio scale 0 %% -> compression off");
    check(b1 > b0 + 0.5, "higher bass threshold -> less reduction");
    check(b3 < b0 - 0.5, "higher ratio scale -> more reduction");

    // attack / release timing (time scale semantics)
    auto onsetTime = [&](float atk) {
        Values rw = defaults(); rw[synergy] = 100; rw[boost] = 100; rw[bassAttack] = atk;
        engineInit(e, 1.0f, rw);
        for (int i = 0; i < N; ++i) {
            float on = (i > SR/10) ? 1.0f : 0.0f;
            L[i] = R[i] = on * 0.45f * (float)std::sin(2*M_PI*55*i/SR);
        }
        runPlugin(e, L, R, rw);
        double full = rms(L, SR/2, N), start = rms(L, 0, SR/20);
        for (int w = SR/10; w < SR/2; w += SR/200) {
            if (rms(L, w, w + SR/200) < (start + full) / 2)
                return (double)(w - SR/10) / SR;
        }
        return -1.0;
    };
    double t100 = onsetTime(100), t400 = onsetTime(400);
    printf("  bass attack onset at 100 %% / 400 %%: %.1f / %.1f ms\n", t100*1e3, t400*1e3);
    check(t400 > t100 * 2.5 && t400 < t100 * 6, "bass attack scale %% scales response time");
}

// Space group
static void T2_room()
{
    printf("== T2 room: space/size/decay/damp/predelay/diffusion/early/hp/lp/lowreturn ==\n");
    const int SR = 44100, N = 2 * SR;
    std::vector<float> L(N), R(N), L0;
    Engine e;
    Values raw = defaults(); raw[synergy] = 100;

    auto tailRms = [&](Values rw, double t0, double t1) {
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        return rms(L, (int)(t0*SR), (int)(t1*SR));
    };
    double s0 = tailRms(raw, 0.35, 1.0);
    Values r1 = raw; r1[space] = 100; double s100 = tailRms(r1, 0.35, 1.0);
    Values r2 = raw; r2[space] = 0; double s0c = tailRms(r2, 0.35, 1.0);
    printf("  tail RMS space 0/50/100 %%: %.3g / %.3g / %.3g\n", s0c, s0, s100);
    check(s0c == 0 && s100 > s0 * 2, "space = wet amount; 0 %% -> silent tail");

    // sizeTrim: comb return arrival (early=0 -> only comb/feed path remains visible after ER)
    auto firstTail = [&](float trim) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 10; rw[early] = 0;
        rw[predelay] = 1; rw[sizeTrim] = trim;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        return firstArrival(L, 2, 1e-7) - 44; // minus 1 ms pre-delay feed point
    };
    double a50 = firstTail(50), a100 = firstTail(100), a150 = firstTail(150);
    printf("  comb arrival size 50/100/150 %%: %.0f / %.0f / %.0f samples\n", a50, a100, a150);
    check(a100 > a50*1.8 && a150 > a100*1.35, "room size scale stretches comb delays");

    // decay offset: tail energy
    Values rd = raw; rd[space] = 80;
    double d1 = tailRms(rd, 0.4, 1.2);
    rd[decay] = 5; double d2 = tailRms(rd, 0.4, 1.2);
    rd[decay] = -30; double d3 = tailRms(rd, 0.4, 1.2);
    printf("  tail RMS decay -30/0/+5 %%: %.3g / %.3g / %.3g\n", d3, d1, d2);
    check(d2 > d1 * 2 && d3 < d1 / 2, "feedback offset changes tail length");

    // damping offset: HF share of tail
    auto hfShare = [&](float dampOff) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 80; rw[damping] = dampOff;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        double hf = 0, all = 0;
        for (int i = SR/5; i < (int)(1.2*SR); ++i) {
            double d = L[i] - L[i-1];
            hf += d*d; all += (double)L[i]*L[i];
        }
        return std::sqrt(hf / std::max(all, 1e-30));
    };
    double h1 = hfShare(-20), h2 = hfShare(0), h3 = hfShare(45);
    printf("  tail HF share damp -20/0/+45 %%: %.3f / %.3f / %.3f\n", h1, h2, h3);
    check(h1 > h2 && h2 > h3, "damping offset darkens/brightens tail");

    // predelay: early reflection position (25 ms default -> 1102.5 samples)
    auto erAt = [&](float ms) {
        Values rw = defaults(); rw[synergy] = 100; rw[predelay] = ms;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        return firstArrival(L, 2, 1e-7);
    };
    double p1m = erAt(1), p25 = erAt(25), p90 = erAt(90);
    printf("  first reflection at pre-delay 1/25/90 ms: %.0f / %.0f / %.0f samples (expect 44/1102/3969)\n", p1m, p25, p90);
    check(std::fabs(p25-1102.5) <= 1.5 && std::fabs(p90-3969) <= 1.5 && std::fabs(p1m-44.1) <= 1.5,
          "pre-delay knob is true milliseconds");

    // early: ER amplitude scales
    auto erAmp = [&](float e12) {
        Values rw = defaults(); rw[synergy] = 100; rw[early] = e12;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        return peakv(L, 1100, 1106);
    };
    double e12 = erAmp(12), e24 = erAmp(24), e0 = erAmp(0);
    printf("  ER peak early 0/12/24 %%: %.3g / %.3g / %.3g\n", e0, e12, e24);
    check(e0 == 0 && std::fabs(e24/e12 - 2.0) < 0.05, "early reflections level");

    // diffusion offset: crest factor of early tail
    auto crest = [&](float dif) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 80; rw[dif >= 0 ? diffusionTrim : diffusionTrim] = dif;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        return peakv(L, 1200, 8000) / std::max(rms(L, 1200, 8000), 1e-12);
    };
    double c1 = crest(-25), c2 = crest(0), c3 = crest(35);
    printf("  tail crest diffusion -25/0/+35 %%: %.2f / %.2f / %.2f\n", c1, c2, c3);
    check(c1 > c3, "diffusion offset smooths discrete echoes");

    // roomHP / roomLP corner movement via wet-tone gains
    auto toneGain = [&](Values rw, double f) {
        engineInit(e, 1.0f, rw);
        sinePair(L, R, f, SR, 0.05f, 0, 1.0); L0 = L;
        runPlugin(e, L, R, rw);
        return dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    };
    double hp_lo_1 = toneGain((raw[lowReturn]=0, raw[roomHP]=-1, raw), 150);
    double hp_hi_1 = toneGain((raw[roomHP]=3, raw), 150);
    double hp_ref1 = toneGain((raw[roomHP]=-1, raw), 800);
    double hp_ref3 = toneGain((raw[roomHP]=3, raw), 800);
    printf("  roomHP: 150 Hz gain oct -1 %.2f dB vs oct +3 %.2f dB (800 Hz refs %.2f / %.2f)\n", hp_lo_1, hp_hi_1, hp_ref1, hp_ref3);
    check(hp_lo_1 > hp_hi_1 + 6, "room high-pass frequency knob moves the corner");

    double lp_a = toneGain((raw[roomHP]=0, raw[roomLP]=-2, raw), 8000);
    double lp_b = toneGain((raw[roomLP]=1, raw), 8000);
    printf("  roomLP: 8 kHz gain oct -2 %.2f dB vs oct +1 %.2f dB\n", lp_a, lp_b);
    check(lp_a > lp_b + 6, "room low-pass frequency knob moves the corner");

    // lowReturn scales the LF return
    double lr0 = toneGain((raw[roomLP]=0, raw[lowReturn]=0, raw), 55);
    double lr1 = toneGain((raw[lowReturn]=100, raw), 55);
    double lr2 = toneGain((raw[lowReturn]=200, raw), 55);
    printf("  55 Hz wet gain lowReturn 0/100/200 %%: %.2f / %.2f / %.2f dB\n", lr0, lr1, lr2);
    check(lr1 > lr0 + 6 && lr2 > lr1 + 3, "low return scale");
}

// Chorus group
static void T2_chorus()
{
    printf("== T2 chorus: amount/rate/depth/delayA,B/hp/return ==\n");
    const int SR = 44100, N = 3 * SR;
    std::vector<float> L(N), R(N), L0;
    Engine e;
    auto sideRms = [&](Values rw) {
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 400, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        double s = 0;
        for (int i = SR; i < N; ++i) { double d = 0.5*((double)L[i]-R[i]); s += d*d; }
        return std::sqrt(s / (N - SR));
    };
    Values raw = defaults(); raw[synergy] = 100; raw[chorusAmount] = 100;
    double s1 = sideRms(raw);
    raw[chorusAmount] = 50; double s05 = sideRms(raw);
    raw[chorusAmount] = 0; double s0 = sideRms(raw);
    printf("  side RMS amount 0/50/100 %%: %.3g / %.3g / %.3g\n", s0, s05, s1);
    check(s0 == 0 && s1 > s05 * 1.5, "chorus amount (chorus*rev) drives the side return");

    // rate: modulation period of the side envelope
    auto modPeriod = [&](float hz) {
        Values rw = defaults(); rw[synergy] = 100; rw[chorusAmount] = 100; rw[chorusRate] = hz;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 400, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        std::vector<float> env(N);
        for (int i = 0; i < N; ++i) env[i] = std::fabs(0.5f*(L[i]-R[i]));
        int last = -1; double sum = 0; int cnt = 0;
        for (int i = SR/2; i < N - 1; ++i) {
            if (env[i] > 0.002 && env[i] >= env[i-1] && env[i] >= env[i+1]) {
                if (last > 0) { sum += (i - last); ++cnt; }
                last = i;
            }
        }
        return cnt ? sum / cnt / SR : -1.0;
    };
    double per06 = modPeriod(0.6f), per3 = modPeriod(3.0f);
    printf("  side envelope period at rate 0.6 / 3 Hz: %.3f s (expect 1.67) / %.3f s (expect 0.33)\n", per06, per3);
    check(per06 > 1.2 && per06 < 2.2 && per3 > 0.2 && per3 < 0.5, "chorus rate knob is in Hz");

    // delayA/delayB: impulse side arrivals at 662/1014 + offset*44.1 (depth=0)
    auto sideSpikes = [&](float dA, float dB) {
        Values rw = defaults(); rw[synergy] = 100; rw[chorusAmount] = 100; rw[chorusDepth] = 0;
        rw[delayA] = dA; rw[delayB] = dB;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        int i1 = firstArrival(L, 2, 1e-9); // side is antisymmetric: L holds +voice_side
        return i1;
    };
    int d1a = sideSpikes(0, 0), d2a = sideSpikes(10, 0), d3a = sideSpikes(0, -10);
    printf("  first side spike: delayA 0 ms -> %d, +10 ms -> %d, delayB -10 ms tail start %d\n", d1a, d2a, d3a);
    check(std::abs(d1a - 662) <= 2 && std::abs(d2a - (662+441)) <= 2, "delay A offset in ms");

    // depth: side envelope modulation grows with depth
    auto depthMod = [&](float dep) {
        Values rw = defaults(); rw[synergy] = 100; rw[chorusAmount] = 100; rw[chorusDepth] = dep;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 200, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        double mean = 0, mn = 1e9, mx = 0;
        for (int i = SR; i < N; ++i) {
            double a = std::fabs(0.5*((double)L[i]-R[i]));
            mean += a; mn = std::min(mn, (double)a); mx = std::max(mx, (double)a);
        }
        mean /= (N - SR);
        return (mx - mn) / std::max(mean, 1e-9);
    };
    double m0 = depthMod(0), m1 = depthMod(75), m2 = depthMod(150);
    printf("  side envelope swing depth 0/75/150 %%: %.2f / %.2f / %.2f\n", m0, m1, m2);
    check(m2 > m1 && m1 > m0, "chorus depth scale modulates the taps");

    // chorusHP corner on the side path
    auto sideTone = [&](float hp, double f) {
        Values rw = defaults(); rw[synergy] = 100; rw[chorusAmount] = 100; rw[chorusHP] = hp;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, f, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        double s = 0;
        for (int i = SR; i < N; ++i) { double d = 0.5*((double)L[i]-R[i]); s += d*d; }
        return std::sqrt(s / (N - SR));
    };
    double lo1 = sideTone(-1, 120), lo3 = sideTone(3, 120);
    printf("  side RMS 120 Hz chorusHP oct -1 %.3g vs oct +3 %.3g\n", lo1, lo3);
    check(lo1 > lo3 * 1.5, "chorus high-pass knob moves the corner");

    // chorusReturn scales the return linearly
    Values rw0 = defaults(); rw0[synergy] = 100; rw0[chorusAmount] = 100;
    double r1 = sideRms(rw0);
    Values rw = rw0; rw[chorusReturn] = 150;
    double r2 = sideRms(rw);
    rw[chorusReturn] = 50; double r3 = sideRms(rw);
    printf("  side RMS return 50/100/150 %%: %.3g / %.3g / %.3g\n", r3, r1, r2);
    check(std::fabs(r2/r1 - 1.5) < 0.08 && std::fabs(r3/r1 - 0.5) < 0.08, "chorus return scale");
}

// Sidechain group
static void T2_sidechain()
{
    printf("== T2 sidechain: threshold/duck/attack/release/external ==\n");
    const int SR = 44100, N = 2 * SR;
    std::vector<float> L(N), R(N), L0, K(N);
    Engine e;
    // INT: loud dry burst ducks the WET only. Measure wet tail suppression.
    auto intDuck = [&](float thr, float duck, float atk, float rel) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 80;
        rw[threshold] = thr; rw[duck] = duck; rw[attack] = atk; rw[release] = rel;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        for (int i = 0; i < N; ++i) {
            float on = (i > SR/10 && i < SR/2) ? 1.0f : 0.0f;
            L[i] = R[i] = on * 0.9f * (float)std::sin(2*M_PI*220*i/SR);
        }
        L0 = L;
        runPlugin(e, L, R, rw);
        // wet-only metric: RMS in a quiet window right after the burst (tail)
        return rms(L, SR/2, SR/2 + SR/20) / std::max(rms(L0, 0, SR/20), 1e-12);
    };
    double d0 = intDuck(0.08f, 2.2f, 100, 100);
    double d1 = intDuck(0.08f, 0, 100, 100);
    double d2 = intDuck(1.0f, 2.2f, 100, 100);
    double d3 = intDuck(0.08f, 20, 100, 100);
    printf("  INT tail ratio thr 0.08/duck 2.2: %.3f, duck 0: %.3f, thr 1.0: %.3f, duck 20: %.3f\n", d0, d1, d2, d3);
    check(d1 > d0 && d2 > d0 && d3 < d0, "SC threshold/duck shape the internal room ducking");

    // EXT: external key ducks the FULL output
    auto extDuck = [&](float thr, float duck) {
        Values rw = defaults(); rw[synergy] = 0; rw[external] = 1;
        rw[threshold] = thr; rw[duck] = duck;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 1000, SR, 0.2f, 0, 1.0);
        std::fill(K.begin(), K.end(), 0.0f);
        for (int i = SR/10; i < SR/2; ++i) K[i] = 0.6f;
        L0 = L;
        runPlugin(e, L, R, rw, &K);
        return rms(L, SR/4, SR/2) / std::max(rms(L, 3*SR/4, N), 1e-12);
    };
    double x0 = extDuck(0.08f, 2.2f), x1 = extDuck(0.08f, 0), x2 = extDuck(1.0f, 20);
    printf("  EXT ducked/free ratio duck 2.2: %.3f, duck 0: %.3f, thr 1.0: %.3f\n", x0, x1, x2);
    check(x0 < 0.7 && std::fabs(x1 - 1.0) < 0.02 && std::fabs(x2 - 1.0) < 0.02,
          "external key ducks the full output via the SC knobs");
}

// 48 kHz sanity: units survive sample-rate scaling
static void T3_48k()
{
    printf("== T3 48 kHz: ms/Hz/dB units survive SR scaling ==\n");
    const double SR = 48000.0; const int N = (int)SR;
    std::vector<float> L(N), R(N), L0;
    Engine e;
    Values raw = defaults(); raw[synergy] = 100;
    engineInit(e, (float)(SR/44100.0), raw);
    std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
    L[0] = R[0] = 0.5f;
    runPlugin(e, L, R, raw);
    int at = firstArrival(L, 2, 1e-7);
    printf("  25 ms pre-delay at 48 kHz -> %d samples (expect 1200)\n", at);
    check(std::abs(at - 1200) <= 2, "pre-delay keeps milliseconds at 48 kHz");

    raw = defaults(); raw[synergy] = 100; raw[boost] = 100;
    engineInit(e, (float)(SR/44100.0), raw);
    sinePair(L, R, 50, SR, 0.05f, 0, 1.0); L0 = L;
    runPlugin(e, L, R, raw);
    double g = dbv(rms(L, N/2, N) / rms(L0, N/2, N));
    printf("  boost 100 %% LF gain at 48 kHz: %.2f dB (expect 20)\n", g);
    check(std::fabs(g - 20) < 0.2, "bass shelf gain unchanged at 48 kHz");

    raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[bassFreq] = 1;
    engineInit(e, (float)(SR/44100.0), raw);
    // midpoint should sit near 280 Hz (140*2^1) at 44.1k AND 48k
    double fmid = 0, lo = 0, hi = 0;
    for (double f = 30; f < 5000; f *= 1.05) {
        engineInit(e, (float)(SR/44100.0), raw);
        sinePair(L, R, f, SR, 0.05f, 0, 1.0); L0 = L;
        runPlugin(e, L, R, raw);
        double gg = dbv(rms(L, N/2, N) / rms(L0, N/2, N));
        if (f < 60) lo = gg;
        if (f > 3000) hi = gg;
        if (!fmid && gg < (lo + hi) / 2 && lo > 15) fmid = f;
    }
    printf("  shelf midpoint oct +1 at 48 kHz: %.0f Hz (expect ~280)\n", fmid);
    check(std::fabs(fmid - 280) / 280 < 0.12, "shelf frequency keeps Hz at 48 kHz");
}

// Claim 1D: per-sample coefficient interpolation under fast automation
static void T4_stability()
{
    printf("== T4 stability: biquad coefficient interpolation stress (claim 1D) ==\n");
    const int SR = 44100, N = 10 * SR;
    std::vector<float> L(N), R(N);
    Engine e;
    Values raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[space] = 100; raw[chorusAmount] = 100;
    engineInit(e, 1.0f, raw);
    rngs = 7;
    for (int i = 0; i < N; ++i) L[i] = R[i] = 0.9f * frand();
    int block = 256;
    double pk = 0; bool finite = true;
    for (int i = 0; i < N; i += block) {
        // extreme block-rate jumps of every shifted() parameter
        Values rw = raw;
        rw[bassFreq] = ((i / block) & 1) ? -1.0f : 2.0f;
        rw[roomHP]   = ((i / block) & 1) ? -1.0f : 3.0f;
        rw[roomLP]   = ((i / block) & 1) ? -2.0f : 1.0f;
        rw[chorusHP] = ((i / block) & 1) ? -1.0f : 3.0f;
        renderBlock(e, L.data()+i, R.data()+i, (const float*)nullptr, (const float*)nullptr, std::min(block, N-i), rw);
    }
    for (int i = 0; i < N; ++i) { pk = std::max(pk, std::fabs((double)L[i])); finite = finite && (L[i] == L[i]); }
    printf("  max |out| under block-rate full-range filter sweeps: %.3f (finite=%d)\n", pk, (int)finite);
    check(finite && pk < 4.0, "no filter blowup under full-range automation sweeps");
}

// Claim 1/4: (L+R)/2 invariance with chorus (reference ui_audio.c:310)
static void T5_mono()
{
    printf("== T5 mono fold: reference invariant (L+R)/2 unchanged by chorus ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N), L1(N), R1(N);
    Engine e;
    Values raw = defaults(); raw[synergy] = 100; raw[chorusAmount] = 100; raw[chorusReturn] = 150;
    engineInit(e, 1.0f, raw);
    sinePair(L, R, 400, SR, 0.3f, 0, 0);
    L1 = L; R1 = R;
    runPlugin(e, L, R, raw);
    double md = 0;
    for (int i = 0; i < N; ++i) {
        double midOut = 0.5*((double)L[i] + R[i]);
        double midIn  = 0.5*((double)L1[i] + R1[i]);
        md = std::max(md, std::fabs(midOut - midIn));
    }
    printf("  max |mid_out - mid_in| with chorus at 150 %%: %.3g\n", md);
    check(md < 1e-5, "mid is untouched; mono fold cancellation is the reference design");
}

// Safety: output ceiling with everything maxed
static void T6_ceiling()
{
    printf("== T6 safety: output ceiling with hot input ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N);
    Engine e;
    Values raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[space] = 100;
    raw[chorusAmount] = 100; raw[decay] = 5; raw[lowReturn] = 200; raw[early] = 30;
    raw[duck] = 0; raw[threshold] = 1; raw[input] = 6;
    engineInit(e, 1.0f, raw);
    sinePair(L, R, 30, SR, 0.95f, 0, 1.0);
    runPlugin(e, L, R, raw);
    double pk = std::max(peakv(L, 0, N), peakv(R, 0, N));
    printf("  peak with input +6 dB and everything maxed: %.3f (soft-knee ceiling 1.06)\n", pk);
    check(pk <= 1.07, "linked soft-knee limiter holds the 1.06 ceiling");
}

int main()
{
    T1();
    T2_master();
    T2_bass();
    T2_room();
    T2_chorus();
    T2_sidechain();
    T3_48k();
    T4_stability();
    T5_mono();
    T6_ceiling();
    printf("\n%s (%d failures)\n", fails ? "AUDIT FAILED" : "ALL CHECKS PASS", fails);
    return fails ? 1 : 0;
}
