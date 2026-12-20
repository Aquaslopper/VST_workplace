#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>
#include "BasePluginEditor.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

const juce::StringArray kFilterChoices { "LP", "BP", "HP", "LP FAT", "LP+NT", "DBL.NT" };
const juce::StringArray kOscWaveChoices { "Saw", "Square", "Sine", "Noise" };
const juce::StringArray kOsc3WaveChoices { "Saw", "Square" };
const juce::StringArray kLfo1DestChoices { "OSC 1+2", "FILTER", "PW" };
const juce::StringArray kLfo2DestChoices { "OSC 1", "OSC MIX", "AMP" };
const juce::StringArray kModDestChoices { "PW", "LFO 1 AMT", "OSC 1 LEVEL", "OSC 2 PITCH" };

constexpr std::array<double, 12> kLfoSyncBeats {
    16.0, 8.0, 4.0, 3.0, 2.0, 1.5, 1.0, 0.75, 0.5, 0.375, 0.25, 0.125
};

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double wrap01(double p) noexcept
{
    p -= std::floor(p);
    return p < 0.0 ? p + 1.0 : p;
}

uint32_t xorshift32(uint32_t& state) noexcept
{
    if (state == 0u) state = 0x9e3779b9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

double nextBipolar(uint32_t& state) noexcept
{
    return static_cast<double>(xorshift32(state)) * (2.0 / 4294967296.0) - 1.0;
}

double polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5) return 0.0;
    if (t < dt) { const double x = t / dt; return x + x - x * x - 1.0; }
    if (t > 1.0 - dt) { const double x = (t - 1.0) / dt; return x * x + x + x + 1.0; }
    return 0.0;
}

double evalOscWave(int wave, double phase, double step, double pw, double noise) noexcept
{
    const double t = wrap01(phase);
    switch (wave)
    {
        case 0: // PolyBLEP Sawtooth
            return 2.0 * t - 1.0 - polyBlep(t, step);
        case 1: // PolyBLEP Pulse / Square
        {
            const double w = juce::jlimit(0.06, 0.94, pw);
            double s = t < w ? 1.0 : -1.0;
            s += polyBlep(t, step);
            s -= polyBlep(wrap01(t - w + 1.0), step);
            return s;
        }
        case 2: // Pure Sine (3rd oscillator shape)
            return std::sin(kTwoPi * t);
        case 3: // Noise (set noise wavetable or true white noise per W.NOISE)
        default:
            return noise;
    }
}

double envTimeSeconds(double norm, double minSec, double maxSec) noexcept
{
    const double v = juce::jlimit(0.0, 1.0, norm);
    return minSec + (maxSec - minSec) * v * v * v;
}

double cutoffHzFromNorm(double norm) noexcept
{
    const double v = juce::jlimit(0.0, 1.0, norm);
    return 25.0 * std::pow(720.0, v); // 25 Hz .. 18 kHz
}

double lfoRateHzFromNorm(double norm) noexcept
{
    const double v = juce::jlimit(0.0, 1.0, norm);
    return 0.05 * std::pow(560.0, v); // 0.05 Hz .. 28 Hz
}

float envPlayheadPos(const double aNorm, const double dNorm, const double rNorm,
                     const int stageIdx, const double stagePos) noexcept
{
    const float a = static_cast<float>(juce::jlimit(0.0, 1.0, aNorm));
    const float d = static_cast<float>(juce::jlimit(0.0, 1.0, dNorm));
    const float r = static_cast<float>(juce::jlimit(0.0, 1.0, rNorm));
    const float p = static_cast<float>(juce::jlimit(0.0, 1.0, stagePos));
    switch (stageIdx)
    {
        case 1: return p * a * 0.28f;
        case 2: return (a + p * d) * 0.28f;
        case 3: return (a + d) * 0.28f + 0.08f;
        case 4: return (a + d) * 0.28f + 0.16f + p * r * 0.28f;
        default: return -1.0f;
    }
}

