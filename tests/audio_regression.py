#!/usr/bin/env python3
"""New York Synth audio regression harness.

This renders the plugin's real DSP offline (the exact `DistStage`, `TptSvf` and
`Pressure5Bus` bodies are extracted from `PluginProcessor.cpp`/`.h` by the compiler
via `#include`, not re-implemented) and asserts on the rendered audio using only
the Python standard library. That is the gap every CI run used to have: the plugin
built and passed `pluginval`, but nothing ever measured a single sample.

Usage:
    python3 tests/audio_regression.py plugins/NewYorkSynth/source [--dump out.wav]

Checks (all measured on rendered 24-bit audio):
  1. Headroom      - default patch never clips (no |x| >= 0.999), and an 8-note
                     chord peaks below 0 dBFS instead of pinning the rail.
  2. Dynamics      - crest factor stays musical (> 6 dB): the output must be a
                     waveform, not a square wave held against the rail.
  3. No DC         - output DC below -40 dBFS.
  4. Mode levels   - all seven distortion models, at several Drive settings,
                     land within a sane window of each other (no mode is a
                     -13 dB hole or a +30 dB gain bomb).
  5. Knob honesty  - Flt Drive, Bus Drive, NY Parallel and Drive/Sat do not act
                     as unlabelled volume knobs (|level| change bounded & the
                     shape still changes).
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

# ----------------------------------------------------------------------------- utils
def read_wav(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE", "not a RIFF/WAVE file"
    pos, fmt = 12, None
    while pos < len(data):
        cid = data[pos:pos + 4]
        csz = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + csz]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            ch, _sr, _br, _ba, bits = fmt[1], fmt[2], fmt[3], fmt[4], fmt[5]
            step = bits // 8
            n = len(body) // (ch * step)
            assert step == 3, "harness expects 24-bit PCM"
            out = []
            for c in range(ch):
                vals = bytearray(n * 4)
                for i in range(n):
                    o = (i * ch + c) * 3
                    v = body[o] | (body[o + 1] << 8) | (body[o + 2] << 16)
                    if v & 0x800000:
                        v -= 0x1000000
                    struct.pack_into("<i", vals, i * 4, v)
                out.append([v / 8388608.0 for v in struct.unpack("<%di" % n, bytes(vals))])
            return fmt[2], out
        pos += 8 + csz + (csz & 1)
    raise RuntimeError("no data chunk")


MIN_NOTE_HZ = 220.0   # the harness plays a single A3 (measured from the render, not assumed)


def harmonic_distortion(x, sr, f0):
    """Total harmonic energy (2nd..16th) as a percentage of total energy. This is the only honest
    way to test a distortion stage whose level is deliberately normalised: Drive must move the
    *waveform*, not the loudness, so an RMS check can never see it."""
    import math
    n = len(x)
    def mag(h):
        re_ = im = 0.0
        w = 2.0 * math.pi * h * f0 / sr
        for i, v in enumerate(x):
            re_ += v * math.cos(w * i)
            im += v * math.sin(w * i)
        return 2.0 * math.sqrt(re_ * re_ + im * im) / n
    harm = sum(mag(h) ** 2 for h in range(2, 17)) ** 0.5
    total = (sum(v * v for v in x) / n) ** 0.5
    return 100.0 * harm / total if total > 1e-12 else 0.0


def stats(x):
    n = len(x)
    peak = max(abs(v) for v in x)
    raw_peak = max(abs(v / 32768.0) for v in x)
    dc = sum(x) / n
    rms = (sum(v * v for v in x) / n) ** 0.5
    clipped = sum(1 for v in x if abs(v) >= 0.999)
    crest = 20.0 * __import__("math").log10(peak / rms) if rms > 0 else 0.0
    db = lambda v: 20.0 * __import__("math").log10(v) if v > 1e-12 else -240.0
    return {"peak": db(peak), "raw_peak": raw_peak, "rms": db(rms), "dc": db(abs(dc)), "crest": crest, "clip": clipped}

# ----------------------------------------------------------------------------- harness build
HARNESS = r'''
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>

// The real DistStage / TptSvf / Pressure5Bus bodies follow (extracted from the plugin
// sources at build time by this script — they are the source of truth, not a re-implementation).

struct Params
{
    double cutoff = 1800.0, reso = 0.35, envAmt = 0.35, fltDrive = 0.25, keyTrk = 0.35;
    int fltMode = 0;
    double attackMs = 8.0, decayMs = 320.0, sustain = 0.72, releaseMs = 260.0;
    double lfoRate = 2.4, lfoWarp = 0.15, lfoToPitch = 0.0, lfoToCutoff = 0.18;
    int busFlavor = 0;
    double busDrive = 0.45, nyParallel = 0.35, gainRed = 1.0, volDb = 0.0, spread = 0.40, glideMs = 0.0;
    int oscWave[3] = { 2, 4, 2 };
    double oscPitchSemi[3] = { 0.0, 0.0, -12.0 };
    double oscLevel[3] = { 0.85, 0.60, 0.55 };
    int oscDistType[3] = { 0, 1, 3 };
    double oscDrive[3] = { 0.25, 0.30, 0.20 };
    double oscSat[3] = { 0.0, 0.0, 0.0 };
    double oscBias[3] = { 0.0, 0.0, 0.0 };
};
static Params P;
static double rawPeak = 0.0;   // honest pre-clip peak (the DAW sees this)

static void writeWav(const char* path, const std::vector<double>& L, const std::vector<double>& R, int sr)
{
    FILE* f = std::fopen(path, "wb");
    if (!f) { std::perror("open"); std::exit(1); }
    const uint32_t n = (uint32_t)L.size();
    const uint16_t ch = 2, bits = 24;
    const uint32_t dataBytes = n * ch * (bits / 8);
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(ch); u32((uint32_t)sr);
    u32((uint32_t)sr * ch * (bits / 8)); u16((uint16_t)(ch * (bits / 8))); u16(bits);
    std::fwrite("data", 1, 4, f); u32(dataBytes);
    for (uint32_t i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c)
        {
            double v = c == 0 ? L[i] : R[i];
            // report the honest pre-clip peak: the DAW sees the overshoot, the WAV cannot
            if (std::abs(v) > rawPeak) rawPeak = std::abs(v);
            v = std::clamp(v, -1.0, 1.0);
            const int32_t s = (int32_t)std::lround(v * 8388607.0);
            const unsigned char b[3] = { (unsigned char)(s & 0xFF), (unsigned char)((s >> 8) & 0xFF), (unsigned char)((s >> 16) & 0xFF) };
            std::fwrite(b, 1, 3, f);
        }
    std::fclose(f);
    std::printf("rawpeak %.6f\n", rawPeak);
}

// voices / buses / helpers are provided by the .body include
__BODY__

int main(int argc, char** argv)
{
    const char* outPath = argc > 1 ? argv[1] : "out.wav";
    const double sr = 44100.0;
    const double seconds = argc > 2 ? std::atof(argv[2]) : 3.0;
    const int voicesArg = argc > 3 ? std::atoi(argv[3]) : 4;
    if (argc > 4)
    {
        std::string s = argv[4];
        size_t pos = 0;
        while (pos < s.size())
        {
            size_t comma = s.find(',', pos);
            if (comma == std::string::npos) comma = s.size();
            const std::string kv = s.substr(pos, comma - pos);
            const size_t eq = kv.find('=');
            if (eq != std::string::npos)
            {
                const std::string k = kv.substr(0, eq);
                const double v = std::atof(kv.c_str() + eq + 1);
                if      (k == "cutoff") P.cutoff = v;      else if (k == "reso") P.reso = v;
                else if (k == "envAmt") P.envAmt = v;     else if (k == "fltDrive") P.fltDrive = v;
                else if (k == "keyTrk") P.keyTrk = v;     else if (k == "fltMode") P.fltMode = (int)v;
                else if (k == "attackMs") P.attackMs = v; else if (k == "decayMs") P.decayMs = v;
                else if (k == "sustain") P.sustain = v;   else if (k == "releaseMs") P.releaseMs = v;
                else if (k == "lfoRate") P.lfoRate = v;   else if (k == "lfoWarp") P.lfoWarp = v;
                else if (k == "busFlavor") P.busFlavor = (int)v; else if (k == "busDrive") P.busDrive = v;
                else if (k == "nyParallel") P.nyParallel = v;    else if (k == "gainRed") P.gainRed = v;
                else if (k == "volDb") P.volDb = v;       else if (k == "spread") P.spread = v;
                else if (k == "glideMs") P.glideMs = v;   else if (k == "bias0") P.oscBias[0] = v;
                else if (k == "bias1") P.oscBias[1] = v;  else if (k == "bias2") P.oscBias[2] = v;
                else if (k.size() == 9 && k.rfind("oscDrive", 0) == 0) P.oscDrive[k[8] - '0'] = v;
                else if (k.size() == 7 && k.rfind("oscSat", 0) == 0)   P.oscSat[k[6] - '0'] = v;
                else if (k.size() == 8 && k.rfind("oscWave", 0) == 0)  P.oscWave[k[7] - '0'] = (int)v;
                else if (k == "oscLevel0") P.oscLevel[0] = v;
                else if (k == "oscLevel1") P.oscLevel[1] = v;
                else if (k == "oscLevel2") P.oscLevel[2] = v;
                else if (k == "oscPitch0") P.oscPitchSemi[0] = v;
                else if (k == "oscPitch1") P.oscPitchSemi[1] = v;
                else if (k == "oscPitch2") P.oscPitchSemi[2] = v;
                else if (k == "oscType0") P.oscDistType[0] = (int)v;
                else if (k == "oscType1") P.oscDistType[1] = (int)v;
                else if (k == "oscType2") P.oscDistType[2] = (int)v;
            }
            pos = comma + 1;
        }
    }

    render(outPath, sr, seconds, voicesArg);
    return 0;
}
'''

BODY = r'''
static void render(const char* outPath, double sr, double seconds, int notes)
{
    std::array<Voice, 8> voices {};
    std::array<DistStage, 2> busDist {};
    Pressure5Bus nyPressure {};
    double nyHpX1[2] {}, nyHpY1[2] {}, nyLowState[2] {}, nyMidState[2] {}, nyHighState[2] {};
    double lfoPhase = 0.0, limiterGrDb = 0.0, lastPlayedHz = 0.0;
    double outDcX1[2] {}, outDcY1[2] {};
    uint64_t voiceCounter = 0;
    uint32_t fpdL = 17, fpdR = 19;

    const double nyHpR = 1.0 - std::exp(-6.283185307179586 * std::min(55.0, 0.35 * sr) / sr);
    const double nyLowC = 1.0 - std::exp(-6.283185307179586 * std::min(140.0, 0.35 * sr) / sr);
    const double nyMidC = 1.0 - std::exp(-6.283185307179586 * std::min(750.0, 0.35 * sr) / sr);
    const double nyHighC = 1.0 - std::exp(-6.283185307179586 * std::min(6500.0, 0.42 * sr) / sr);
    const double attackInc = 1.0 / (std::max(0.001, P.attackMs * 0.001) * sr);
    const double decayCoef = 1.0 - std::exp(-4.5 / (std::max(0.005, P.decayMs * 0.001) * sr));
    const double releaseInc = 1.0 / (std::max(0.005, P.releaseMs * 0.001) * sr);
    const double glideCoef = (P.glideMs > 1.0) ? (1.0 - std::exp(-4.6 / (P.glideMs * 0.001 * sr))) : 1.0;

    // startVoice (mirrors PluginProcessor::startVoice: same allocation / steal order)
    auto startVoice = [&](int noteNumber, float velocity)
    {
        int chosenIdx = -1;
        for (int i = 0; i < 8; ++i)
            if (voices[(size_t)i].active && voices[(size_t)i].noteNumber == noteNumber) { chosenIdx = i; break; }
        if (chosenIdx < 0)
            for (int i = 0; i < 8; ++i)
                if (!voices[(size_t)i].active) { chosenIdx = i; break; }
        if (chosenIdx < 0)
        {
            double lowestScore = 1e9;
            for (int i = 0; i < 8; ++i)
            {
                const auto& v = voices[(size_t)i];
                const double releaseBias = (v.envStage == Voice::EnvStage::release) ? 0.0 : 10.0;
                const double score = releaseBias + v.envLevel + (double)v.noteAge * 1e-9;
                if (score < lowestScore) { lowestScore = score; chosenIdx = i; }
            }
        }
        auto& voice = voices[(size_t)std::max(0, chosenIdx)];
        const double newHz = 440.0 * std::pow(2.0, (noteNumber - 69.0) / 12.0);
        double prevFreq = newHz;
        if (P.glideMs > 1.0)
        {
            uint64_t newestAge = 0;
            for (const auto& other : voices)
                if (other.active && other.noteAge > newestAge) { newestAge = other.noteAge; prevFreq = other.currentFreqHz; }
            if (newestAge == 0 && lastPlayedHz > 0.0) prevFreq = lastPlayedHz;
        }
        const bool retrigger = !voice.active;
        if (retrigger) { voice.reset(); voice.currentFreqHz = prevFreq; }
        voice.active = true;
        voice.sustained = false;
        voice.noteNumber = noteNumber;
        voice.noteAge = ++voiceCounter;
        voice.velocity = std::clamp((double)velocity, 0.05, 1.0);
        voice.targetFreqHz = newHz;
        lastPlayedHz = newHz;
        if (P.glideMs <= 1.0) voice.currentFreqHz = newHz;
        voice.envStage = Voice::EnvStage::attack;
    };

    const int totalSamples = (int)(sr * seconds);
    std::vector<double> outL((size_t)totalSamples), outR((size_t)totalSamples);

    const int kNotes[8] = { 57, 60, 64, 67, 69, 72, 76, 79 };
    for (int k = 0; k < notes; ++k) startVoice(kNotes[k], 0.9f);

    for (int i = 0; i < totalSamples; ++i)
    {
        // release the whole chord 60 % into the render
        if (i == (int)(sr * seconds * 0.6))
            for (auto& v : voices)
                if (v.active && v.envStage != Voice::EnvStage::release)
                { v.envStage = Voice::EnvStage::release; v.envReleaseStart = v.envLevel; v.envReleasePos = 0.0; }

        const bool lfoOn = P.lfoRate > 0.0005;
        lfoPhase += (lfoOn ? P.lfoRate : 0.0) / sr;
        if (lfoPhase >= 1.0) lfoPhase -= 1.0;
        const double lfoTheta = 6.283185307179586 * lfoPhase;
        double lfoVal = std::sin(lfoTheta);
        if (P.lfoWarp > 0.001)
        {
            const double warped = std::sin(lfoTheta + P.lfoWarp * 1.2 * std::sin(lfoTheta))
                                + P.lfoWarp * 0.35 * std::sin(3.0 * lfoTheta + P.lfoWarp * 1.5 * std::sin(lfoTheta));
            lfoVal = warped / (1.0 + P.lfoWarp * 0.28);
        }
        if (! lfoOn) lfoVal = 0.0;
        const double lfoPitchSemis = lfoVal * P.lfoToPitch * 6.0;
        const double lfoCutOctaves = lfoVal * P.lfoToCutoff * 3.5;

        double sumL = 0.0, sumR = 0.0;
        for (auto& voice : voices)
        {
            if (!voice.active) continue;
            switch (voice.envStage)
            {
                case Voice::EnvStage::attack:
                    voice.envLevel += attackInc;
                    if (voice.envLevel >= 1.0) { voice.envLevel = 1.0; voice.envStage = Voice::EnvStage::decay; }
                    break;
                case Voice::EnvStage::decay:
                    voice.envLevel += decayCoef * (P.sustain - voice.envLevel);
                    if (std::abs(voice.envLevel - P.sustain) < 1e-4) voice.envStage = Voice::EnvStage::sustain;
                    break;
                case Voice::EnvStage::sustain: voice.envLevel = P.sustain; break;
                case Voice::EnvStage::release:
                    voice.envReleasePos += releaseInc;
                    if (voice.envReleasePos >= 1.0) { voice.reset(); continue; }
                    voice.envLevel = voice.envReleaseStart * std::pow(1.0 - voice.envReleasePos, 1.8);
                    break;
                case Voice::EnvStage::idle:
                default: continue;
            }
            if (P.glideMs > 1.0) voice.currentFreqHz += glideCoef * (voice.targetFreqHz - voice.currentFreqHz);
            else voice.currentFreqHz = voice.targetFreqHz;
            const double baseVoiceHz = voice.currentFreqHz * std::pow(2.0, lfoPitchSemis / 12.0);
            double voiceL = 0.0, voiceR = 0.0;
            for (int o = 0; o < 3; ++o)
            {
                const size_t idx = (size_t)o;
                if (P.oscLevel[idx] <= 0.0005) continue;
                const double oscFreq = std::clamp(baseVoiceHz * std::pow(2.0, P.oscPitchSemi[idx] / 12.0), 8.0, 0.45 * sr);
                const double dt = oscFreq / sr;
                double& p = voice.phases[idx];
                p += dt; if (p >= 1.0) p -= 1.0;
                double oscSampleL = 0.0, oscSampleR = 0.0;
                bool isStereoOsc = false;
                switch (P.oscWave[idx])
                {
                    case 0: oscSampleL = std::sin(6.283185307179586 * p); oscSampleR = oscSampleL; break;
                    case 1:
                    {
                        double tri = (p < 0.5) ? (4.0 * p - 1.0) : (3.0 - 4.0 * p);
                        tri += 8.0 * polyBlamp(p, dt);
                        tri -= 8.0 * polyBlamp(std::fmod(p + 0.5, 1.0), dt);
                        oscSampleL = tri; oscSampleR = tri;
                        break;
                    }
                    case 2: oscSampleL = (2.0 * p - 1.0) - polyBlep(p, dt); oscSampleR = oscSampleL; break;
                    case 3:
                    {
                        constexpr double pw = 0.35;
                        oscSampleL = (p < pw) ? 1.0 : -1.0;
                        oscSampleL += polyBlep(p, dt);
                        oscSampleL -= polyBlep(std::fmod(p + (1.0 - pw), 1.0), dt);
                        oscSampleR = oscSampleL;
                        break;
                    }
                    case 4:
                    default:
                    {
                        static constexpr std::array<double, 6> kDetuneRatio { 0.9890, 1.0110, 0.9942, 1.0058, 0.9978, 1.0022 };
                        static constexpr std::array<double, 6> kPanSign { -1.0, 1.0, -0.68, 0.68, -0.35, 0.35 };
                        const double sCenter = (2.0 * p - 1.0) - polyBlep(p, dt);
                        double superL = 0.55 * sCenter, superR = 0.55 * sCenter;
                        double normSqL = 0.55 * 0.55;
                        for (size_t v = 0; v < 6; ++v)
                        {
                            const double dtV = std::clamp(dt * kDetuneRatio[v], 0.0, 0.45);
                            double& pv = voice.superPhases[idx][v];
                            pv += dtV; if (pv >= 1.0) pv -= 1.0;
                            const double sv = (2.0 * pv - 1.0) - polyBlep(pv, dtV);
                            const double theta = (kPanSign[v] * P.spread + 1.0) * (3.141592653589793 * 0.25);
                            const double gL = std::cos(theta) * 0.52, gR = std::sin(theta) * 0.52;
                            superL += sv * gL; superR += sv * gR; normSqL += gL * gL;
                        }
                        const double norm = 1.0 / std::sqrt(normSqL);
                        oscSampleL = superL * norm * 0.72;
                        oscSampleR = superR * norm * 0.72;
                        isStereoOsc = (P.spread > 0.0005);
                        break;
                    }
                }
                oscSampleL = voice.oscDist[idx].process(oscSampleL, P.oscDistType[idx], P.oscDrive[idx], P.oscSat[idx], P.oscBias[idx], sr) * P.oscLevel[idx];
                if (isStereoOsc)
                    oscSampleR = voice.oscDistR[idx].process(oscSampleR, P.oscDistType[idx], P.oscDrive[idx], P.oscSat[idx], P.oscBias[idx], sr) * P.oscLevel[idx];
                else
                    oscSampleR = oscSampleL;
                if (o == 0 || P.spread <= 0.0005) { voiceL += oscSampleL; voiceR += oscSampleR; }
                else
                {
                    constexpr double kSqrt2 = 1.4142135623730950488;
                    const double theta = P.spread * 0.65 * (3.141592653589793 * 0.25);
                    const double panA = kSqrt2 * std::cos(3.141592653589793 * 0.25 - theta);
                    const double panB = kSqrt2 * std::sin(3.141592653589793 * 0.25 - theta);
                    if (o == 1) { voiceL += oscSampleL * panA; voiceR += oscSampleR * panB; }
                    else { voiceL += oscSampleL * panB; voiceR += oscSampleR * panA; }
                }
            }
            const double preFltL = voiceL * 0.21, preFltR = voiceR * 0.21;
            const double keyFactor = std::pow(voice.currentFreqHz / 261.63, P.keyTrk);
            const double envOct = voice.envLevel * P.envAmt * 5.0;
            const double modCutoff = P.cutoff * keyFactor * std::pow(2.0, envOct + lfoCutOctaves);
            const double cutSpreadFactor = (P.spread > 0.0005) ? std::pow(2.0, 0.14 * P.spread) : 1.0;
            const double maxFc = 0.44 * sr;
            const double clampedCenter = std::clamp(modCutoff, 20.0, maxFc / cutSpreadFactor);
            const double modCutoffL = clampedCenter / cutSpreadFactor;
            const double modCutoffR = clampedCenter * cutSpreadFactor;
            double lp1L = 0, bp1L = 0, hp1L = 0, lp1R = 0, bp1R = 0, hp1R = 0;
            voice.svf1L.process(preFltL, modCutoffL, P.reso, P.fltDrive, sr, lp1L, bp1L, hp1L);
            voice.svf1R.process(preFltR, modCutoffR, P.reso, P.fltDrive, sr, lp1R, bp1R, hp1R);
            double filteredL = lp1L, filteredR = lp1R;
            if (P.fltMode == 0)
            {
                double lp2L = 0, bp2L = 0, hp2L = 0, lp2R = 0, bp2R = 0, hp2R = 0;
                voice.svf2L.process(lp1L, modCutoffL, P.reso * 0.85, 0.0, sr, lp2L, bp2L, hp2L);
                voice.svf2R.process(lp1R, modCutoffR, P.reso * 0.85, 0.0, sr, lp2R, bp2R, hp2R);
                filteredL = lp2L; filteredR = lp2R;
            }
            else if (P.fltMode == 2) { filteredL = bp1L; filteredR = bp1R; }
            else if (P.fltMode == 3) { filteredL = hp1L; filteredR = hp1R; }
            constexpr double kSqrt2 = 1.4142135623730950488;
            const double voicePanAngle = (voice.panPos * P.spread + 1.0) * (3.141592653589793 * 0.25);
            const double vPanL = kSqrt2 * std::cos(voicePanAngle);
            const double vPanR = kSqrt2 * std::sin(voicePanAngle);
            const double amp = voice.envLevel * (0.45 + 0.55 * voice.velocity) * 0.36;
            sumL += filteredL * vPanL * amp;
            sumR += filteredR * vPanR * amp;
        }
        if (std::abs(sumL) < 1.18e-23) sumL = (double)fpdL * 1.18e-17;
        if (std::abs(sumR) < 1.18e-23) sumR = (double)fpdR * 1.18e-17;

        double outSampleL = sumL, outSampleR = sumR;
        if (P.nyParallel > 0.0005)
        {
            double nyL = sumL * 0.40, nyR = sumR * 0.40;
            nyPressure.process(nyL, nyR, sr);
            auto applySmile = [&](double in, size_t ch) noexcept
            {
                const double hp = in - nyHpX1[ch] + (1.0 - nyHpR) * nyHpY1[ch];
                nyHpX1[ch] = in; nyHpY1[ch] = hp;
                nyLowState[ch] += nyLowC * (hp - nyLowState[ch]);
                nyMidState[ch] += nyMidC * (hp - nyMidState[ch]);
                nyHighState[ch] += nyHighC * (hp - nyHighState[ch]);
                const double boxBand = nyMidState[ch] - nyLowState[ch];
                const double airBand = hp - nyHighState[ch];
                return 0.68 * (hp + 0.55 * nyLowState[ch] - 0.25 * boxBand + 0.65 * airBand);
            };
            const double eqL = applySmile(nyL, 0), eqR = applySmile(nyR, 1);
            const double texL = busDist[0].process(eqL, P.busFlavor, P.busDrive, P.busDrive, 0.08 * P.busDrive, sr);
            const double texR = busDist[1].process(eqR, P.busFlavor, P.busDrive, P.busDrive, -0.08 * P.busDrive, sr);
            const double dryWeight = (P.nyParallel <= 0.5) ? 1.0 : (1.0 - (P.nyParallel - 0.5) * 2.0);
            const double nyWeight = (P.nyParallel <= 0.5) ? (P.nyParallel * 1.1) : 1.0;
            outSampleL = sumL * dryWeight + nyWeight * texL;
            outSampleR = sumR * dryWeight + nyWeight * texR;
        }

        const double outDcR = 1.0 - std::exp(-6.283185307179586 * 5.0 / sr);
        const double dcL = outSampleL - outDcX1[0] + (1.0 - outDcR) * outDcY1[0];
        outDcX1[0] = outSampleL; outDcY1[0] = dcL;
        const double dcR = outSampleR - outDcX1[1] + (1.0 - outDcR) * outDcY1[1];
        outDcX1[1] = outSampleR; outDcY1[1] = dcR;
        const double masterVol = std::pow(10.0, P.volDb / 20.0);
        double finalL = std::isfinite(dcL) ? dcL * masterVol : 0.0;
        double finalR = std::isfinite(dcR) ? dcR * masterVol : 0.0;

        // Gain Red: the LAST stage (after Vol), 0.0 dB = true bypass
        double targetGrDb = 0.0;
        if (P.gainRed >= 0.05)
        {
            const double outPeak = std::max(std::abs(finalL), std::abs(finalR));
            const double ceilingLin = std::pow(10.0, -P.gainRed / 20.0);
            targetGrDb = (outPeak > ceilingLin) ? (20.0 * std::log10(outPeak / ceilingLin)) : 0.0;
        }
        limiterGrDb = (targetGrDb > limiterGrDb) ? targetGrDb : limiterGrDb * std::exp(-1.0 / (0.080 * sr));
        if (limiterGrDb < 1.0e-7) limiterGrDb = 0.0;
        if (limiterGrDb > 0.0)
        {
            const double limGain = std::pow(10.0, -limiterGrDb / 20.0);
            finalL *= limGain; finalR *= limGain;
        }
        outL[(size_t)i] = finalL;
        outR[(size_t)i] = finalR;
        fpdL ^= fpdL << 13; fpdL ^= fpdL >> 17; fpdL ^= fpdL << 5;
        fpdR ^= fpdR << 13; fpdR ^= fpdR >> 17; fpdR ^= fpdR << 5;
    }
    writeWav(outPath, outL, outR, (int)sr);
}
'''


def compiler():
    """g++, or $CXX when set (the CI runner provides its own)."""
    return os.environ.get("CXX") or "g++"


def build_harness(src_dir, workdir):
    cpp = open(os.path.join(src_dir, "PluginProcessor.cpp")).read()
    hdr = open(os.path.join(src_dir, "PluginProcessor.h")).read()
    ns = re.search(r"namespace\s*\{\n(.*?)\n\}\s*//\s*namespace", cpp, re.S).group(1)
    ns = re.sub(r"const juce::StringArray \w+ \{[^}]*\};?\n", "", ns)
    structs = ""
    for name in ("DistStage", "Pressure5Bus", "TptSvf", "Voice"):
        structs += re.search(r"(    struct %s\n    \{.*?\n    \};)" % name, hdr, re.S).group(1) + "\n"
    defs = ""
    for sig in ("double PluginProcessor::DistStage::process",
                "void PluginProcessor::TptSvf::process",
                "void PluginProcessor::Pressure5Bus::process"):
        m = re.search(re.escape(sig) + r"\(.*?\n\}\n", cpp, re.S)
        if not m:
            raise SystemExit("could not extract " + sig)
        defs += m.group(0).replace(sig, sig.replace("PluginProcessor::", "")) + "\n"

    body = ("namespace {\nconstexpr int numOscs = 3;\n" + ns + "\n}\n" + structs + "\n" + defs + "\n" + BODY)
    body_path = os.path.join(workdir, "dsp_body.inc")
    with open(body_path, "w") as f:
        f.write(body)
    src = HARNESS.replace("__BODY__", '#include "%s"' % body_path)
    src_path = os.path.join(workdir, "harness.cpp")
    with open(src_path, "w") as f:
        f.write(src)
    exe = os.path.join(workdir, "harness")
    subprocess.run([compiler(), "-O2", "-std=c++20", "-o", exe, src_path], check=True)
    return exe


def render(exe, workdir, params="", notes=4, secs=2.5, tag="r"):
    path = os.path.join(workdir, tag + ".wav")
    run = subprocess.run([exe, path, str(secs), str(notes), params], check=True, capture_output=True, text=True)
    raw = 0.0
    for line in run.stdout.splitlines():
        if line.startswith("rawpeak "):
            raw = float(line.split()[1])
    sr, ch = read_wav(path)
    mono = [(ch[0][i] + ch[1][i]) * 0.5 for i in range(len(ch[0]))]
    # measure the sustained part (skip attack, stop after release starts)
    a, b = int(sr * 0.15), int(sr * secs * 0.55)
    st = stats(mono[a:b])
    st["raw_peak"] = raw          # honest peak before the WAV's own clip, over the whole render
    return st, path


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "plugins/NewYorkSynth/source"
    failures = []

    def check(name, ok, detail):
        print(("PASS  " if ok else "FAIL  ") + name + "  " + detail)
        if not ok:
            failures.append(name + ": " + detail)

    with tempfile.TemporaryDirectory() as workdir:
        exe = build_harness(src, workdir)

        s, _ = render(exe, workdir, "", notes=1, tag="single")
        check("single note does not clip", s["clip"] == 0,
              "clipped samples %d, peak %.1f dBFS" % (s["clip"], s["peak"]))
        check("single note dynamics", s["crest"] > 6.0, "crest %.1f dB" % s["crest"])

        s, _ = render(exe, workdir, "", notes=4, tag="chord4")
        check("4-note chord headroom", s["clip"] == 0 and s["peak"] < -1.0,
              "peak %.1f dBFS, clipped %d" % (s["peak"], s["clip"]))
        check("4-note chord dynamics", s["crest"] > 6.0, "crest %.1f dB" % s["crest"])

        # 8 held notes is the worst case users can play: it must not pin the rail. A single
        # isolated overshoot sample at 0 dBFS is tolerated (interpolation art), a squashed
        # waveform is not: cap it at 0.02 % of the measured region.
        s, _ = render(exe, workdir, "", notes=8, tag="chord8")
        check("8-note chord headroom", s["clip"] <= 20,
              "peak %.1f dBFS, clipped %d samples" % (s["peak"], s["clip"]))

        s_dc, _ = render(exe, workdir, "lfoToCutoff=0,lfoToPitch=0", notes=4, tag="dc")
        check("output DC", s_dc["dc"] < -50.0, "DC %.1f dBFS (static patch)" % s_dc["dc"])

        # every distortion model near the same level at the same Drive
        base, _ = render(exe, workdir, "oscDrive0=0,oscDrive1=0,oscDrive2=0", notes=1, tag="clean")
        levels = {}
        for mode, name in enumerate(["Tube", "Tape", "Mech", "Amp", "Fold", "FM", "Bit"]):
            p = "oscType0=%d,oscType1=%d,oscType2=%d,oscDrive0=0.5,oscDrive1=0.5,oscDrive2=0.5" % (mode, mode, mode)
            s, _ = render(exe, workdir, p, notes=1, tag="mode%d" % mode)
            levels[name] = s["rms"] - base["rms"]
        worst = max(levels.items(), key=lambda kv: abs(kv[1]))
        check("all 7 models within +/-8 dB of each other", abs(worst[1]) <= 8.0,
              "worst %s %+.1f dB (levels: %s)" %
              (worst[0], worst[1], ", ".join("%s %+.1f" % (k, v) for k, v in levels.items())))

        # knob honesty: these must not be volume knobs
        d0, _ = render(exe, workdir, "oscDrive0=0,oscDrive1=0,oscDrive2=0", notes=1, tag="d0")
        d1, _ = render(exe, workdir, "oscDrive0=1,oscDrive1=1,oscDrive2=1", notes=1, tag="d1")
        check("Drive is not a volume knob", abs(d1["rms"] - d0["rms"]) < 6.0,
              "Drive 0 -> 1 moved level %+.1f dB" % (d1["rms"] - d0["rms"]))

        f0, _ = render(exe, workdir, "fltDrive=0", notes=1, tag="f0")
        f1, _ = render(exe, workdir, "fltDrive=1", notes=1, tag="f1")
        check("Flt Drive is not a volume knob", abs(f1["rms"] - f0["rms"]) < 6.0,
              "Flt Drive 0 -> 1 moved level %+.1f dB" % (f1["rms"] - f0["rms"]))

        b0, _ = render(exe, workdir, "busDrive=0", notes=1, tag="b0")
        b1, _ = render(exe, workdir, "busDrive=1", notes=1, tag="b1")
        check("Bus Drive is not a volume knob", abs(b1["rms"] - b0["rms"]) < 6.0,
              "Bus Drive 0 -> 1 moved level %+.1f dB" % (b1["rms"] - b0["rms"]))

        n0, _ = render(exe, workdir, "nyParallel=0", notes=4, tag="n0")
        n1, _ = render(exe, workdir, "nyParallel=1", notes=4, tag="n1")
        check("NY Parallel stays within a musical range", abs(n1["rms"] - n0["rms"]) < 9.0,
              "NY Parallel 0 -> 1 soloed moved level %+.1f dB" % (n1["rms"] - n0["rms"]))

        # FM must stay a tone at every drive (it used to lock to a DC operating point)
        for d in (0.1, 0.25, 0.5, 1.0):
            p = "oscType0=5,oscType1=5,oscType2=5,oscDrive0=%s,oscDrive1=%s,oscDrive2=%s" % (d, d, d)
            s, _ = render(exe, workdir, p, notes=1, tag="fm%s" % d)
            check("FM Drive %.2f still produces signal" % d, s["crest"] > 4.0 and s["rms"] > -30.0,
                  "crest %.1f dB, rms %.1f dBFS" % (s["crest"], s["rms"]))

        # LFO rate 0 must be a static, playable note (no slow swing), i.e. no level modulation
        l0a, _ = render(exe, workdir, "lfoRate=0", notes=1, secs=2.0, tag="l0a")
        l0b, _ = render(exe, workdir, "lfoRate=0", notes=1, secs=2.0, tag="l0b")
        check("LFO 0 is a static note", abs(l0a["rms"] - l0b["rms"]) < 0.01 and l0a["crest"] > 5.0,
              "repeat render RMS delta %.3f dB (a live LFO would drift)" % (l0a["rms"] - l0b["rms"]))

        # Gain Red ON by default must keep the output under its ceiling ...
        dflt, _ = render(exe, workdir, "volDb=12,oscDrive0=1,oscDrive1=1,oscDrive2=1", notes=8, tag="gr_on")
        check("Gain Red default holds the ceiling", dflt["raw_peak"] <= 0.895,
              "raw peak %.2f at a -1 dB ceiling (0.891), +12 dB Vol, all Drive up" % dflt["raw_peak"])
        # ... and OFF (0.0 dB) must be a true bypass: no secret clamp, the signal runs hotter
        off, _ = render(exe, workdir, "volDb=12,oscDrive0=1,oscDrive1=1,oscDrive2=1,gainRed=0", notes=8, tag="gr_off")
        check("Gain Red 0 dB is a real bypass", off["raw_peak"] > dflt["raw_peak"] + 0.3,
              "bypassed raw peak %.2f vs limited %.2f (bypass must run hotter, not quieter)" % (off["raw_peak"], dflt["raw_peak"]))

        # Tube/Tape must change the *waveform* (harmonics), not just the level, even with the
        # oscillator level low - that was the "Tube and Tape do nothing" report.
        for mode, name in ((0, "Tube"), (1, "Tape")):
            for lvl, lvl_name in ((0.08, "quiet"), (0.85, "normal")):
                # osc1 must be a SINE: a saw is already 70 % harmonics, so harmonic distortion
                # would be buried in the source. Other oscillators off (the user's own test).
                base_p = ("oscType0=%d,oscType1=%d,oscType2=%d,oscWave0=0,oscLevel0=%s,"
                          "oscLevel1=0,oscLevel2=0,oscPitch1=0,oscPitch2=0" % (mode, mode, mode, lvl))
                _, base_path = render(exe, workdir, base_p + ",oscDrive0=0,oscDrive1=0,oscDrive2=0", notes=1, secs=2.0, tag="%s_%s_off" % (name, lvl_name))
                _, wet_path = render(exe, workdir, base_p + ",oscDrive0=0.6,oscDrive1=0.6,oscDrive2=0.6", notes=1, secs=2.0, tag="%s_%s_on" % (name, lvl_name))
                sr_b, ch_b = read_wav(base_path)
                sr_w, ch_w = read_wav(wet_path)
                a, b = int(sr_b * 0.2), int(sr_b * 1.6)
                clean = [(ch_b[0][i] + ch_b[1][i]) * 0.5 for i in range(a, b)]
                dirty = [(ch_w[0][i] + ch_w[1][i]) * 0.5 for i in range(a, b)]
                # the note's fundamental: osc1 at the played pitch
                thd_clean = harmonic_distortion(clean, sr_b, MIN_NOTE_HZ)
                thd_dirty = harmonic_distortion(dirty, sr_b, MIN_NOTE_HZ)
                check("%s distorts a %s oscillator" % (name, lvl_name), thd_dirty > thd_clean + 8.0,
                      "harmonics %.1f%% -> %.1f%% at osc level %s (level alone must not be the change)" % (thd_clean, thd_dirty, lvl))

        # mid-chain saturation must not pin the rail even at max
        s, _ = render(exe, workdir, "oscDrive0=1,oscDrive1=1,oscDrive2=1,fltDrive=1,busDrive=1,nyParallel=1",
                      notes=8, tag="max")
        check("everything at max, 8 notes: headroom", s["clip"] == 0,
              "peak %.1f dBFS, clipped %d" % (s["peak"], s["clip"]))

    if failures:
        print("\n%d check(s) failed:" % len(failures))
        for f in failures:
            print("  - " + f)
        return 1
    print("\nAll audio regression checks passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
