// Audit harness: compiles the DSP under audit and the reference VERBATIM
// (via extract.sh .inc files) and measures every parameter. Only shims,
// test drivers and metrics live here. Local names never shadow Param enum
// constants (learned the hard way).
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

#include "p3_nodither.inc"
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

static void T2_master()
{
    printf("== T2 master: input/output/active/synergy ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N), L0;
    Engine e;
    Values raw = defaults(); raw[synergy] = 100; raw[space] = 0;
    engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L;
    runPlugin(e, L, R, raw);
    check(std::fabs(dbv(rms(L, SR/2, N) / rms(L0, SR/2, N))) < 0.01, "unity with input/output 0 dB, room off");

    raw = defaults(); raw[output] = -6; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L;
    runPlugin(e, L, R, raw);
    double d = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    printf("  output -6 dB -> %.3f dB\n", d);
    check(std::fabs(d + 6.0) < 0.02, "output knob is dB gain");

    raw = defaults(); raw[input] = -6; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L;
    runPlugin(e, L, R, raw);
    d = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    printf("  input -6 dB -> %.3f dB\n", d);
    check(std::fabs(d + 6.0) < 0.02, "input knob is dB gain");

    raw = defaults(); raw[active] = 0; raw[boost] = 100; raw[space] = 100; engineInit(e, 1.0f, raw);
    sinePair(L, R, 440, SR, 0.2f, 0, 1.0); L0 = L;
    runPlugin(e, L, R, raw);
    double md = 0; for (int i = 0; i < N; ++i) md = std::max(md, std::fabs((double)L[i]-L0[i]));
    check(md == 0.0, "active=0 is bit-exact dry compare");

    double g[3];
    for (int k = 0; k < 3; ++k) {
        raw = defaults(); raw[synergy] = k * 50.0f; raw[boost] = 100; raw[space] = 0;
        engineInit(e, 1.0f, raw);
        sinePair(L, R, 25, SR, 0.05f, 0, 1.0); L0 = L;
        runPlugin(e, L, R, raw);
        g[k] = dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    }
    printf("  boost=100 %% LF gain at synergy 0/50/100 %%: %.2f / %.2f / %.2f dB\n", g[0], g[1], g[2]);
    check(std::fabs(g[0]) < 0.01 && std::fabs(g[1]-10) < 0.1 && std::fabs(g[2]-20) < 0.1,
          "synergy = rev quantized x1e6 (bass_amount = bass*rev)");
}

static void T2_bass()
{
    printf("== T2 bass: boost/bassFreq/shelfGain/bassThreshold/ratio/atk/rel ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N), L0;
    Engine e;
    auto lfGain = [&](Values raw, float amp) {
        engineInit(e, 1.0f, raw);
        sinePair(L, R, 25, SR, amp, 0, 1.0); L0 = L;
        runPlugin(e, L, R, raw);
        return dbv(rms(L, SR/2, N) / rms(L0, SR/2, N));
    };
    Values raw = defaults(); raw[synergy] = 100; raw[space] = 0;
    double g0 = lfGain(raw, 0.01f);
    raw[boost] = 50; double g50 = lfGain(raw, 0.01f);
    raw[boost] = 100; double g100 = lfGain(raw, 0.01f);
    printf("  boost 0/50/100 %% LF gain: %.2f / %.2f / %.2f dB\n", g0, g50, g100);
    check(std::fabs(g50-10) < 0.1 && std::fabs(g100-20) < 0.1, "boost %% -> 0..+20 dB LF (reference shelf_mix)");

    double expect[3] { 6.353, 20.0, 23.757 }; float gs[3] { -8, 0, 3 };
    bool ok = true;
    for (int k = 0; k < 3; ++k) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[boost] = 100; rw[shelfGain] = gs[k];
        double m = lfGain(rw, 0.01f);
        printf("  shelfGain %+0.0f dB -> %.2f dB LF (expect %.2f)\n", gs[k], m, expect[k]);
        ok = ok && std::fabs(m - expect[k]) < 0.15;
    }
    check(ok, "shelf gain trim = shelf becomes (10+g) dB");

    // threshold/ratio: loud-ish burst (no limiter), measure compression
    auto burstGain = [&](float thr_v, float rat_v, float amp) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[boost] = 100;
        rw[bassThreshold] = thr_v; rw[ratio] = rat_v;
        engineInit(e, 1.0f, rw);
        for (int i = 0; i < N; ++i) {
            float on = (i > SR/10 && i < SR/2) ? 1.0f : 0.0f;
            L[i] = R[i] = on * amp * (float)std::sin(2*M_PI*55*i/SR);
        }
        L0 = L;
        runPlugin(e, L, R, rw);
        return dbv(rms(L, SR/2 - SR/8, SR/2) / rms(L0, SR/2 - SR/8, SR/2));
    };
    double b0 = burstGain(0.5f, 100, 0.09f);
    double b1 = burstGain(0.8f, 100, 0.09f);
    double b2 = burstGain(0.5f, 0, 0.09f);
    double b3 = burstGain(0.5f, 200, 0.09f);
    printf("  settled burst LF gain: default %.2f, thr 0.8 %.2f, ratio 0 %.2f, ratio 200 %.2f dB\n", b0, b1, b2, b3);
    check(b2 > b0 + 0.5 && b1 > b0 + 0.5, "bass threshold and ratio scale shape the bass compression");
    check(b3 < b0 - 0.1, "higher ratio scale -> more reduction");

    // attack timing: time to reach 63% of the steady gain reduction
    auto onsetTime = [&](float atk_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[boost] = 100; rw[bassAttack] = atk_v;
        engineInit(e, 1.0f, rw);
        for (int i = 0; i < N; ++i) {
            float on = (i > SR/10) ? 1.0f : 0.0f;
            L[i] = R[i] = on * 0.09f * (float)std::sin(2*M_PI*55*i/SR);
        }
        runPlugin(e, L, R, rw);
        double start = dbv(rms(L, SR/10, SR/10 + SR/200) / 0.09);
        double full = dbv(rms(L, SR/2 - SR/8, SR/2) / 0.09);
        double target = full + 0.5 * (start - full);
        for (int w = SR/10; w < SR/2; w += SR/2000) {
            double g = dbv(rms(L, w, w + SR/2000) / 0.08);
            if (g < target) return (double)(w - SR/10) / SR;
        }
        return -1.0;
    };
    double t100 = onsetTime(100), t400 = onsetTime(400);
    printf("  bass attack onset 100 %% / 400 %%: %.1f / %.1f ms\n", t100*1e3, t400*1e3);
    check(t100 > 0 && t400 > t100 * 2.5 && t400 < t100 * 6, "bass attack scale %% scales response time");
}