void drawNoiseGlyph(juce::Graphics& g, juce::Rectangle<float> bounds, bool lit)
{
    if (bounds.getWidth() < 4.0f || bounds.getHeight() < 4.0f) return;
    const float pad = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.18f;
    const auto r = bounds.reduced(pad);
    const float x0 = r.getX(), w = r.getWidth();
    const float y0 = r.getY(), ym = r.getCentreY(), y1 = r.getBottom();

    juce::Path path;
    constexpr std::array<float, 9> xs { 0.0f, 0.13f, 0.26f, 0.39f, 0.52f, 0.65f, 0.78f, 0.90f, 1.0f };
    constexpr std::array<float, 9> ys { 0.0f, -0.95f, 0.70f, -0.45f, 1.0f, -0.82f, 0.58f, -0.35f, 0.15f };
    const float halfH = (y1 - y0) * 0.5f;
    path.startNewSubPath(x0 + xs[0] * w, ym + ys[0] * halfH);
    for (size_t i = 1; i < xs.size(); ++i)
        path.lineTo(x0 + xs[i] * w, ym + ys[i] * halfH);

    const float thickness = juce::jlimit(1.1f, 2.0f, juce::jmin(w, y1 - y0) * 0.11f);
    const juce::PathStrokeType stroke(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    g.setColour(juce::Colours::black.withAlpha(0.42f));
    g.strokePath(path, stroke, juce::AffineTransform::translation(0.0f, 0.7f));
    g.setColour(lit ? juce::Colour(0xFFE5E0D5) : juce::Colour(0xFF9F9A8E));
    g.strokePath(path, stroke);
}

void drawScrew(juce::Graphics& g, float cx, float cy, float r)
{
    g.setColour(juce::Colour(0xFF151412));
    g.fillEllipse(cx - r - 0.6f, cy - r - 0.6f, (r + 0.6f) * 2.0f, (r + 0.6f) * 2.0f);
    juce::ColourGradient metal(juce::Colour(0xFF77746C), cx - r * 0.4f, cy - r * 0.5f,
                               juce::Colour(0xFF282723), cx + r * 0.5f, cy + r * 0.6f, false);
    g.setGradientFill(metal);
    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    g.setColour(juce::Colour(0xFF181714));
    g.drawLine(cx - r * 0.65f, cy - r * 0.25f, cx + r * 0.65f, cy + r * 0.25f, 1.15f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawLine(cx - r * 0.65f, cy - r * 0.25f + 0.8f, cx + r * 0.65f, cy + r * 0.25f + 0.8f, 0.6f);
}

void drawVentGrille(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    const float slotW = 2.0f;
    const float pitch = 6.0f;
    const int count = juce::jmax(1, static_cast<int>(bounds.getWidth() / pitch));
    const float startX = bounds.getCentreX() - (static_cast<float>(count - 1) * pitch + slotW) * 0.5f;
    for (int i = 0; i < count; ++i)
    {
        const float sx = startX + static_cast<float>(i) * pitch;
        g.setColour(juce::Colour(0xFF494741).withAlpha(0.55f));
        g.fillRoundedRectangle(sx + 0.8f, bounds.getY() + 0.8f, slotW, bounds.getHeight(), 1.0f);
        g.setColour(juce::Colour(0xFF141311));
        g.fillRoundedRectangle(sx, bounds.getY(), slotW, bounds.getHeight(), 1.0f);
    }
}

void drawModuleBox(juce::Graphics& g, HardwareLookAndFeel& ui, const char* title,
                   int x, int bodyY, int w, int bodyH, int tabW = 0)
{
    constexpr int tabH = 18;
    const int tw = (tabW > 0) ? tabW : juce::jmin(w - 14, juce::jmax(76, static_cast<int>(std::strlen(title)) * 8 + 26));
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(bodyY);
    const float fw = static_cast<float>(w);
    const float fh = static_cast<float>(bodyH);
    const float ftw = static_cast<float>(tw);

    juce::Path shell;
    shell.startNewSubPath(fx, fy - static_cast<float>(tabH) + 3.0f);
    shell.quadraticTo(fx, fy - static_cast<float>(tabH), fx + 3.0f, fy - static_cast<float>(tabH));
    shell.lineTo(fx + ftw - 4.0f, fy - static_cast<float>(tabH));
    shell.quadraticTo(fx + ftw, fy - static_cast<float>(tabH), fx + ftw + 2.0f, fy - static_cast<float>(tabH) + 4.0f);
    shell.lineTo(fx + ftw + 6.0f, fy);
    shell.lineTo(fx + fw - 4.0f, fy);
    shell.quadraticTo(fx + fw, fy, fx + fw, fy + 4.0f);
    shell.lineTo(fx + fw, fy + fh - 4.0f);
    shell.quadraticTo(fx + fw, fy + fh, fx + fw - 4.0f, fy + fh);
    shell.lineTo(fx + 4.0f, fy + fh);
    shell.quadraticTo(fx, fy + fh, fx, fy + fh - 4.0f);
    shell.closeSubPath();

    juce::ColourGradient fill(juce::Colour(0xFF393833).withAlpha(0.72f), fx, fy - static_cast<float>(tabH),
                              juce::Colour(0xFF282723).withAlpha(0.78f), fx, fy + fh, false);
    g.setGradientFill(fill);
    g.fillPath(shell);

    g.setColour(juce::Colour(0xFF151412).withAlpha(0.95f));
    g.strokePath(shell, juce::PathStrokeType(1.3f));
    g.setColour(juce::Colour(0xFF52504A).withAlpha(0.45f));
    g.strokePath(shell, juce::PathStrokeType(0.8f), juce::AffineTransform::translation(0.8f, 0.8f));

    g.setColour(juce::Colour(0xFFD9D4C8));
    g.setFont(ui.makeBoldFont(10.5f));
    g.drawText(title, x + 10, bodyY - tabH + 1, tw - 14, tabH - 1, juce::Justification::centredLeft, false);
}
} // namespace

double PluginProcessor::Env::process(double dt, double aSec, double dSec, double sLevel, double rSec) noexcept
{
    switch (stage)
    {
        case EnvStage::Idle:
            level = 0.0;
            stagePos = 0.0;
            return 0.0;
        case EnvStage::Attack:
            level += dt / std::max(0.0008, aSec);
            stagePos = juce::jlimit(0.0, 1.0, level);
            if (level >= 1.0)
            {
                level = 1.0;
                stage = EnvStage::Decay;
                stagePos = 0.0;
            }
            return level;
        case EnvStage::Decay:
        {
            const double step = dt / std::max(0.002, dSec);
            stagePos = juce::jlimit(0.0, 1.0, stagePos + step);
            level -= (level - sLevel) * juce::jmin(1.0, step * 5.0);
            if (stagePos >= 1.0 || std::abs(level - sLevel) < 1.0e-4)
            {
                level = sLevel;
                stage = EnvStage::Sustain;
                stagePos = 0.0;
            }
            return level;
        }
        case EnvStage::Sustain:
            level = sLevel;
            stagePos = 0.0;
            return level;
        case EnvStage::Release:
        {
            const double step = dt / std::max(0.002, rSec);
            stagePos = juce::jlimit(0.0, 1.0, stagePos + step);
            level -= level * juce::jmin(1.0, step * 5.0);
            if (level < 1.0e-4)
            {
                level = 0.0;
                stage = EnvStage::Idle;
                stagePos = 0.0;
            }
            return level;
        }
    }
    return 0.0;
}

double PluginProcessor::Env::processAD(double dt, double aSec, double dSec) noexcept
{
    switch (stage)
    {
        case EnvStage::Idle:
            level = 0.0;
            return 0.0;
        case EnvStage::Attack:
            level += dt / std::max(0.0008, aSec);
            if (level >= 1.0)
            {
                level = 1.0;
                stage = EnvStage::Decay;
            }
            return level;
        case EnvStage::Decay:
        case EnvStage::Sustain:
        case EnvStage::Release:
            level -= level * juce::jmin(1.0, (dt / std::max(0.002, dSec)) * 5.0);
            if (level < 1.0e-4)
            {
                level = 0.0;
                stage = EnvStage::Idle;
            }
            return level;
    }
    return 0.0;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    // Build deterministic cyclic noise wavetable used when W.NOISE is off.
    uint32_t tblSeed = 0x243f6a88u;
    for (auto& s : noiseTable)
        s = nextBipolar(tblSeed);

    auto addF = [&](Param idx, const char* id, const char* name, float minV, float maxV, float defV, float step = 0.0f)
    {
        juce::NormalisableRange<float> range(minV, maxV, step);
        auto* p = new juce::AudioParameterFloat({ id, 1 }, name, range, defV);
        addParameter(p);
        allParams[idx] = p;
        return p;
    };
    auto addB = [&](Param idx, const char* id, const char* name, bool defV)
    {
        auto* p = new juce::AudioParameterBool({ id, 1 }, name, defV);
        addParameter(p);
        allParams[idx] = p;
        return p;
    };
    auto addC = [&](Param idx, const char* id, const char* name, const juce::StringArray& choices, int defIdx)
    {
        auto* p = new juce::AudioParameterChoice({ id, 1 }, name, choices, defIdx);
        addParameter(p);
        allParams[idx] = p;
        return p;
    };

    pFltMode   = addC(fltMode,   "flt_mode",   "Filter Mode",   kFilterChoices, 0);
    pFltCutoff = addF(fltCutoff, "flt_cutoff", "Filter Cutoff", 0.0f, 1.0f, 0.56f);
    pFltReso   = addF(fltReso,   "flt_reso",   "Filter Reso",   0.0f, 1.0f, 0.28f);
    pFltEnv    = addF(fltEnvAmt, "flt_env",    "Filter Env",    0.0f, 1.0f, 0.58f);
    pFltKey    = addF(fltKey,    "flt_key",    "Filter KeyTrk", 0.0f, 1.0f, 0.45f);

    pOsc1Wave   = addC(osc1Wave,   "osc1_wave",   "OSC 1 Wave",   kOscWaveChoices, 0);
    pOsc1Coarse = addF(osc1Coarse, "osc1_coarse", "OSC 1 Coarse", -36.0f, 36.0f, 0.0f, 1.0f);
    pOsc1Fine   = addF(osc1Fine,   "osc1_fine",   "OSC 1 Fine",   -100.0f, 100.0f, 0.0f);

    pOsc2Wave   = addC(osc2Wave,   "osc2_wave",   "OSC 2 Wave",   kOscWaveChoices, 0);
    pOsc2Coarse = addF(osc2Coarse, "osc2_coarse", "OSC 2 Coarse", -36.0f, 36.0f, 0.0f, 1.0f);
    pOsc2Fine   = addF(osc2Fine,   "osc2_fine",   "OSC 2 Fine",   -100.0f, 100.0f, 10.0f);

    pOscMix  = addF(oscMix,  "osc_mix", "OSC Mix", 0.0f, 1.0f, 0.50f);
    pRingMod = addB(ringMod, "ringmod", "Ring Mod", false);

    pOsc3Wave = addC(osc3Wave, "osc3_wave", "OSC 3 Wave", kOsc3WaveChoices, 0);
    pOsc3Amt  = addF(osc3Amt,  "osc3_amt",  "OSC 3 Amt",  0.0f, 1.0f, 0.0f); // zero by default
    pOscPw    = addF(oscPw,    "osc_pw",    "Pulse Width", 0.0f, 1.0f, 0.0f); // max left = default 50% square
    pOscFm    = addF(oscFm,    "osc_fm",    "FM Depth",   0.0f, 1.0f, 0.0f);

    pAmpAtk = addF(ampAtk, "amp_atk", "Amp Attack",  0.0f, 1.0f, 0.14f);
    pAmpDec = addF(ampDec, "amp_dec", "Amp Decay",   0.0f, 1.0f, 0.42f);
    pAmpSus = addF(ampSus, "amp_sus", "Amp Sustain", 0.0f, 1.0f, 0.72f);
    pAmpRel = addF(ampRel, "amp_rel", "Amp Release", 0.0f, 1.0f, 0.34f);

    pFltAtk  = addF(fltAtk,  "flt_atk",  "Filter Attack",  0.0f, 1.0f, 0.12f);
    pFltDec  = addF(fltDec,  "flt_dec",  "Filter Decay",   0.0f, 1.0f, 0.46f);
    pFltSus  = addF(fltSus,  "flt_sus",  "Filter Sustain", 0.0f, 1.0f, 0.28f);
    pFltRel  = addF(fltRel,  "flt_rel",  "Filter Release", 0.0f, 1.0f, 0.36f);
    pEnvLink = addB(envLink, "env_link", "Filter Env Link", false);

    pLfo1Amt   = addF(lfo1Amt,   "lfo1_amt",   "LFO 1 Amount", 0.0f, 1.0f, 0.0f);
    pLfo1Rate  = addF(lfo1Rate,  "lfo1_rate",  "LFO 1 Rate",   0.0f, 1.0f, 0.42f);
    pLfo1Delay = addF(lfo1Delay, "lfo1_delay", "LFO 1 Delay",  0.0f, 1.0f, 0.0f);
    pLfo1Wave  = addC(lfo1Wave,  "lfo1_wave",  "LFO 1 Wave",   kOscWaveChoices, 2);
    pLfo1Dest  = addC(lfo1Dest,  "lfo1_dest",  "LFO 1 Dest",   kLfo1DestChoices, 0);
    pLfo1Sync  = addB(lfo1Sync,  "lfo1_sync",  "LFO 1 Sync",   false);
    pLfo1Reset = addB(lfo1Reset, "lfo1_reset", "LFO 1 Reset",  true);

    pLfo2Amt   = addF(lfo2Amt,   "lfo2_amt",   "LFO 2 Amount", 0.0f, 1.0f, 0.0f);
    pLfo2Rate  = addF(lfo2Rate,  "lfo2_rate",  "LFO 2 Rate",   0.0f, 1.0f, 0.38f);
    pLfo2Delay = addF(lfo2Delay, "lfo2_delay", "LFO 2 Delay",  0.0f, 1.0f, 0.0f);
    pLfo2Wave  = addC(lfo2Wave,  "lfo2_wave",  "LFO 2 Wave",   kOscWaveChoices, 2);
    pLfo2Dest  = addC(lfo2Dest,  "lfo2_dest",  "LFO 2 Dest",   kLfo2DestChoices, 0);
    pLfo2Sync  = addB(lfo2Sync,  "lfo2_sync",  "LFO 2 Sync",   false);
    pLfo2Reset = addB(lfo2Reset, "lfo2_reset", "LFO 2 Reset",  true);

    pModAtk  = addF(modAtk,  "mod_atk",  "Mod Attack", 0.0f, 1.0f, 0.08f);
    pModDec  = addF(modDec,  "mod_dec",  "Mod Decay",  0.0f, 1.0f, 0.38f);
    pModAmt  = addF(modAmt,  "mod_amt",  "Mod Amount", -1.0f, 1.0f, 0.0f);
    pModDest = addC(modDest, "mod_dest", "Mod Dest",   kModDestChoices, 0);

    pVelAmp = addF(velAmp, "vel_amp", "Vel Amp",    0.0f, 1.0f, 0.65f);
    pVelFlt = addF(velFlt, "vel_flt", "Vel Filter", 0.0f, 1.0f, 0.40f);

    pOutTone     = addF(outTone,     "out_tone",      "Output Tone",   0.0f, 1.0f, 0.50f);
    pOutDrive    = addB(outDrive,    "out_drive",     "Output Drive",  false);
    pOutDriveAmt = addF(outDriveAmt, "out_drive_amt", "Drive Amount",  0.0f, 1.0f, 0.35f);
    pOutVol      = addF(outVol,      "out_vol",       "Output Volume", 0.0f, 1.0f, 0.72f);

    pOptDual   = addB(optDual,   "opt_dual",   "Dual Voice",  false);
    pOptAnalog = addB(optAnalog, "opt_analog", "Analog Mode", true);
    pOptWNoise = addB(optWNoise, "opt_wnoise", "White Noise", false);

    reset();
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = (sampleRate > 0.0 && finiteValue(sampleRate)) ? sampleRate : 44100.0;
    const juce::dsp::ProcessSpec spec { currentSampleRate,
                                       static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)), 1 };
    for (auto& voice : voices)
        for (auto& layer : voice.layers)
            layer.prepareFilters(spec);

    for (auto* filter : { &toneFilterL, &toneFilterR, &toneTiltFilterL, &toneTiltFilterR })
    {
        filter->prepare(spec);
        filter->setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        filter->setResonance(0.7071067811865476);
        filter->reset();
    }
    const auto safeToneCutoff = juce::jmin(1400.0, 0.45 * currentSampleRate);
    toneTiltFilterL.setCutoffFrequency(safeToneCutoff);
    toneTiltFilterR.setCutoffFrequency(safeToneCutoff);
    reset();
}