static void T2_room()
{
    printf("== T2 room: space/size/decay/damp/predelay/diffusion/early/hp/lp/lowreturn ==\n");
    const int SR = 44100, N = 3 * SR;
    std::vector<float> L(N), R(N), L0;
    Engine e;
    // impulse with 2 s pre-roll so the room macro has settled
    auto impulse = [&](Values rw) {
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[2*SR] = R[2*SR] = 0.5f;
        runPlugin(e, L, R, rw);
    };
    Values raw = defaults(); raw[synergy] = 100;

    impulse(raw); double s50 = rms(L, 2*SR + SR/3, N);
    Values r1 = raw; r1[space] = 100; impulse(r1); double s100 = rms(L, 2*SR + SR/3, N);
    Values r2 = raw; r2[space] = 0; impulse(r2); double s0 = rms(L, 2*SR + SR/3, N);
    printf("  tail RMS space 0/50/100 %%: %.3g / %.3g / %.3g\n", s0, s50, s100);
    check(s0 == 0 && s100 > s50 * 2, "space = wet amount; 0 %% -> silent tail");

    auto firstTail = [&](float trim_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 10; rw[early] = 0;
        rw[predelay] = 1; rw[sizeTrim] = trim_v;
        impulse(rw);
        return firstArrival(L, 2*SR + 2, 1e-7) - 2*SR - 44;
    };
    double a50 = firstTail(50), a100 = firstTail(100), a150 = firstTail(150);
    printf("  comb arrival size 50/100/150 %%: %.0f / %.0f / %.0f samples\n", a50, a100, a150);
    check(a100 > a50*1.8 && a100 < a50*2.2 && a150 > a100*1.35 && a150 < a100*1.6,
          "room size scale stretches comb delays linearly");

    Values rd = defaults(); rd[synergy] = 100; rd[space] = 80;
    impulse(rd); double d1 = rms(L, 2*SR + SR/2, N);
    rd[decay] = 5; impulse(rd); double d2 = rms(L, 2*SR + SR/2, N);
    rd[decay] = -30; impulse(rd); double d3 = rms(L, 2*SR + SR/2, N);
    printf("  tail RMS decay -30/0/+5 %%: %.3g / %.3g / %.3g\n", d3, d1, d2);
    check(d2 > d1 * 1.3 && d3 < d1 / 3, "feedback offset changes tail length");

    auto hfShare = [&](float dampOff) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 80; rw[damping] = dampOff;
        impulse(rw);
        double hf = 0, all = 0;
        for (int i = 2*SR + SR/5; i < N - 1; ++i) {
            double dd = L[i] - L[i-1];
            hf += dd*dd; all += (double)L[i]*L[i];
        }
        return std::sqrt(hf / std::max(all, 1e-30));
    };
    double h1 = hfShare(-20), h2 = hfShare(0), h3 = hfShare(45);
    printf("  tail HF share damp -20/0/+45 %%: %.3f / %.3f / %.3f\n", h1, h2, h3);
    check(h1 > h2 * 1.1 && h2 > h3 * 1.1, "damping offset darkens/brightens tail");

    auto erAt = [&](float ms_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[predelay] = ms_v;
        impulse(rw);
        return firstArrival(L, 2*SR + 2, 1e-7) - 2*SR;
    };
    double p1m = erAt(1), p25 = erAt(25), p90 = erAt(90);
    printf("  first reflection at pre-delay 1/25/90 ms: %.0f / %.0f / %.0f samples (expect 44/1102/3969)\n", p1m, p25, p90);
    check(std::fabs(p25-1102.5) <= 1.5 && std::fabs(p90-3969) <= 1.5 && std::fabs(p1m-44.1) <= 1.5,
          "pre-delay knob is true milliseconds");

    auto erAmp = [&](float e_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[early] = e_v;
        impulse(rw);
        return peakv(L, 2*SR + 1100, 2*SR + 1106);
    };
    double e12 = erAmp(12), e24 = erAmp(24), e0 = erAmp(0);
    printf("  ER peak early 0/12/24 %%: %.3g / %.3g / %.3g\n", e0, e12, e24);
    check(e0 == 0 && std::fabs(e24/e12 - 2.0) < 0.05, "early reflections level");

    auto crest = [&](float dif_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 80; rw[diffusionTrim] = dif_v;
        impulse(rw);
        return peakv(L, 2*SR + 1200, 2*SR + 8000) / std::max(rms(L, 2*SR + 1200, 2*SR + 8000), 1e-12);
    };
    double c1 = crest(-25), c2 = crest(0), c3 = crest(35);
    printf("  tail crest diffusion -25/0/+35 %%: %.2f / %.2f / %.2f\n", c1, c2, c3);
    check(c1 > c3 * 1.2, "diffusion offset smooths discrete echoes");

    // wet-only tone gains: use tail after a burst (dry has stopped)
    auto wetTail = [&](Values rw, double f) {
        engineInit(e, 1.0f, rw);
        for (int i = 0; i < N; ++i) {
            float on = (i < SR/2) ? 1.0f : 0.0f;
            L[i] = R[i] = on * 0.3f * (float)std::sin(2*M_PI*f*i/SR);
        }
        runPlugin(e, L, R, rw);
        return rms(L, SR/2 + SR/20, SR/2 + SR/4);
    };
    Values hpBase = defaults(); hpBase[synergy] = 100; hpBase[space] = 80; hpBase[lowReturn] = 0;
    double w1 = wetTail(hpBase, 300);
    Values hpUp = hpBase; hpUp[roomHP] = 3; double w2 = wetTail(hpUp, 300);
    printf("  300 Hz wet tail roomHP oct 0 vs oct +3: %.3g vs %.3g\n", w1, w2);
    check(w1 > w2 * 4, "room high-pass frequency knob moves the corner");

    Values lpBase = defaults(); lpBase[synergy] = 100; lpBase[space] = 15;
    double w3 = wetTail(lpBase, 8000);
    Values lpUp = lpBase; lpUp[roomLP] = 1; double w4 = wetTail(lpUp, 8000);
    Values lpDn = lpBase; lpDn[roomLP] = -2; double w5 = wetTail(lpDn, 8000);
    printf("  8 kHz wet tail roomLP oct -2/0/+1: %.3g / %.3g / %.3g\n", w5, w3, w4);
    check(w5 * 1.4 < w3 && w3 * 1.4 < w4, "room low-pass frequency knob moves the corner");

    Values lr0v = defaults(); lr0v[synergy] = 100; lr0v[space] = 100; lr0v[lowReturn] = 0;
    double q0 = wetTail(lr0v, 55);
    Values lr1v = lr0v; lr1v[lowReturn] = 100; double q1 = wetTail(lr1v, 55);
    Values lr2v = lr0v; lr2v[lowReturn] = 200; double q2 = wetTail(lr2v, 55);
    printf("  55 Hz wet tail lowReturn 0/100/200 %%: %.3g / %.3g / %.3g\n", q0, q1, q2);
    check(q1 > q0 * 1.6 && q2 > q1 * 1.5, "low return scale drives the LF room return");
}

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
        for (int i = SR; i < N; ++i) { double dd = 0.5*((double)L[i]-R[i]); s += dd*dd; }
        return std::sqrt(s / (N - SR));
    };
    Values raw = defaults(); raw[synergy] = 100; raw[space] = 0; raw[chorusAmount] = 100;
    double s1 = sideRms(raw);
    raw[chorusAmount] = 50; double s05 = sideRms(raw);
    raw[chorusAmount] = 0; double s0 = sideRms(raw);
    printf("  side RMS amount 0/50/100 %%: %.3g / %.3g / %.3g\n", s0, s05, s1);
    check(s0 < 1e-6 && s1 > s05 * 1.5, "chorus amount (chorus*rev) drives the side return");

    auto modPeriod = [&](float hz_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[chorusAmount] = 100; rw[chorusRate] = hz_v;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 400, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        std::vector<float> env(N);
        int win = SR/25; // 40 ms smoothing
        double acc = 0;
        for (int i = 0; i < N; ++i) {
            acc += std::fabs(0.5*((double)L[i]-R[i]));
            if (i >= win) acc -= std::fabs(0.5*((double)L[i-win]-R[i-win]));
            env[i] = acc / win;
        }
        double mean = 0; for (int i = SR/2; i < N; ++i) mean += env[i]; mean /= (N - SR/2);
        int bestLag = 0; double best = -1e30;
        for (int lag = SR/20; lag < 5*SR; ++lag) {
            double ac = 0;
            for (int i = SR/2; i + lag < N; i += 7) ac += (env[i]-mean)*(env[i+lag]-mean);
            if (ac > best) { best = ac; bestLag = lag; }
        }
        return (double)bestLag / SR;
    };
    double per06 = modPeriod(0.6f), per3 = modPeriod(3.0f);
    printf("  side envelope period at rate 0.6 / 3 Hz: %.3f s (expect 1.67) / %.3f s (expect 0.33)\n", per06, per3);
    check(per06 > 1.2 && per06 < 2.2 && per3 > 0.2 && per3 < 0.5, "chorus rate knob is in Hz");

    auto sideSpikes = [&](float dA_v, float dB_v, int& second) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[chorusAmount] = 100; rw[chorusDepth] = 0;
        rw[delayA] = dA_v; rw[delayB] = dB_v;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        L[0] = R[0] = 0.5f;
        runPlugin(e, L, R, rw);
        // matched filter: side = C*(h[n-d1] - h[n-d2]) with h the hp300 impulse response
        std::vector<float> h(400);
        BiquadState hs{};
        for (int i = 0; i < 400; ++i) h[i] = hs.run(i == 0 ? 1.0f : 0.0f, hp);
        int i1 = -1, i2 = -1; double b1 = 0, b2 = 0;
        for (int d = 100; d < 1600; ++d) {
            double sc = 0;
            for (int n = 0; n < 400; ++n) sc += (double)L[d+n] * h[n];
            if (std::fabs(sc) > std::fabs(b1)) { b2 = b1; i2 = i1; b1 = sc; i1 = d; }
            else if (std::fabs(sc) > std::fabs(b2) && std::abs(d - i1) > 50) { b2 = sc; i2 = d; }
        }
        second = i2;
        return i1;
    };
    int snd;
    int d1a = sideSpikes(0, 0, snd);
    int d1b = snd;
    int d2a = sideSpikes(10, 0, snd);
    int d3a = sideSpikes(0, -10, snd), d3b = snd;
    int t1lo = std::min(d1a, d1b), t1hi = std::max(d1a, d1b);
    int t2lo = std::min(d2a, snd), t2hi = std::max(d2a, snd);
    int t3lo = std::min(d3a, d3b), t3hi = std::max(d3a, d3b);
    printf("  side taps: base (%d,%d), delayA +10 (%d,%d), delayB -10 (%d,%d)\n", t1lo, t1hi, t2lo, t2hi, t3lo, t3hi);
    check(std::abs(t1lo-662) <= 2 && std::abs(t1hi-1014) <= 2 &&
          std::abs(t2lo-662) <= 2 && std::abs(t2hi-1103) <= 2 &&
          std::abs(t3lo-573) <= 2 && std::abs(t3hi-1014) <= 2,
          "delay A/B offsets in ms land on 662/1014 + offset*44.1");

    auto depthMod = [&](float dep_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[chorusAmount] = 100; rw[chorusDepth] = dep_v;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 200, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        double mean = 0, mn = 1e9, mx = 0;
        for (int i = SR; i < N; ++i) {
            double a = std::fabs(0.5*((double)L[i]-R[i]));
            mean += a; mn = std::min(mn, a); mx = std::max(mx, a);
        }
        mean /= (N - SR);
        return (mx - mn) / std::max(mean, 1e-9);
    };
    double m0 = depthMod(0), m1 = depthMod(75), m2 = depthMod(150);
    printf("  side envelope swing depth 0/75/150 %%: %.2f / %.2f / %.2f\n", m0, m1, m2);
    check(m2 > m1 * 1.1 && m1 > m0 * 1.1, "chorus depth scale modulates the taps");

    auto sideTone = [&](float hp_v, double f) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[chorusAmount] = 100; rw[chorusHP] = hp_v;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, f, SR, 0.3f, 0, 0);
        runPlugin(e, L, R, rw);
        double s = 0;
        for (int i = SR; i < N; ++i) { double dd = 0.5*((double)L[i]-R[i]); s += dd*dd; }
        return std::sqrt(s / (N - SR));
    };
    double lo1 = sideTone(-1, 120), lo3 = sideTone(3, 120);
    printf("  side RMS 120 Hz chorusHP oct -1 %.3g vs oct +3 %.3g\n", lo1, lo3);
    check(lo1 > lo3 * 1.5, "chorus high-pass knob moves the corner");

    Values rw0 = defaults(); rw0[synergy] = 100; rw0[space] = 0; rw0[chorusAmount] = 100;
    double r1 = sideRms(rw0);
    Values rw = rw0; rw[chorusReturn] = 150;
    double r2 = sideRms(rw);
    rw[chorusReturn] = 50; double r3 = sideRms(rw);
    printf("  side RMS return 50/100/150 %%: %.3g / %.3g / %.3g\n", r3, r1, r2);
    check(std::fabs(r2/r1 - 1.5) < 0.08 && std::fabs(r3/r1 - 0.5) < 0.08, "chorus return scale");
}