void PluginProcessor::reset()
{
    pitchBendSemis = 0.0;
    sustainPedal = false;
    noteCounter = 0;
    lfo1FreePhase = lfo1FreeHold = 0.0;
    lfo2FreePhase = lfo2FreeHold = 0.0;
    const auto resetSmoother = [this](juce::SmoothedValue<double>& smoother, double value)
    {
        smoother.reset(currentSampleRate, 0.02);
        smoother.setCurrentAndTargetValue(value);
    };
    resetSmoother(smoothCutoff, pFltCutoff->get());
    resetSmoother(smoothResonance, pFltReso->get());
    resetSmoother(smoothFilterEnv, pFltEnv->get());
    resetSmoother(smoothOscMix, pOscMix->get());
    resetSmoother(smoothOsc3Amount, pOsc3Amt->get());
    resetSmoother(smoothPulseWidth, pOscPw->get());
    resetSmoother(smoothFm, pOscFm->get());
    resetSmoother(smoothTone, pOutTone->get());
    resetSmoother(smoothDriveAmount, pOutDriveAmt->get());
    resetSmoother(smoothOutputVolume, pOutVol->get());
    toneFilterL.reset();
    toneFilterR.reset();
    toneTiltFilterL.reset();
    toneTiltFilterR.reset();
    uiPeakHold = 0;
    ampPlayhead.store(-1.0f, std::memory_order_relaxed);
    fltPlayhead.store(-1.0f, std::memory_order_relaxed);
    peakFlag.store(0.0f, std::memory_order_relaxed);
    for (size_t i = 0; i < voices.size(); ++i)
    {
        voices[i].hardReset();
        voices[i].layers[0].noiseSeed = 0x9e3779b9u + static_cast<uint32_t>(i * 977u);
        voices[i].layers[1].noiseSeed = 0x7f4a7c15u + static_cast<uint32_t>(i * 1319u);
        voices[i].layers[0].driftSeed = 0x85ebca6bu + static_cast<uint32_t>(i * 521u);
        voices[i].layers[1].driftSeed = 0xc2b2ae35u + static_cast<uint32_t>(i * 733u);
    }
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;
    return true;
}

double PluginProcessor::readBpm() const noexcept
{
    if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
            if (const auto bpm = pos->getBpm())
                if (finiteValue(*bpm) && *bpm >= 20.0 && *bpm <= 400.0)
                    return *bpm;
    }
    return 120.0;
}

double PluginProcessor::evalLfoWave(int wave, double phase, double hold) noexcept
{
    const double t = wrap01(phase);
    switch (wave)
    {
        case 0: return 2.0 * t - 1.0;        // Saw
        case 1: return t < 0.5 ? 1.0 : -1.0; // Square
        case 2: return std::sin(kTwoPi * t); // Sine
        case 3:
        default: return hold;                // Sample & Hold noise
    }
}

double PluginProcessor::sampleNoiseTable(double phase) const noexcept
{
    const double pos = wrap01(phase) * static_cast<double>(noiseTableSize);
    const size_t idx = static_cast<size_t>(pos) & (noiseTableSize - 1);
    return noiseTable[idx];
}

void PluginProcessor::allNotesOff() noexcept
{
    sustainPedal = false;
    for (auto& v : voices)
    {
        v.held = false;
        v.sustained = false;
        v.ampEnv.noteOff();
        v.fltEnv.noteOff();
    }
}

void PluginProcessor::noteOn(int note, float velocity)
{
    Voice* chosen = nullptr;
    for (auto& v : voices)
    {
        if (!v.active)
        {
            chosen = &v;
            break;
        }
    }
    if (!chosen)
    {
        for (auto& v : voices)
        {
            if (!chosen) { chosen = &v; continue; }
            const bool vRel = (v.ampEnv.stage == EnvStage::Release);
            const bool cRel = (chosen->ampEnv.stage == EnvStage::Release);
            if (vRel && !cRel) chosen = &v;
            else if (vRel == cRel && v.age < chosen->age) chosen = &v;
        }
    }
    if (!chosen) return;

    const bool wasActive = chosen->active;
    const bool analogOn = pOptAnalog->get();
    chosen->active = true;
    chosen->held = true;
    chosen->sustained = false;
    chosen->note = note;
    chosen->age = ++noteCounter;
    chosen->velocity = juce::jlimit(0.0, 1.0, static_cast<double>(velocity));
    chosen->freqHz = 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0);
    chosen->stealGain = wasActive ? 0.0 : 1.0;

    if (pLfo1Reset->get())
    {
        chosen->lfo1Phase = 0.0;
        chosen->lfo1Hold = nextBipolar(globalSeed);
    }
    else
    {
        chosen->lfo1Phase = lfo1FreePhase;
        chosen->lfo1Hold = lfo1FreeHold;
    }
    if (pLfo2Reset->get())
    {
        chosen->lfo2Phase = 0.0;
        chosen->lfo2Hold = nextBipolar(globalSeed);
    }
    else
    {
        chosen->lfo2Phase = lfo2FreePhase;
        chosen->lfo2Hold = lfo2FreeHold;
    }
    chosen->lfo1Delay = 0.0;
    chosen->lfo2Delay = 0.0;

    for (auto& l : chosen->layers)
    {
        l.fltOffset = 1.0 + nextBipolar(l.driftSeed) * 0.025;
        l.driftCnt = 0.0;
        l.driftTarget = nextBipolar(l.driftSeed);
        l.driftVal = l.driftTarget;
        if (!wasActive)
        {
            if (analogOn)
            {
                // Unsynchronized oscillators in Analog mode.
                l.p1 = 0.5 + 0.5 * nextBipolar(l.driftSeed);
                l.p2 = 0.5 + 0.5 * nextBipolar(l.driftSeed);
                l.p3 = 0.5 + 0.5 * nextBipolar(l.driftSeed);
            }
            else
            {
                l.p1 = l.p2 = l.p3 = 0.0;
            }
            l.clearFilters();
        }
    }

    chosen->ampEnv.noteOn();
    chosen->fltEnv.noteOn();
    chosen->modEnv.noteOn();
}