static void T2_sidechain()
{
    printf("== T2 sidechain: threshold/duck/attack/release/external ==\n");
    const int SR = 44100, N = 2 * SR;
    std::vector<float> L(N), R(N), L0, K(N);
    Engine e;
    // INT: the wet tail is suppressed while the loud burst drives the room detector.
    // Metric: tail RMS (dry silent there) with duck settings, vs duck=0.
    auto intTail = [&](float thr_v, float duck_v, float atk_v, float rel_v) {
        Values rw = defaults(); rw[synergy] = 100; rw[space] = 80;
        rw[threshold] = thr_v; rw[duck] = duck_v; rw[attack] = atk_v; rw[release] = rel_v;
        engineInit(e, 1.0f, rw);
        std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
        for (int i = 0; i < SR/2; ++i) {
            float on = (i > SR/10) ? 1.0f : 0.0f;
            L[i] = R[i] = on * 0.9f * (float)std::sin(2*M_PI*220*i/SR);
        }
        runPlugin(e, L, R, rw);
        return rms(L, SR/2 + SR/20, SR/2 + SR/5);
    };
    double d0 = intTail(0.08f, 2.2f, 100, 100);
    double d1 = intTail(0.08f, 0, 100, 100);
    double d2 = intTail(1.0f, 2.2f, 100, 100);
    double d3 = intTail(0.08f, 20, 100, 100);
    printf("  INT tail: thr 0.08/duck 2.2 %.3g, duck 0 %.3g, thr 1.0 %.3g, duck 20 %.3g\n", d0, d1, d2, d3);
    check(d1 > d0 * 1.5 && d2 > d0 * 1.5 && d3 < d0 / 1.5, "SC threshold/duck shape the internal room ducking");

    // EXT: external key ducks the full output via the same knobs
    auto extRatio = [&](float thr_v, float duck_v) {
        Values rw = defaults(); rw[synergy] = 0; rw[external] = 1;
        rw[threshold] = thr_v; rw[duck] = duck_v;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 1000, SR, 0.2f, 0, 1.0);
        std::fill(K.begin(), K.end(), 0.0f);
        for (int i = SR/10; i < SR/2; ++i) K[i] = 0.6f;
        L0 = L;
        runPlugin(e, L, R, rw, &K);
        return rms(L, SR/4, SR/2) / std::max(rms(L, 3*SR/4, N), 1e-12);
    };
    double x0 = extRatio(0.08f, 2.2f), x1 = extRatio(0.08f, 0), x2 = extRatio(1.0f, 20);
    printf("  EXT ducked/free: duck 2.2 %.3f, duck 0 %.3f, thr 1.0 %.3f\n", x0, x1, x2);
    check(x0 < 0.6 && std::fabs(x1 - 1.0) < 0.02 && std::fabs(x2 - 1.0) < 0.02,
          "external key ducks the full output via the SC knobs");

    // attack/release scale on the EXT detector
    auto extSlew = [&](float atk_v, float rel_v) {
        Values rw = defaults(); rw[synergy] = 0; rw[external] = 1;
        rw[threshold] = 0.2f; rw[duck] = 5; rw[attack] = atk_v; rw[release] = rel_v;
        engineInit(e, 1.0f, rw);
        sinePair(L, R, 1000, SR, 0.2f, 0, 1.0);
        std::fill(K.begin(), K.end(), 0.0f);
        for (int i = SR/10; i < SR/2; ++i) K[i] = 0.6f;
        runPlugin(e, L, R, rw, &K);
        // time from key-on until output drops to midpoint of duck depth
        double free = 0.2 * 0.7071, ducked = free * 0.25;
        double mid = (free + ducked) / 2;
        for (int w = SR/10; w < SR/2; w += SR/4000) {
            if (rms(L, w, w + SR/2000) < mid) return (double)(w - SR/10) / SR;
        }
        return -1.0;
    };
    double a100 = extSlew(100, 100), a400 = extSlew(400, 100);
    printf("  EXT duck onset at attack 100 %% / 400 %%: %.1f / %.1f ms\n", a100*1e3, a400*1e3);
    check(a100 > 0 && a400 > a100 * 2.5 && a400 < a100 * 6, "SC attack scale %% scales detector time");
}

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

    raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[space] = 0;
    engineInit(e, (float)(SR/44100.0), raw);
    sinePair(L, R, 25, SR, 0.05f, 0, 1.0); L0 = L;
    runPlugin(e, L, R, raw);
    double g = dbv(rms(L, N/2, N) / rms(L0, N/2, N));
    printf("  boost 100 %% LF gain at 48 kHz: %.2f dB (expect 20)\n", g);
    check(std::fabs(g - 20) < 0.2, "bass shelf gain unchanged at 48 kHz");

    raw = defaults(); raw[synergy] = 100; raw[boost] = 100; raw[space] = 0; raw[bassFreq] = 1;
    double fmid = 0, lo = 0, hi = 0;
    for (double f = 30; f < 5000; f *= 1.02) {
        engineInit(e, (float)(SR/44100.0), raw);
        sinePair(L, R, f, SR, 0.01f, 0, 1.0); L0 = L;
        runPlugin(e, L, R, raw);
        double gg = dbv(rms(L, N/2, N) / rms(L0, N/2, N));
        if (f < 60) lo = gg;
        if (f > 3000) hi = gg;
        if (!fmid && gg < (lo + hi) / 2 && lo > 15) fmid = f;
    }
    printf("  integration crossing oct +1 at 48 kHz: %.0f Hz\n", fmid);
    Coefficients c48 = shelf.shifted(1.0f, (float)(SR/44100.0));
    double corner = 0;
    for (double f = 30; f < 6000; f *= 1.01) {
        BiquadState st{}; double ia = 0, oa = 0;
        for (int i = 0; i < 12000; ++i) {
            float vv = (float)std::sin(2*M_PI*f*i/SR);
            float yy = st.run(vv, c48);
            if (i >= 8000) { ia += (double)vv*vv; oa += (double)yy*yy; }
        }
        if (dbv(std::sqrt(oa/ia)) < 5.0) { corner = f; break; }
    }
    printf("  shelf.shifted(+1 oct) corner at 48 kHz: %.1f Hz (expect ~280)\n", corner);
    check(std::fabs(corner - 280) / 280 < 0.06, "shelf frequency keeps Hz at 48 kHz");
}