void PluginProcessor::noteOff(int note)
{
    for (auto& v : voices)
    {
        if (v.active && v.held && v.note == note)
        {
            v.held = false;
            if (sustainPedal)
                v.sustained = true;
            else
            {
                v.ampEnv.noteOff();
                v.fltEnv.noteOff();
            }
        }
    }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& msg)
{
    if (msg.isNoteOn())
    {
        if (msg.getVelocity() > 0) noteOn(msg.getNoteNumber(), msg.getFloatVelocity());
        else noteOff(msg.getNoteNumber());
    }
    else if (msg.isNoteOff())
    {
        noteOff(msg.getNoteNumber());
    }
    else if (msg.isPitchWheel())
    {
        pitchBendSemis = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) * (2.0 / 8192.0);
    }
    else if (msg.isController())
    {
        const int cc = msg.getControllerNumber();
        if (cc == 64)
        {
            const bool down = msg.getControllerValue() >= 64;
            if (sustainPedal && !down)
            {
                for (auto& v : voices)
                {
                    if (v.active && v.sustained)
                    {
                        v.sustained = false;
                        v.ampEnv.noteOff();
                        v.fltEnv.noteOff();
                    }
                }
            }
            sustainPedal = down;
        }
        else if (cc == 120 || cc == 123)
        {
            allNotesOff();
        }
    }
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        allNotesOff();
    }
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    auto* outputBus = getBus(false, 0);
    if (outputBus == nullptr || !outputBus->isEnabled())
    {
        buffer.clear();
        return;
    }

    const int numCh = buffer.getNumChannels();
    const int samples = buffer.getNumSamples();
    if (numCh <= 0 || samples <= 0 || currentSampleRate <= 0.0)
        return;

    for (int ch = 2; ch < numCh; ++ch)
        buffer.clear(ch, 0, samples);

    T* outL = buffer.getWritePointer(0);
    T* outR = (numCh > 1) ? buffer.getWritePointer(1) : nullptr;

    const double sr = currentSampleRate;
    const double dt = 1.0 / sr;
    const int fMode = pFltMode->getIndex();
    using FilterType = juce::dsp::StateVariableTPTFilterType;
    auto firstFilterType = FilterType::lowpass;
    auto secondFilterType = FilterType::lowpass;
    auto thirdFilterType = FilterType::lowpass;
    auto fourthFilterType = FilterType::lowpass;
    switch (fMode)
    {
        case 1: // BP: two band-pass stages
            firstFilterType = secondFilterType = FilterType::bandpass;
            break;
        case 2: // HP: two high-pass stages
            firstFilterType = secondFilterType = FilterType::highpass;
            break;
        case 4: // LP + notch: SVF 2/3 form the low-pass + high-pass notch pair
            thirdFilterType = FilterType::highpass;
            break;
        case 5: // Double notch: SVF 1/2 and 3/4 each form low-pass + high-pass pairs
            secondFilterType = fourthFilterType = FilterType::highpass;
            break;
        default:
            break;
    }
    for (auto& voice : voices)
        for (auto& layer : voice.layers)
        {
            layer.svf1.setType(firstFilterType);
            layer.svf2.setType(secondFilterType);
            layer.svf3.setType(thirdFilterType);
            layer.svf4.setType(fourthFilterType);
        }
    const double tCut = static_cast<double>(pFltCutoff->get());
    const double tReso = static_cast<double>(pFltReso->get());
    const double tFltEnv = static_cast<double>(pFltEnv->get());
    const double fKey = static_cast<double>(pFltKey->get());

    const int o1Wave = pOsc1Wave->getIndex();
    const double o1Semi = static_cast<double>(pOsc1Coarse->get()) + static_cast<double>(pOsc1Fine->get()) * 0.01;
    const int o2Wave = pOsc2Wave->getIndex();
    const double o2Semi = static_cast<double>(pOsc2Coarse->get()) + static_cast<double>(pOsc2Fine->get()) * 0.01;

    const double tMix = static_cast<double>(pOscMix->get());
    const bool ringOn = pRingMod->get();

    const int o3Wave = pOsc3Wave->getIndex();
    const double tO3Amt = static_cast<double>(pOsc3Amt->get());
    const double tPw = static_cast<double>(pOscPw->get());
    const double tFm = static_cast<double>(pOscFm->get());

    const double aAtkN = static_cast<double>(pAmpAtk->get());
    const double aDecN = static_cast<double>(pAmpDec->get());
    const double aSus  = static_cast<double>(pAmpSus->get());
    const double aRelN = static_cast<double>(pAmpRel->get());
    const double aAtk = envTimeSeconds(aAtkN, 0.001, 4.0);
    const double aDec = envTimeSeconds(aDecN, 0.003, 5.0);
    const double aRel = envTimeSeconds(aRelN, 0.004, 6.0);

    const bool linkEnv = pEnvLink->get();
    const double fAtkN = linkEnv ? aAtkN : static_cast<double>(pFltAtk->get());
    const double fDecN = linkEnv ? aDecN : static_cast<double>(pFltDec->get());
    const double fSus  = linkEnv ? aSus  : static_cast<double>(pFltSus->get());
    const double fRelN = linkEnv ? aRelN : static_cast<double>(pFltRel->get());
    const double fAtk = envTimeSeconds(fAtkN, 0.001, 4.0);
    const double fDec = envTimeSeconds(fDecN, 0.003, 5.0);
    const double fRel = envTimeSeconds(fRelN, 0.004, 6.0);

    const double bpm = readBpm();
    const double l1Amt = static_cast<double>(pLfo1Amt->get());
    const double lfo1RateNorm = static_cast<double>(pLfo1Rate->get());
    const double lfo1RateHz = pLfo1Sync->get()
        ? (bpm / 60.0) / kLfoSyncBeats[static_cast<size_t>(juce::jlimit(0, 11, juce::roundToInt(lfo1RateNorm * 11.0)))]
        : lfoRateHzFromNorm(lfo1RateNorm);
    const double lfo1DelaySec = std::pow(static_cast<double>(pLfo1Delay->get()), 2.0) * 3.0;
    const int l1Wave = pLfo1Wave->getIndex();
    const int l1Dest = pLfo1Dest->getIndex();

    const double l2Amt = static_cast<double>(pLfo2Amt->get());
    const double lfo2RateNorm = static_cast<double>(pLfo2Rate->get());
    const double lfo2RateHz = pLfo2Sync->get()
        ? (bpm / 60.0) / kLfoSyncBeats[static_cast<size_t>(juce::jlimit(0, 11, juce::roundToInt(lfo2RateNorm * 11.0)))]
        : lfoRateHzFromNorm(lfo2RateNorm);
    const double lfo2DelaySec = std::pow(static_cast<double>(pLfo2Delay->get()), 2.0) * 3.0;
    const int l2Wave = pLfo2Wave->getIndex();
    const int l2Dest = pLfo2Dest->getIndex();

    const double mAtk = envTimeSeconds(static_cast<double>(pModAtk->get()), 0.001, 4.0);
    const double mDec = envTimeSeconds(static_cast<double>(pModDec->get()), 0.003, 5.0);
    const double mAmt = static_cast<double>(pModAmt->get());
    const int mDest = pModDest->getIndex();

    const double vAmp = static_cast<double>(pVelAmp->get());
    const double vFlt = static_cast<double>(pVelFlt->get());

    const double tTone = static_cast<double>(pOutTone->get());
    const bool driveOn = pOutDrive->get();
    const double tDrvAmt = static_cast<double>(pOutDriveAmt->get());
    const double tVol = static_cast<double>(pOutVol->get());

    const bool dualOn = pOptDual->get();
    const bool analogOn = pOptAnalog->get();
    const bool whiteNoise = pOptWNoise->get();

    smoothCutoff.setTargetValue(tCut);
    smoothResonance.setTargetValue(tReso);
    smoothFilterEnv.setTargetValue(tFltEnv);
    smoothOscMix.setTargetValue(tMix);
    smoothOsc3Amount.setTargetValue(tO3Amt);
    smoothPulseWidth.setTargetValue(tPw);
    smoothFm.setTargetValue(tFm);
    smoothTone.setTargetValue(tTone);
    smoothDriveAmount.setTargetValue(tDrvAmt);
    smoothOutputVolume.setTargetValue(tVol);

    const double bendSemi = pitchBendSemis;
    const double baseVoiceNorm = dualOn ? 0.15 : 0.20;

    auto midiIt = midi.cbegin();
    const auto midiEnd = midi.cend();
    float blockPeak = 0.0f;

    for (int n = 0; n < samples; ++n)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
        {
            handleMidi((*midiIt).getMessage());
            ++midiIt;
        }

        const double smCutoff = smoothCutoff.getNextValue();
        const double smReso = smoothResonance.getNextValue();
        const double smFltEnv = smoothFilterEnv.getNextValue();
        const double smOscMix = smoothOscMix.getNextValue();
        const double smOsc3Amt = smoothOsc3Amount.getNextValue();
        const double smPw = smoothPulseWidth.getNextValue();
        const double smFm = smoothFm.getNextValue();
        const double smTone = smoothTone.getNextValue();
        const double smDriveAmt = smoothDriveAmount.getNextValue();
        const double smVol = smoothOutputVolume.getNextValue();

        lfo1FreePhase += lfo1RateHz * dt;
        if (lfo1FreePhase >= 1.0)
        {
            lfo1FreePhase -= std::floor(lfo1FreePhase);
            lfo1FreeHold = nextBipolar(globalSeed);
        }
        lfo2FreePhase += lfo2RateHz * dt;
        if (lfo2FreePhase >= 1.0)
        {
            lfo2FreePhase -= std::floor(lfo2FreePhase);
            lfo2FreeHold = nextBipolar(globalSeed);
        }

        const double baseCutHz = cutoffHzFromNorm(smCutoff);
        const double filterResonance = 0.7071067811865476
                                     * std::pow(8.0 / 0.7071067811865476,
                                                juce::jlimit(0.0, 1.0, smReso));
        // PW max left (0.0) = default 50% square; turning right shortens one side (0.50 -> 0.06).
        const double basePw = 0.50 - smPw * 0.44;
        const double toneLpHz = juce::jmin(450.0 * std::pow(26.0, juce::jlimit(0.0, 1.0, smTone)), 0.45 * sr);

        double sumL = 0.0, sumR = 0.0;

        for (auto& v : voices)
        {
            if (!v.active) continue;

            const double ae = v.ampEnv.process(dt, aAtk, aDec, aSus, aRel);
            if (v.ampEnv.stage == EnvStage::Idle)
            {
                v.active = false;
                continue;
            }
            const double fe = v.fltEnv.process(dt, fAtk, fDec, fSus, fRel);
            const double me = v.modEnv.processAD(dt, mAtk, mDec) * mAmt;

            v.stealGain = std::min(1.0, v.stealGain + dt * 450.0);

            v.lfo1Phase += lfo1RateHz * dt;
            if (v.lfo1Phase >= 1.0)
            {
                v.lfo1Phase -= std::floor(v.lfo1Phase);
                v.lfo1Hold = nextBipolar(globalSeed);
            }
            v.lfo2Phase += lfo2RateHz * dt;
            if (v.lfo2Phase >= 1.0)
            {
                v.lfo2Phase -= std::floor(v.lfo2Phase);
                v.lfo2Hold = nextBipolar(globalSeed);
            }
            v.lfo1Delay = (lfo1DelaySec > 0.001) ? std::min(1.0, v.lfo1Delay + dt / lfo1DelaySec) : 1.0;
            v.lfo2Delay = (lfo2DelaySec > 0.001) ? std::min(1.0, v.lfo2Delay + dt / lfo2DelaySec) : 1.0;

            const double lfo1EffAmt = juce::jlimit(0.0, 1.0, l1Amt + (mDest == 1 ? me : 0.0));
            const double l1 = evalLfoWave(l1Wave, v.lfo1Phase, v.lfo1Hold) * lfo1EffAmt * v.lfo1Delay;
            const double l2 = evalLfoWave(l2Wave, v.lfo2Phase, v.lfo2Hold) * l2Amt * v.lfo2Delay;

            const double pitchLfo1 = (l1Dest == 0) ? (l1 * 2.0) : 0.0;
            const double fltLfo1   = (l1Dest == 1) ? (l1 * 3.0) : 0.0;
            const double pwLfo1    = (l1Dest == 2) ? (l1 * 0.36) : 0.0;

            const double pitchLfo2 = (l2Dest == 0) ? (l2 * 2.0) : 0.0;
            const double mixLfo2   = (l2Dest == 1) ? (l2 * 0.45) : 0.0;
            const double ampLfo2   = (l2Dest == 2)
                ? juce::jlimit(0.0, 1.0, 1.0 - 0.55 * (l2Amt * v.lfo2Delay)
                               * (0.5 - 0.5 * evalLfoWave(l2Wave, v.lfo2Phase, v.lfo2Hold)))
                : 1.0;

            const double pwEff = juce::jlimit(0.06, 0.94, basePw + pwLfo1 + (mDest == 0 ? me * 0.36 : 0.0));
            const double osc1Gain = juce::jlimit(0.0, 1.5, 1.0 + (mDest == 2 ? me : 0.0));
            const double osc2ModSemi = (mDest == 3 ? me * 12.0 : 0.0);

            const double mixEff = juce::jlimit(0.0, 1.0, smOscMix + mixLfo2);
            const double mixG1 = std::cos(mixEff * 0.5 * kPi) * osc1Gain;
            const double mixG2 = std::sin(mixEff * 0.5 * kPi);

            // Velocity modulates Amplitude and Filter envelopes.
            const double velAmpGain = 1.0 - vAmp * (1.0 - v.velocity);
            const double keyOct = (static_cast<double>(v.note) - 60.0) / 12.0;
            const double envOct = fe * (smFltEnv * 6.5 + v.velocity * vFlt * 4.0) + keyOct * fKey + fltLfo1;

            const int numLayers = dualOn ? 2 : 1;
            const double ampNorm = ae * velAmpGain * ampLfo2 * v.stealGain * baseVoiceNorm;

            for (int li = 0; li < numLayers; ++li)
            {
                auto& layer = v.layers[static_cast<size_t>(li)];
                double driftSemi = 0.0;
                double cutScale = 1.0;
                if (analogOn)
                {
                    layer.driftCnt -= dt;
                    if (layer.driftCnt <= 0.0)
                    {
                        layer.driftCnt = 0.35 + (nextBipolar(layer.driftSeed) * 0.5 + 0.5) * 0.65;
                        layer.driftTarget = nextBipolar(layer.driftSeed);
                    }
                    layer.driftVal += (layer.driftTarget - layer.driftVal) * (dt * 2.2);
                    driftSemi = layer.driftVal * 0.09;
                    cutScale = layer.fltOffset;
                }
                const double dualDetune = dualOn ? (li == 0 ? -0.09 : 0.09) : 0.0;

                const double f1 = juce::jlimit(12.0, 0.42 * sr,
                    v.freqHz * std::pow(2.0, (o1Semi + bendSemi + pitchLfo1 + pitchLfo2 + driftSemi + dualDetune) / 12.0));
                const double f2 = juce::jlimit(12.0, 0.42 * sr,
                    v.freqHz * std::pow(2.0, (o2Semi + bendSemi + pitchLfo1 + osc2ModSemi + driftSemi * 0.85 - dualDetune) / 12.0));
                const double f3 = juce::jlimit(8.0, 0.42 * sr, f1 * 0.5);

                const double dt1 = f1 * dt;
                const double dt2 = f2 * dt;
                const double dt3 = f3 * dt;

                layer.p1 = wrap01(layer.p1 + dt1);
                layer.p2 = wrap01(layer.p2 + dt2);
                layer.p3 = wrap01(layer.p3 + dt3);

                const double noise1 = whiteNoise ? nextBipolar(layer.noiseSeed) : sampleNoiseTable(layer.p1);
                const double noise2 = whiteNoise ? nextBipolar(layer.noiseSeed) : sampleNoiseTable(layer.p2);

                // FM: OSC 1 modulates OSC 2 (heard by sliding OSC MIX to the right).
                const double o1 = evalOscWave(o1Wave, layer.p1, dt1, pwEff, noise1);
                const double o2Phase = (smFm > 0.0005 && o2Wave != 3) ? wrap01(layer.p2 + o1 * smFm * 0.45) : layer.p2;
                const double o2 = evalOscWave(o2Wave, o2Phase, dt2, pwEff, noise2);
                const double o3 = evalOscWave(o3Wave, layer.p3, dt3, pwEff, noise1) * smOsc3Amt * 0.65;

                double sig = ringOn ? (o1 * o2) : (o1 * mixG1 + o2 * mixG2);
                sig += o3;

                const double maxCutoff = 0.45 * sr;
                const double fc = juce::jlimit(juce::jmin(25.0, maxCutoff), maxCutoff,
                                               baseCutHz * std::pow(2.0, envOct) * cutScale);
                layer.svf1.setCutoffFrequency(fc);
                layer.svf1.setResonance(filterResonance);
                if (fMode != 0)
                {
                    layer.svf2.setCutoffFrequency(fc);
                    layer.svf2.setResonance(filterResonance);
                }
                if (fMode == 4)
                {
                    const double notchFc = juce::jmin(maxCutoff, fc * 1.38);
                    layer.svf2.setCutoffFrequency(notchFc);
                    layer.svf3.setCutoffFrequency(notchFc);
                    layer.svf3.setResonance(filterResonance);
                }
                else if (fMode == 5)
                {
                    const double notchFc = juce::jmin(maxCutoff, fc * 1.65);
                    layer.svf3.setCutoffFrequency(notchFc);
                    layer.svf3.setResonance(filterResonance);
                    layer.svf4.setCutoffFrequency(notchFc);
                    layer.svf4.setResonance(filterResonance);
                }

                double fltOut = 0.0;
                switch (fMode)
                {
                    case 0: // LP: 12 dB low-pass
                        fltOut = layer.svf1.processSample(0, sig);
                        break;
                    case 1: // BP: 24 dB band-pass
                    {
                        const double bpGain = 0.90 + 0.50 * filterResonance;
                        const double first = layer.svf1.processSample(0, sig);
                        fltOut = layer.svf2.processSample(0, first * bpGain) * bpGain;
                        break;
                    }
                    case 2: // HP: 24 dB high-pass
                    {
                        const double first = layer.svf1.processSample(0, sig);
                        fltOut = layer.svf2.processSample(0, first);
                        break;
                    }
                    case 3: // LP FAT: explicit filter-mode saturation followed by low-pass
                    {
                        const double first = layer.svf1.processSample(0, sig);
                        const double drv = 1.0 + (analogOn ? 0.35 : 0.15) + smReso * 0.35;
                        fltOut = layer.svf2.processSample(0, std::tanh(first * drv) / std::tanh(drv));
                        break;
                    }
                    case 4: // LP + notch built as parallel native low/high-pass SVFs
                    {
                        const double low = layer.svf1.processSample(0, sig);
                        const double notchInput = low;
                        fltOut = layer.svf2.processSample(0, notchInput)
                               + layer.svf3.processSample(0, notchInput);
                        break;
                    }
                    case 5: // Double notch: two cascaded low/high-pass pairs
                    default:
                    {
                        const double firstNotch = layer.svf1.processSample(0, sig)
                                                + layer.svf2.processSample(0, sig);
                        fltOut = layer.svf3.processSample(0, firstNotch)
                               + layer.svf4.processSample(0, firstNotch);
                        break;
                    }
                }

                const double outSample = fltOut * ampNorm;
                if (dualOn)
                {
                    if (li == 0) { sumL += outSample * 0.85; sumR += outSample * 0.42; }
                    else         { sumL += outSample * 0.42; sumR += outSample * 0.85; }
                }
                else
                {
                    sumL += outSample;
                    sumR += outSample;
                }
            }
        }

        double yL = sumL;
        double yR = sumR;

        // Distortion unit (DRIVE) with TONE color shaping (muddy left -> bright right).
        if (driveOn)
        {
            const double drv = 1.0 + smDriveAmt * 7.5;
            const double norm = 1.0 / std::tanh(drv);
            yL = std::tanh((yL + 0.06 * smDriveAmt * yL * yL) * drv) * norm;
            yR = std::tanh((yR + 0.06 * smDriveAmt * yR * yR) * drv) * norm;

            toneFilterL.setCutoffFrequency(toneLpHz);
            toneFilterR.setCutoffFrequency(toneLpHz);
            const double lowL = toneFilterL.processSample(0, yL);
            const double lowR = toneFilterR.processSample(0, yR);
            const double tiltL = toneTiltFilterL.processSample(0, lowL);
            const double tiltR = toneTiltFilterR.processSample(0, lowR);
            const double bright = std::max(0.0, (smTone - 0.5) * 1.4);
            yL = lowL + bright * (lowL - tiltL);
            yR = lowR + bright * (lowR - tiltR);
        }

        // The output-volume parameter is the only normal master gain stage.
        const double gain = smVol * smVol * 1.45;
        yL *= gain;
        yR *= gain;

        // Required §7 fault-containment guard: retain DAW headroom to +6 dBFS.
        if (!finiteValue(yL)) yL = 0.0;
        if (!finiteValue(yR)) yR = 0.0;
        const T sL = static_cast<T>(juce::jlimit(-2.0, 2.0, yL));
        const T sR = static_cast<T>(juce::jlimit(-2.0, 2.0, yR));
        outL[n] = sL;
        if (outR) outR[n] = sR;

        const float pk = static_cast<float>(std::max(std::abs(static_cast<double>(sL)),
                                                     std::abs(static_cast<double>(sR))));
        if (pk > blockPeak) blockPeak = pk;
    }

    const Voice* newest = nullptr;
    for (const auto& v : voices)
        if (v.active && (!newest || v.age > newest->age))
            newest = &v;

    if (newest)
    {
        const double effFA = linkEnv ? aAtkN : static_cast<double>(pFltAtk->get());
        const double effFD = linkEnv ? aDecN : static_cast<double>(pFltDec->get());
        const double effFR = linkEnv ? aRelN : static_cast<double>(pFltRel->get());
        ampPlayhead.store(envPlayheadPos(aAtkN, aDecN, aRelN, static_cast<int>(newest->ampEnv.stage), newest->ampEnv.stagePos),
                          std::memory_order_relaxed);
        fltPlayhead.store(envPlayheadPos(effFA, effFD, effFR, static_cast<int>(newest->fltEnv.stage), newest->fltEnv.stagePos),
                          std::memory_order_relaxed);
    }
    else
    {
        ampPlayhead.store(-1.0f, std::memory_order_relaxed);
        fltPlayhead.store(-1.0f, std::memory_order_relaxed);
    }

    if (blockPeak >= 0.96f) uiPeakHold = 12;
    else if (uiPeakHold > 0) --uiPeakHold;
    peakFlag.store(uiPeakHold > 0 ? 1.0f : 0.0f, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) { render(buffer, midi); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi) { render(buffer, midi); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("maspxt");
    for (auto* p : getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(pid->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("maspxt")) return;
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (!pid || !xml->hasAttribute(pid->paramID)) continue;
        const double val = xml->getDoubleAttribute(pid->paramID);
        if (finiteValue(val)) p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, val)));
    }
    reset();
}