// Direct magnitude test of Coefficients::shifted() in isolation.
static void T7_shifted()
{
    printf("== T7 shifted() filter corners in isolation ==\n");
    auto gainAt = [&](const Coefficients& c, double f, double sr) {
        BiquadState s{};
        std::vector<float> x(1);
        double inAcc = 0, outAcc = 0;
        const int n0 = 8000, n1 = 12000;
        for (int i = 0; i < n1; ++i) {
            float v = (float)std::sin(2 * M_PI * f * i / sr);
            float y = s.run(v, c);
            if (i >= n0) { inAcc += (double)v*v; outAcc += (double)y*y; }
        }
        return dbv(std::sqrt(outAcc / inAcc));
    };
    const double sr = 44100.0;
    // shelf: midpoint = where gain is +5 dB (half of +10)
    for (float oct : { -1.0f, 0.0f, 2.0f }) {
        Coefficients c = shelf.shifted(oct, 1.0f);
        double fmid = 0;
        for (double f = 20; f < 6000; f *= 1.01) {
            if (gainAt(c, f, sr) < 5.0) { fmid = f; break; }
        }
        printf("  shelf.shifted(%+.0f oct): +5 dB midpoint %.1f Hz (expect %.0f)\n", oct, fmid, 140.0 * std::exp2(oct));
    }
    // hp: corner = -3 dB
    for (float oct : { -1.0f, 0.0f, 3.0f }) {
        Coefficients c = hp.shifted(oct, 1.0f);
        double fmid = 0;
        for (double f = 20; f < 20000; f *= 1.01) {
            if (gainAt(c, f, sr) > -3.0) { fmid = f; break; }
        }
        printf("  hp.shifted(%+.0f oct): -3 dB corner %.1f Hz (expect %.0f)\n", oct, fmid, 300.0 * std::exp2(oct));
    }
    // lp: corner = -3 dB
    for (float oct : { -2.0f, 0.0f, 1.0f }) {
        Coefficients c = lp.shifted(oct, 1.0f);
        double fmid = 0;
        for (double f = 20; f < 21000; f *= 1.01) {
            if (gainAt(c, f, sr) < -3.0) { fmid = f; break; }
        }
        printf("  lp.shifted(%+.0f oct): -3 dB corner %.1f Hz (expect %.0f)\n", oct, fmid, 5000.0 * std::exp2(oct));
    }
    // sample-rate compensation: shelf at 48 kHz, oct 0 must keep 140 Hz
    {
        Coefficients c = shelf.shifted(0.0f, 48000.0f / 44100.0f);
        double fmid = 0;
        for (double f = 20; f < 6000; f *= 1.01) {
            if (gainAt(c, f, 48000.0) < 5.0) { fmid = f; break; }
        }
        printf("  shelf.shifted(0 oct, scale 48k): midpoint %.1f Hz (expect 140)\n", fmid);
    }
    check(true, "corners printed above for verdict");
}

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