class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    explicit Editor(PluginProcessor& owner) : BasePluginEditor(owner, CustomPanel{}), synth(owner)
    {
        setSize(960, 680);

        auto place = [&](Param idx, const juce::String& label, int x, int y, int w, int h,
                         Knob style = Knob::SilverRed)
        {
            placeControl(*synth.allParams[idx], label, { x, y, w, h }, style);
        };

        auto addLedRadio = [&](Param idx, int choiceIdx, int numChoices, int x, int y, int w, int h,
                               const juce::String& text, int glyphKind = -1)
        {
            auto ctrl = std::make_unique<LedButtonControl>(hardware(), *synth.allParams[idx],
                                                           text, choiceIdx, numChoices, glyphKind);
            addAndMakeVisible(*ctrl);
            ctrl->setBounds(x, y, w, h);
            ledControls.push_back(std::move(ctrl));
        };

        auto addLedToggle = [&](Param idx, int x, int y, int w, int h, const juce::String& text)
        {
            auto ctrl = std::make_unique<LedButtonControl>(hardware(), *synth.allParams[idx],
                                                           text, -1, 2, -1);
            addAndMakeVisible(*ctrl);
            ctrl->setBounds(x, y, w, h);
            ledControls.push_back(std::move(ctrl));
        };

        // --- Row 1: FILTER ---
        place(fltKey,    "KB.TRK", 22, 78, 66, 78, Knob::PointerIvory);
        place(fltEnvAmt, "ENV",    90, 78, 66, 78, Knob::PointerBlue);
        place(fltCutoff, "CUTOFF", 172, 76, 108, 94, Knob::FlutedSilver);
        place(fltReso,   "RESO",   186, 176, 86, 72, Knob::PointerBlack);

        addLedRadio(fltMode, 0, 6, 22, 174, 66, 20, "LP");
        addLedRadio(fltMode, 1, 6, 22, 199, 66, 20, "BP");
        addLedRadio(fltMode, 2, 6, 22, 224, 66, 20, "HP");
        addLedRadio(fltMode, 3, 6, 92, 174, 78, 20, "LP FAT");
        addLedRadio(fltMode, 4, 6, 92, 199, 78, 20, "LP+NT");
        addLedRadio(fltMode, 5, 6, 92, 224, 78, 20, "DBL.NT");

        // --- Row 1: OSC 1 / OSC 2 / OSC MIX / OSC 3 ---
        constexpr int oscGlyphs[4] { 0, 1, 2, 3 }; // Saw, Square, Sine, Noise
        for (int i = 0; i < 4; ++i)
            addLedRadio(osc1Wave, i, 4, 308, 80 + i * 22, 52, 20, {}, oscGlyphs[i]);
        place(osc1Coarse, "COARSE", 368, 82, 72, 82, Knob::SilverRed);
        place(osc1Fine,   "FINE",   442, 82, 72, 82, Knob::SilverRed);

        place(osc2Coarse, "COARSE", 534, 82, 72, 82, Knob::SilverRed);
        place(osc2Fine,   "FINE",   608, 82, 72, 82, Knob::SilverRed);
        for (int i = 0; i < 4; ++i)
            addLedRadio(osc2Wave, i, 4, 688, 80 + i * 22, 52, 20, {}, oscGlyphs[i]);

        mixFader = std::make_unique<HorizontalFader>(hardware(), *synth.allParams[oscMix], "OSC MIX");
        addAndMakeVisible(*mixFader);
        mixFader->setBounds(418, 178, 224, 62);
        addLedToggle(ringMod, 656, 198, 88, 22, "RINGMOD");

        place(osc3Amt, "AMT", 770, 78, 76, 82, Knob::SilverRed);
        addLedRadio(osc3Wave, 0, 2, 864, 94,  56, 20, {}, 0);
        addLedRadio(osc3Wave, 1, 2, 864, 120, 56, 20, {}, 1);
        place(oscPw, "PW", 768, 166, 76, 80, Knob::PointerBlue);
        place(oscFm, "FM", 856, 166, 76, 80, Knob::PointerBlue);

        // --- Row 2: LFO 1 ---
        place(lfo1Amt,   "AMOUNT", 22,  288, 76, 82, Knob::SilverRed);
        place(lfo1Rate,  "RATE",   104, 288, 76, 82, Knob::SilverRed);
        place(lfo1Delay, "DELAY",  108, 376, 76, 82, Knob::SilverRed);
        for (int i = 0; i < 4; ++i)
            addLedRadio(lfo1Wave, i, 4, 196, 286 + i * 22, 60, 20, {}, oscGlyphs[i]);
        addLedRadio(lfo1Dest, 0, 3, 24, 382, 82, 20, "OSC 1+2");
        addLedRadio(lfo1Dest, 1, 3, 24, 408, 82, 20, "FILTER");
        addLedRadio(lfo1Dest, 2, 3, 24, 434, 82, 20, "PW");
        addLedToggle(lfo1Sync,  196, 404, 74, 20, "SYNC");
        addLedToggle(lfo1Reset, 196, 432, 74, 20, "RESET");

        // --- Row 2: AMP ENV ---
        ampAdsr = std::make_unique<AdsrDisplayComponent>(
            hardware(),
            synth.allParams[ampAtk], synth.allParams[ampDec],
            synth.allParams[ampSus], synth.allParams[ampRel],
            nullptr, nullptr, nullptr, nullptr, nullptr,
            synth.ampPlayhead);
        addAndMakeVisible(*ampAdsr);
        ampAdsr->setBounds(308, 292, 296, 86);
        place(ampAtk, "ATK", 366, 384, 58, 76, Knob::SilverRed);
        place(ampDec, "DEC", 426, 384, 58, 76, Knob::SilverRed);
        place(ampSus, "SUS", 486, 384, 58, 76, Knob::SilverRed);
        place(ampRel, "REL", 546, 384, 58, 76, Knob::SilverRed);

        // --- Row 2: FILTER ENV ---
        fltAdsr = std::make_unique<AdsrDisplayComponent>(
            hardware(),
            synth.allParams[fltAtk], synth.allParams[fltDec],
            synth.allParams[fltSus], synth.allParams[fltRel],
            synth.allParams[ampAtk], synth.allParams[ampDec],
            synth.allParams[ampSus], synth.allParams[ampRel],
            synth.pEnvLink,
            synth.fltPlayhead);
        addAndMakeVisible(*fltAdsr);
        fltAdsr->setBounds(638, 292, 296, 86);
        addLedToggle(envLink, 636, 386, 54, 20, "LINK");
        place(fltAtk, "ATK", 696, 384, 58, 76, Knob::SilverRed);
        place(fltDec, "DEC", 756, 384, 58, 76, Knob::SilverRed);
        place(fltSus, "SUS", 816, 384, 58, 76, Knob::SilverRed);
        place(fltRel, "REL", 876, 384, 58, 76, Knob::SilverRed);

        // --- Row 3: LFO 2 ---
        place(lfo2Amt,   "AMOUNT", 22,  502, 76, 80, Knob::SilverRed);
        place(lfo2Rate,  "RATE",   104, 502, 76, 80, Knob::SilverRed);
        place(lfo2Delay, "DELAY",  108, 586, 76, 78, Knob::SilverRed);
        for (int i = 0; i < 4; ++i)
            addLedRadio(lfo2Wave, i, 4, 196, 498 + i * 22, 60, 20, {}, oscGlyphs[i]);
        addLedRadio(lfo2Dest, 0, 3, 24, 592, 82, 20, "OSC 1");
        addLedRadio(lfo2Dest, 1, 3, 24, 616, 82, 20, "OSC MIX");
        addLedRadio(lfo2Dest, 2, 3, 24, 640, 82, 20, "AMP");
        addLedToggle(lfo2Sync,  196, 612, 74, 20, "SYNC");
        addLedToggle(lfo2Reset, 196, 638, 74, 20, "RESET");

        // --- Row 3: MOD ENV ---
        place(modAtk, "ATK",     304, 502, 66, 76, Knob::SilverRed);
        place(modDec, "DEC",     372, 502, 66, 76, Knob::SilverRed);
        place(modAmt, "- AMT +", 448, 500, 88, 82, Knob::PointerBrown);
        addLedRadio(modDest, 0, 4, 308, 582, 118, 19, "PW");
        addLedRadio(modDest, 1, 4, 308, 602, 118, 19, "LFO 1 AMT");
        addLedRadio(modDest, 2, 4, 308, 622, 118, 19, "OSC 1 LEVEL");
        addLedRadio(modDest, 3, 4, 308, 642, 118, 19, "OSC 2 PITCH");

        // --- Row 3: VELOCITY ---
        place(velAmp, "AMP",    570, 502, 76, 78, Knob::PointerIvory);
        place(velFlt, "FILTER", 570, 584, 76, 78, Knob::PointerBlue);

        // --- Row 3: OUTPUT & GLOBAL ---
        place(outTone,     "TONE", 678, 502, 72, 76, Knob::PointerBrown);
        addLedToggle(outDrive, 682, 584, 68, 19, "DRIVE");
        place(outDriveAmt, "AMT",  758, 502, 72, 82, Knob::PointerBrown);
        place(outVol,      "VOL",  838, 498, 98, 98, Knob::FlutedSilver);

        addLedToggle(optDual,   682, 622, 72, 20, "DUAL");
        addLedToggle(optAnalog, 682, 644, 76, 20, "ANALOG");
        addLedToggle(optWNoise, 768, 644, 84, 20, "W.NOISE");
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);
        auto& ui = hardware();

        for (float sx : { 7.0f, 953.0f })
            for (float sy : { 49.0f, 258.0f, 472.0f, 673.0f })
                drawScrew(g, sx, sy, 3.8f);

        drawModuleBox(g, ui, "FILTER", 14, 72, 272, 180, 74);

        drawModuleBox(g, ui, "OSC 1", 296, 72, 650, 180, 68);
        auto drawExtraTab = [&](const char* title, int tx, int tw)
        {
            juce::Path tab;
            const float fx = static_cast<float>(tx);
            const float fy = 72.0f;
            const float ftw = static_cast<float>(tw);
            tab.startNewSubPath(fx - 4.0f, fy);
            tab.lineTo(fx, fy - 14.0f);
            tab.quadraticTo(fx + 2.0f, fy - 18.0f, fx + 5.0f, fy - 18.0f);
            tab.lineTo(fx + ftw - 4.0f, fy - 18.0f);
            tab.quadraticTo(fx + ftw, fy - 18.0f, fx + ftw + 2.0f, fy - 14.0f);
            tab.lineTo(fx + ftw + 6.0f, fy);
            tab.closeSubPath();
            g.setColour(juce::Colour(0xFF393833).withAlpha(0.75f));
            g.fillPath(tab);
            g.setColour(juce::Colour(0xFF151412).withAlpha(0.95f));
            g.strokePath(tab, juce::PathStrokeType(1.3f));
            g.setColour(juce::Colour(0xFF52504A).withAlpha(0.45f));
            g.strokePath(tab, juce::PathStrokeType(0.7f), juce::AffineTransform::translation(0.8f, 0.8f));
            g.setColour(juce::Colour(0xFFD9D4C8));
            g.setFont(ui.makeBoldFont(10.5f));
            g.drawText(title, tx + 6, 55, tw - 8, 17, juce::Justification::centredLeft, false);
        };
        drawExtraTab("OSC 2", 528, 68);
        drawExtraTab("OSC 3", 760, 68);

        ui.drawSectionDivider(g, 524, 78, 166);
        ui.drawSectionDivider(g, 755, 78, 246);
        g.setColour(juce::Colour(0xFF151412).withAlpha(0.85f));
        g.drawHorizontalLine(171, 302.0f, 750.0f);
        g.setColour(juce::Colour(0xFF52504A).withAlpha(0.40f));
        g.drawHorizontalLine(172, 302.0f, 750.0f);
        drawVentGrille(g, { 308.0f, 186.0f, 96.0f, 50.0f });

        drawModuleBox(g, ui, "LFO 1", 14, 282, 272, 184, 68);
        drawModuleBox(g, ui, "AMP ENV", 296, 282, 320, 184, 82);
        drawVentGrille(g, { 308.0f, 392.0f, 48.0f, 58.0f });
        drawModuleBox(g, ui, "FILTER ENV", 626, 282, 320, 184, 96);
        drawVentGrille(g, { 638.0f, 412.0f, 48.0f, 38.0f });

        drawModuleBox(g, ui, "LFO 2", 14, 496, 272, 172, 68);
        drawModuleBox(g, ui, "MOD ENV", 296, 496, 250, 172, 82);
        drawVentGrille(g, { 436.0f, 590.0f, 96.0f, 66.0f });
        drawModuleBox(g, ui, "VELOCITY", 556, 496, 104, 172, 82);
        drawModuleBox(g, ui, "OUTPUT", 670, 496, 276, 112, 74);

        const juce::Rectangle<float> optTray(670.0f, 616.0f, 276.0f, 52.0f);
        g.setColour(juce::Colour(0xFF282723).withAlpha(0.78f));
        g.fillRoundedRectangle(optTray, 4.0f);
        g.setColour(juce::Colour(0xFF151412).withAlpha(0.95f));
        g.drawRoundedRectangle(optTray, 4.0f, 1.3f);
        g.setColour(juce::Colour(0xFF52504A).withAlpha(0.45f));
        g.drawRoundedRectangle(optTray.translated(0.8f, 0.8f), 4.0f, 0.7f);
        drawVentGrille(g, { 860.0f, 624.0f, 72.0f, 36.0f });

        ui.drawIndicatorLamp(g, { 926.0f, 501.0f, 11.0f, 11.0f },
                             synth.peakFlag.load(std::memory_order_relaxed) > 0.5f,
                             juce::Colour(0xFFE44C35));
    }