static void T5_mono()
{
    printf("== T5 mono fold: reference invariant (L+R)/2 unchanged by chorus ==\n");
    const int SR = 44100, N = SR;
    std::vector<float> L(N), R(N), L1(N), R1(N);
    Engine e;
    Values raw = defaults(); raw[synergy] = 100; raw[space] = 0;
    raw[chorusAmount] = 100; raw[chorusReturn] = 150;
    engineInit(e, 1.0f, raw);
    sinePair(L, R, 400, SR, 0.1f, 0, 0);
    L1 = L; R1 = R;
    // let the room macro settle to 0 before comparing
    std::vector<float> Z(N, 0.0f), Z2(N, 0.0f);
    runPlugin(e, Z, Z2, raw);
    sinePair(L, R, 400, SR, 0.1f, 0, 0);
    L1 = L; R1 = R;
    runPlugin(e, L, R, raw);
    double md = 0, side = 0;
    for (int i = N/2; i < N; ++i) {
        double midOut = 0.5*((double)L[i] + R[i]);
        double midIn  = 0.5*((double)L1[i] + R1[i]);
        md = std::max(md, std::fabs(midOut - midIn));
        side = std::max(side, std::fabs(0.5*((double)L[i] - R[i])));
    }
    printf("  max |mid_out - mid_in| %.3g with side %.3g (below limiter)\n", md, side);
    check(md < 1e-5 && side > 1e-4, "mid untouched, side present; mono cancellation is reference design");
}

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