private:
    class LedButtonControl final : public juce::Component,
                                   private juce::AudioProcessorParameter::Listener
    {
    public:
        LedButtonControl(HardwareLookAndFeel& look, juce::AudioProcessorParameter& parameter,
                         const juce::String& labelText, int radioIndex, int choiceCount, int glyph)
            : ui(look), param(parameter), text(labelText),
              choiceIdx(radioIndex), numChoices(std::max(2, choiceCount)), glyphIdx(glyph)
        {
            setRepaintsOnMouseActivity(true);
            param.addListener(this);
        }

        ~LedButtonControl() override { param.removeListener(this); }

        bool isActive() const noexcept
        {
            if (choiceIdx >= 0)
                return juce::roundToInt(param.getValue() * static_cast<float>(numChoices - 1)) == choiceIdx;
            return param.getValue() >= 0.5f;
        }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acquire))
                repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat();
            const bool active = isActive();
            const bool hover = isMouseOverOrDragging();
            const float ledSize = juce::jmin(18.0f, b.getHeight());
            ui.drawLedButton(g, { 1.0f, (b.getHeight() - ledSize) * 0.5f, ledSize, ledSize }, active, hover);

            const auto rest = b.withTrimmedLeft(ledSize + 4.0f);
            if (glyphIdx >= 0)
            {
                const auto gBox = rest.withSizeKeepingCentre(juce::jmin(18.0f, rest.getWidth()), 12.0f);
                if (glyphIdx == 0)      ui.drawGlyph(g, gBox, HardwareLookAndFeel::Glyph::Saw, active || hover);
                else if (glyphIdx == 1) ui.drawGlyph(g, gBox, HardwareLookAndFeel::Glyph::Square, active || hover);
                else if (glyphIdx == 2) ui.drawGlyph(g, gBox, HardwareLookAndFeel::Glyph::Sine, active || hover);
                else                    drawNoiseGlyph(g, gBox, active || hover);
            }
            else if (text.isNotEmpty())
            {
                g.setColour(active ? juce::Colour(0xFFE5E0D5)
                                   : hover ? juce::Colour(0xFFC8C2B6)
                                           : juce::Colour(0xFF9F9A8E));
                g.setFont(ui.makeMediumFont(9.5f));
                g.drawText(text, rest, juce::Justification::centredLeft, false);
            }
        }

        void mouseDown(const juce::MouseEvent&) override
        {
            param.beginChangeGesture();
            if (choiceIdx >= 0)
                param.setValueNotifyingHost(static_cast<float>(choiceIdx) / static_cast<float>(numChoices - 1));
            else
                param.setValueNotifyingHost(param.getValue() >= 0.5f ? 0.0f : 1.0f);
            param.endChangeGesture();
            repaint();
        }

    private:
        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        juce::AudioProcessorParameter& param;
        juce::String text;
        int choiceIdx;
        int numChoices;
        int glyphIdx;
        std::atomic<bool> dirty { false };
    };

    class HorizontalFader final : public juce::Component,
                                  private juce::AudioProcessorParameter::Listener
    {
    public:
        HorizontalFader(HardwareLookAndFeel& look, juce::AudioProcessorParameter& parameter,
                        const juce::String& labelText)
            : ui(look), param(parameter), title(labelText)
        {
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setRange(0.0, 1.0, 0.0);
            slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
            slider.setSliderSnapsToMousePosition(false);
            slider.setScrollWheelEnabled(true);
            slider.onDragStart = [this] { dragging = true; param.beginChangeGesture(); repaint(); };
            slider.onDragEnd = [this] { dragging = false; param.endChangeGesture(); repaint(); };
            slider.onValueChange = [this]
            {
                const float v = static_cast<float>(slider.getValue());
                if (!juce::approximatelyEqual(param.getValue(), v))
                {
                    if (!dragging) param.beginChangeGesture();
                    param.setValueNotifyingHost(v);
                    if (!dragging) param.endChangeGesture();
                }
                repaint();
            };
            addAndMakeVisible(slider);
            param.addListener(this);
            slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        }

        ~HorizontalFader() override { param.removeListener(this); }

        void resized() override
        {
            slider.setBounds(getLocalBounds().withTrimmedBottom(16));
        }

        void paint(juce::Graphics& g) override
        {
            auto row = getLocalBounds().removeFromBottom(16);
            g.setFont(ui.makeMediumFont(10.0f));
            g.setColour(juce::Colour(0xFFD9D4C8));
            g.drawText(title, row.withTrimmedRight(56), juce::Justification::centredLeft, false);

            const int pct2 = juce::roundToInt(param.getValue() * 100.0f);
            g.setFont(ui.makeRegularFont(10.5f));
            g.setColour(dragging ? juce::Colour(0xFFE3A145) : juce::Colour(0xFFA29D90));
            g.drawText(juce::String(100 - pct2) + "/" + juce::String(pct2), row.removeFromRight(56),
                       juce::Justification::centredRight, false);
        }

        void syncIfDirty()
        {
            if (dirty.exchange(false, std::memory_order_acquire) && !dragging)
            {
                slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
                repaint();
            }
        }

    private:
        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        juce::AudioProcessorParameter& param;
        juce::String title;
        juce::Slider slider;
        std::atomic<bool> dirty { false };
        bool dragging = false;
    };

    class AdsrDisplayComponent final : public juce::Component,
                                       private juce::AudioProcessorParameter::Listener
    {
    public:
        AdsrDisplayComponent(HardwareLookAndFeel& look,
                             juce::AudioProcessorParameter* a, juce::AudioProcessorParameter* d,
                             juce::AudioProcessorParameter* s, juce::AudioProcessorParameter* r,
                             juce::AudioProcessorParameter* la, juce::AudioProcessorParameter* ld,
                             juce::AudioProcessorParameter* ls, juce::AudioProcessorParameter* lr,
                             juce::AudioProcessorParameter* link,
                             std::atomic<float>& playheadAtom)
            : ui(look), ownP { a, d, s, r }, linkP { la, ld, ls, lr }, linkFlag(link), playhead(playheadAtom)
        {
            for (auto* p : ownP) if (p) p->addListener(this);
            for (auto* p : linkP) if (p) p->addListener(this);
            if (linkFlag) linkFlag->addListener(this);
        }

        ~AdsrDisplayComponent() override
        {
            for (auto* p : ownP) if (p) p->removeListener(this);
            for (auto* p : linkP) if (p) p->removeListener(this);
            if (linkFlag) linkFlag->removeListener(this);
        }

        void syncIfDirty()
        {
            const float ph = playhead.load(std::memory_order_relaxed);
            const bool phChanged = std::abs(ph - shownPlayhead) > 0.002f;
            if (dirty.exchange(false, std::memory_order_acquire) || phChanged)
            {
                shownPlayhead = ph;
                repaint();
            }
        }

        void paint(juce::Graphics& g) override
        {
            const auto& activeP = isLinked() ? linkP : ownP;
            HardwareLookAndFeel::ADSR env;
            env.attack = activeP[0]->getValue();
            env.decay = activeP[1]->getValue();
            env.sustain = activeP[2]->getValue();
            env.release = activeP[3]->getValue();
            env.activeNode = dragNode >= 0 ? dragNode : hoverNode;
            env.playhead = shownPlayhead;
            ui.drawADSRDisplay(g, getLocalBounds().toFloat(), env);
        }

        void mouseMove(const juce::MouseEvent& e) override
        {
            const int hit = hitTestNode(e.position);
            if (hit != hoverNode)
            {
                hoverNode = hit;
                setMouseCursor(hoverNode >= 0 ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            if (dragNode < 0 && hoverNode >= 0)
            {
                hoverNode = -1;
                repaint();
            }
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            dragNode = hitTestNode(e.position);
            if (dragNode < 0) return;
            auto& activeP = isLinked() ? linkP : ownP;
            for (auto* p : activeP) if (p) p->beginChangeGesture();
            applyDrag(e.position);
        }

        void mouseDrag(const juce::MouseEvent& e) override
        {
            if (dragNode >= 0) applyDrag(e.position);
        }

        void mouseUp(const juce::MouseEvent&) override
        {
            if (dragNode < 0) return;
            auto& activeP = isLinked() ? linkP : ownP;
            for (auto* p : activeP) if (p) p->endChangeGesture();
            dragNode = -1;
            repaint();
        }

        void mouseDoubleClick(const juce::MouseEvent&) override
        {
            auto& activeP = isLinked() ? linkP : ownP;
            for (auto* p : activeP)
            {
                if (!p) continue;
                p->beginChangeGesture();
                p->setValueNotifyingHost(p->getDefaultValue());
                p->endChangeGesture();
            }
            repaint();
        }

    private:
        bool isLinked() const noexcept { return linkFlag != nullptr && linkFlag->getValue() >= 0.5f; }

        int hitTestNode(juce::Point<float> pos) const
        {
            const auto& activeP = isLinked() ? linkP : ownP;
            HardwareLookAndFeel::ADSR env;
            env.attack = activeP[0]->getValue();
            env.decay = activeP[1]->getValue();
            env.sustain = activeP[2]->getValue();
            env.release = activeP[3]->getValue();
            const auto pts = HardwareLookAndFeel::adsrNodePoints(getLocalBounds().toFloat(), env);
            int best = -1;
            float bestDist = 14.0f;
            for (size_t i = 0; i < pts.size(); ++i)
            {
                const float d = pos.getDistanceFrom(pts[i]);
                if (d < bestDist)
                {
                    bestDist = d;
                    best = static_cast<int>(i);
                }
            }
            return best;
        }

        void applyDrag(juce::Point<float> pos)
        {
            auto& activeP = isLinked() ? linkP : ownP;
            HardwareLookAndFeel::ADSR env;
            env.attack = activeP[0]->getValue();
            env.decay = activeP[1]->getValue();
            env.sustain = activeP[2]->getValue();
            env.release = activeP[3]->getValue();
            const auto next = HardwareLookAndFeel::dragADSRNode(getLocalBounds().toFloat(), env, dragNode, pos);
            activeP[0]->setValueNotifyingHost(next.attack);
            activeP[1]->setValueNotifyingHost(next.decay);
            activeP[2]->setValueNotifyingHost(next.sustain);
            activeP[3]->setValueNotifyingHost(next.release);
            repaint();
        }

        void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
        void parameterGestureChanged(int, bool) override {}

        HardwareLookAndFeel& ui;
        std::array<juce::AudioProcessorParameter*, 4> ownP {};
        std::array<juce::AudioProcessorParameter*, 4> linkP {};
        juce::AudioProcessorParameter* linkFlag = nullptr;
        std::atomic<float>& playhead;
        std::atomic<bool> dirty { false };
        int hoverNode = -1;
        int dragNode = -1;
        float shownPlayhead = -1.0f;
    };

    void refreshMeters() override
    {
        if (mixFader) mixFader->syncIfDirty();
        if (ampAdsr) ampAdsr->syncIfDirty();
        if (fltAdsr) fltAdsr->syncIfDirty();
        for (auto& c : ledControls) c->syncIfDirty();
        repaint(924, 499, 15, 15);
    }

    PluginProcessor& synth;
    std::vector<std::unique_ptr<LedButtonControl>> ledControls;
    std::unique_ptr<HorizontalFader> mixFader;
    std::unique_ptr<AdsrDisplayComponent> ampAdsr;
    std::unique_ptr<AdsrDisplayComponent> fltAdsr;
};

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new Editor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