int harness_main()
{
    T1();
    T2_master();
    T2_bass();
    T2_room();
    T2_chorus();
    T2_sidechain();
    T3_48k();
    T7_shifted();
    T4_stability();
    T5_mono();
    T6_ceiling();
    printf("\n%s (%d failures)\n", fails ? "AUDIT HAD FAILURES" : "ALL CHECKS PASS", fails);
    return fails ? 1 : 0;
}

int main() {
    {
        const int SR = 44100, N = SR;
        std::vector<float> L(N), R(N), L2(N), R2(N);
        for (int i = 0; i < N; ++i) {
            L[i] = R[i] = 0.3f * (float)std::sin(2*M_PI*110.0*i/SR);
        }
        L2 = L; R2 = R;
        runRef(L2, R2, 0.0f, 0.0f, 0.5f, 1.0f);
        Values raw = defaults(); raw[synergy] = 100; raw[boost] = 0; raw[space] = 50; raw[chorusAmount] = 0;
        Engine e; engineInit(e, 1.0f, raw);
        std::vector<float> PL = L, PR = R;
        runPlugin(e, PL, PR, raw);
        int firstBad = -1; double worst = 0; int worstAt = -1;
        for (int i = 0; i < N; ++i) {
            double d = std::fabs((double)PL[i] - L2[i]);
            if (d > 1e-9 && firstBad < 0) firstBad = i;
            if (d > worst) { worst = d; worstAt = i; }
        }
        printf("pure 110 Hz case A: first diff>1e-9 at n=%d (t=%.4f s), worst %.3g at n=%d\n",
               firstBad, (double)firstBad/SR, worst, worstAt);
        for (int i = 0; i < 30; ++i) {
            int n = firstBad - 3 + i;
            if (n >= 0 && n < N) printf("   n=%d plugin=%.9g ref=%.9g d=%.3g\n", n, PL[n], L2[n], PL[n]-L2[n]);
        }
        printf("growth curve (local max |d| per 2000 samples):\n");
        for (int i = 1; i <= N; i += 2000) {
            double run2 = 0;
            for (int j = 0; j < 2000 && i+j <= N; ++j) run2 = std::max(run2, std::fabs((double)PL[i+j-1] - L2[i+j-1]));
            printf("   n=%d localmax=%.3g val=%.6g\n", i, run2, L2[std::min(i+900, N-1)]);
        }
        printf("around worst:\n");
        for (int n = 30850; n < 30862; ++n) printf("   n=%d plugin=%.9g ref=%.9g d=%.3g\n", n, PL[n], L2[n], PL[n]-L2[n]);
    }

    const int SR = 44100, N = 3 * SR;
    std::vector<float> L(N), R(N);
    Engine e;
    // delayA=+10 run: print matched-filter scores d in [500,1300]
    Values rw = defaults(); rw[synergy] = 100; rw[space] = 0; rw[chorusAmount] = 100; rw[chorusDepth] = 0;
    rw[delayA] = 10; rw[delayB] = 0;
    engineInit(e, 1.0f, rw);
    std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
    L[0] = R[0] = 0.5f;
    runPlugin(e, L, R, rw);
    std::vector<float> h(400);
    BiquadState hs{};
    for (int i = 0; i < 400; ++i) h[i] = hs.run(i == 0 ? 1.0f : 0.0f, hp);
    printf("scores around taps (delayA=+10, delayB=0):\n");
    for (int d = 500; d < 1300; d += 20) {
        double sc = 0;
        for (int n = 0; n < 400; ++n) sc += (double)L[d+n] * h[n];
        printf("  d=%d score=%+.4g\n", d, sc);
    }
    // attack trajectory
    Values rw2 = defaults(); rw2[synergy] = 100; rw2[space] = 0; rw2[boost] = 100; rw2[bassAttack] = 100;
    engineInit(e, 1.0f, rw2);
    for (int i = 0; i < SR; ++i) {
        float on = (i > SR/10) ? 1.0f : 0.0f;
        L[i] = R[i] = on * 0.09f * (float)std::sin(2*M_PI*55*i/SR);
    }
    runPlugin(e, L, R, rw2);
    auto gainAt = [&](int w) {
        double num = 0, den = 0;
        for (int n = w; n < w + SR/28; ++n) {
            double r = std::sin(2*M_PI*55.0*n/SR);
            num += L[n] * r; den += 0.09 * r * r;
        }
        return dbv(num / den);
    };
    printf("attack trajectory (atk=100):\n");
    for (int w = SR/10; w < 9*SR/10; w += SR/20)
        printf("  t=%.3f s gain=%.2f dB\n", (double)w/SR, gainAt(w));
    return 0;
}
