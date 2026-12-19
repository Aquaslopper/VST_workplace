#include "PluginProcessor.h"
#include "Jupiter8Editor.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
constexpr double kPi    = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

// §7-safe NaN/Inf check — works under /fp:fast (bitwise, not std::isnan)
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
    if (t < dt)
    {
        const double x = t / dt;
        return x + x - x * x - 1.0;
    }
    if (t > 1.0 - dt)
    {
        const double x = (t - 1.0) / dt;
        return x * x + x + x + 1.0;
    }
    return 0.0;
}

double evalOsc(int wave, double phase, double step, double pulseWidth,
               uint32_t& noiseSeed) noexcept
{
    const double t = wrap01(phase);
    switch (wave)
    {
        case 0: // Triangle
            return t < 0.5 ? (4.0 * t - 1.0) : (3.0 - 4.0 * t);

        case 1: // Sawtooth (PolyBLEP)
            return 2.0 * t - 1.0 - polyBlep(t, step);

        case 2: // Pulse (PolyBLEP, PWM)
        {
            const double pw = juce::jlimit(0.05, 0.95, pulseWidth);
            double s = t < pw ? 1.0 : -1.0;
            s += polyBlep(t, step);
            s -= polyBlep(wrap01(t - pw + 1.0), step);
            return s;
        }

        case 3: // Square (fixed 50%)
        {
            double s = t < 0.5 ? 1.0 : -1.0;
            s += polyBlep(t, step);
            s -= polyBlep(wrap01(t - 0.5 + 1.0), step);
            return s;
        }

        default:
            return nextBipolar(noiseSeed) * 0.7;
    }
}

double evalNoise(uint32_t& seed) noexcept
{
    return nextBipolar(seed) * 0.7;
}

double readLinear(const double* buf, int size, int writeIdx,
                  double delaySamples) noexcept
{
    if (size < 4 || buf == nullptr) return 0.0;
    const double maxD = static_cast<double>(size - 2);
    const double d = juce::jlimit(1.0, maxD, delaySamples);
    double r = static_cast<double>(writeIdx) - d;
    if (r < 0.0)                             r += static_cast<double>(size);
    if (r >= static_cast<double>(size))      r -= static_cast<double>(size);
    const int i0 = juce::jlimit(0, size - 1, static_cast<int>(r));
    const int i1 = (i0 + 1 == size) ? 0 : (i0 + 1);
    const double frac = juce::jlimit(0.0, 1.0, r - static_cast<double>(i0));
    const double y = buf[i0] + frac * (buf[i1] - buf[i0]);
    return finiteValue(y) && std::abs(y) >= 1.0e-24 ? y : 0.0;
}

// §7: [-2.0, 2.0] hard safety clamp inside dither output — no hidden limiter
template <typename T>
T ditherOut(double x, uint32_t& seed) noexcept
{
    if (!finiteValue(x) || std::abs(x) < 1.0e-24) return T{};
    int exp = 0;
    std::frexp(x, &exp);
    const double n = (static_cast<double>(xorshift32(seed)) - 2147483648.0)
                     * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    return static_cast<T>(juce::jlimit(-2.0, 2.0, x + std::ldexp(n, exp + 62)));
}
} // namespace

// ---------------------------------------------------------------------------
// Envelope
// ---------------------------------------------------------------------------
double PluginProcessor::Env::process(double dt, double aSec, double dSec,
                                     double sLevel, double rSec) noexcept
{
    switch (stage)
    {
        case EnvStage::Idle:
            return 0.0;

        case EnvStage::Attack:
        {
            const double rate = dt / std::max(0.001, aSec);
            level += rate;
            if (level >= 1.0) { level = 1.0; stage = EnvStage::Decay; }
            return level;
        }
        case EnvStage::Decay:
        {
            const double k = 1.0 - std::exp(-4.60517 * dt / std::max(0.002, dSec));
            level += (sLevel - level) * k;
            if (std::abs(level - sLevel) < 1.0e-4)
            {
                level = sLevel;
                stage = EnvStage::Sustain;
            }
            return level;
        }
        case EnvStage::Sustain:
            level = sLevel;
            return level;

        case EnvStage::Release:
        {
            const double k = 1.0 - std::exp(-4.60517 * dt / std::max(0.002, rSec));
            level -= level * k;
            if (level < 1.0e-4) { level = 0.0; stage = EnvStage::Idle; }
            return level;
        }
    }
    return 0.0;
}

// ---------------------------------------------------------------------------
// Constructor — parameter tree
// ---------------------------------------------------------------------------
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto pctAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; });

    auto keyAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; });

    auto hzAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float f, int)
        {
            return f >= 1000.0f
                       ? juce::String(f / 1000.0f, 2) + " kHz"
                       : juce::String(f, 0) + " Hz";
        });

    auto hzSmallAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float f, int) { return juce::String(f, 2) + " Hz"; });

    auto timeAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int)
        {
            return v < 1.0f ? juce::String(juce::roundToInt(v * 1000.0f)) + " ms"
                            : juce::String(v, 2) + " s";
        });

    auto dbAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 1) + " dB"; });

    auto qAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 2) + " Q"; });

    auto stAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 1) + " st"; });

    auto st1Attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 1) + " st"; });

    auto centAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 1) + " ct"; });

    auto octAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(v, 2) + " oct"; });

    // ---- helper lambdas ---------------------------------------------------
    auto addF = [&](Group& g, Param p, const char* id, const char* name,
                    float lo, float hi, float init,
                    juce::AudioParameterFloatAttributes attrs,
                    float skew = 0.0f, float interval = 0.0f)
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(lo, hi, interval, skew), init, attrs);
        fltParams[p] = param.get();
        g.addChild(std::move(param));
    };

    auto addHz = [&](Group& g, Param p, const char* id, const char* name,
                     float lo, float hi, float init)
    {
        juce::NormalisableRange<float> r(lo, hi, 0.0f);
        r.setSkewForCentre(std::sqrt(lo * hi) * 1.4f);
        auto param = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID(id, 1), name, r, init, hzAttrs);
        fltParams[p] = param.get();
        g.addChild(std::move(param));
    };

    auto addC = [&](Group& g, Param p, const char* id, const char* name,
                    const juce::StringArray& choices, int init)
    {
        auto param = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID(id, 1), name, choices, init);
        chcParams[p] = param.get();
        g.addChild(std::move(param));
    };

    auto addB = [&](Group& g, Param p, const char* id, const char* name, bool init)
    {
        auto param = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID(id, 1), name, init);
        bolParams[p] = param.get();
        g.addChild(std::move(param));
    };

    // 1. VCO Mod
    auto gMod = std::make_unique<Group>("vcomod", "VCO Mod", "|");
    addF(*gMod, vcoLfoMod, "vco_lfo_mod", "VCO Mod LFO Mod",   0.0f, 1.0f, 0.0f, pctAttrs);
    addF(*gMod, vcoEnvMod, "vco_env_mod", "VCO Mod ENV Mod",    0.0f, 1.0f, 0.0f, pctAttrs);
    addC(*gMod, vcoModSw,  "vco_mod_sw",  "VCO Mod Switch",     { "VCO-1", "Both", "VCO-2" }, 1);
    addF(*gMod, pwm,       "pwm",         "VCO Mod Pulse Width", 0.0f, 1.0f, 0.5f, pctAttrs);
    addC(*gMod, pwmMode,   "pwm_mode",    "VCO Mod PWM Mode",   { "Manual", "LFO", "ENV-1" }, 0);
    addParameterGroup(std::move(gMod));

    // 2. VCO-1 / Mixer
    auto gVco1 = std::make_unique<Group>("vco1", "VCO-1", "|");
    addC(*gVco1, vco1Wave,  "vco1_wave",  "VCO-1 Waveform",   { "Triangle", "Saw", "Pulse", "Square" }, 1);
    addC(*gVco1, vco1Range, "vco1_range", "VCO-1 Range",       { "16'", "8'", "4'", "2'" }, 1);
    addF(*gVco1, crossMod,  "cross_mod",  "VCO-1 Cross Mod",   0.0f, 1.0f, 0.0f, pctAttrs);
    addF(*gVco1, vco1Level, "vco1_level", "VCO-1 Level",       0.0f, 1.0f, 1.0f, pctAttrs);
    addF(*gVco1, vco2Level, "vco2_level", "VCO-1 VCO-2 Level", 0.0f, 1.0f, 1.0f, pctAttrs);
    addHz(*gVco1, hpfCutoff, "hpf_cutoff", "VCO-1 HPF Cutoff", 20.0f, 8000.0f, 20.0f);
    addParameterGroup(std::move(gVco1));

    // 3. VCO-2
    auto gVco2 = std::make_unique<Group>("vco2", "VCO-2", "|");
    addC(*gVco2, vco2Wave,  "vco2_wave",  "VCO-2 Waveform",   { "Triangle", "Saw", "Pulse", "Noise" }, 1);
    addC(*gVco2, vco2Range, "vco2_range", "VCO-2 Range",       { "16'", "8'", "4'", "2'" }, 1);
    addB(*gVco2, vco2Low,   "vco2_low",   "VCO-2 Low Freq",   false);
    addF(*gVco2, vco2Sub,   "vco2_sub",   "VCO-2 Sub Range",  -36.0f, 36.0f, 0.0f, stAttrs, 1.0f, 1.0f);
    addF(*gVco2, vco2Fine,  "vco2_fine",  "VCO-2 Fine Tune",  -50.0f, 50.0f, 0.0f, centAttrs, 1.0f, 1.0f);
    addB(*gVco2, vco2Sync,  "vco2_sync",  "VCO-2 Sync",       false);
    addParameterGroup(std::move(gVco2));

    // 4. VCF
    auto gVcf = std::make_unique<Group>("vcf", "VCF", "|");
    addHz(*gVcf, vcfCutoff, "vcf_cutoff", "VCF Cutoff",   20.0f, 20000.0f, 2000.0f);
    addF(*gVcf, vcfReso,    "vcf_reso",   "VCF Resonance", 0.5f, 12.0f, 0.7f, qAttrs);
    addC(*gVcf, vcfSlope,   "vcf_slope",  "VCF Slope",     { "-12dB", "-24dB" }, 1);
    addF(*gVcf, vcfEnvMod,  "vcf_env_mod","VCF ENV Mod",   0.0f, 1.0f, 0.0f, pctAttrs);
    addC(*gVcf, vcfEnvSel,  "vcf_env_sel","VCF ENV Sel",   { "ENV-1", "ENV-2" }, 0);
    addF(*gVcf, vcfLfoMod,  "vcf_lfo_mod","VCF LFO Mod",   0.0f, 1.0f, 0.0f, pctAttrs);
    addF(*gVcf, vcfKey,     "vcf_key",    "VCF Key Follow", 0.0f, 1.2f, 0.5f, keyAttrs);
    addParameterGroup(std::move(gVcf));

    // 5. VCA / ENV-1
    auto gVca = std::make_unique<Group>("vcaenv1", "VCA / ENV-1", "|");
    addF(*gVca, vcaLevel, "vca_level", "VCA Level", 0.0f, 1.0f, 1.0f, pctAttrs);
    addC(*gVca, vcaLfo,   "vca_lfo",   "VCA LFO Mod", { "0", "1", "2", "3" }, 0);

    auto gEnv1 = std::make_unique<Group>("env1adsr", "ENV-1", "|");
    addF(*gEnv1, env1A, "env1_a", "VCA / ENV-1 Attack",  0.001f, 5.0f,  0.005f, timeAttrs, 0.35f);
    addF(*gEnv1, env1D, "env1_d", "VCA / ENV-1 Decay",   0.001f, 10.0f, 0.2f,   timeAttrs, 0.35f);
    addF(*gEnv1, env1S, "env1_s", "VCA / ENV-1 Sustain",  0.0f,  1.0f,  0.7f,   pctAttrs);
    addF(*gEnv1, env1R, "env1_r", "VCA / ENV-1 Release", 0.001f, 10.0f, 0.2f,   timeAttrs, 0.35f);
    gVca->addChild(std::move(gEnv1));

    addB(*gVca, env1Key, "env1_key", "VCA / ENV-1 Key Follow", false);
    addC(*gVca, env1Pol, "env1_pol", "VCA / ENV-1 Polarity",   { "Normal", "Inverse" }, 0);
    addParameterGroup(std::move(gVca));

    // 6. ENV-2 / LFO
    auto gEnv2 = std::make_unique<Group>("env2lfo", "ENV-2 / LFO", "|");
    auto gEnv2Adsr = std::make_unique<Group>("env2adsr", "ENV-2", "|");
    addF(*gEnv2Adsr, env2A, "env2_a", "ENV-2 / LFO Attack",  0.001f, 5.0f,  0.01f, timeAttrs, 0.35f);
    addF(*gEnv2Adsr, env2D, "env2_d", "ENV-2 / LFO Decay",   0.001f, 10.0f, 0.3f,  timeAttrs, 0.35f);
    addF(*gEnv2Adsr, env2S, "env2_s", "ENV-2 / LFO Sustain",  0.0f,  1.0f,  0.8f,  pctAttrs);
    addF(*gEnv2Adsr, env2R, "env2_r", "ENV-2 / LFO Release", 0.001f, 10.0f, 0.3f,  timeAttrs, 0.35f);
    gEnv2->addChild(std::move(gEnv2Adsr));
    addB(*gEnv2, env2Key, "env2_key", "ENV-2 / LFO Key Follow", false);

    auto gLfo = std::make_unique<Group>("lfo", "LFO", "|");
    addC(*gLfo, lfoWave, "lfo_wave",       "ENV-2 / LFO Waveform",
         { "Sine", "Triangle", "Saw", "Square", "Random" }, 0);
    addF(*gLfo, lfoRate,  "lfo_rate",      "ENV-2 / LFO Rate",  0.05f, 40.0f, 4.0f, hzSmallAttrs, 0.35f);
    addF(*gLfo, lfoDelay, "env2_lfo_delay","ENV-2 / LFO Delay", 0.0f,  4.0f,  0.0f, timeAttrs, 0.5f);
    gEnv2->addChild(std::move(gLfo));
    addParameterGroup(std::move(gEnv2));

    // 7. Arp / Assign
    auto gArp = std::make_unique<Group>("arpassign", "Arp / Assign", "|");
    auto gArpRow = std::make_unique<Group>("arp", "Arp", "|");
    addB(*gArpRow, arpOn,    "arp_on",    "Arp / Assign Arp On",   false);
    addF(*gArpRow, arpRate,  "arp_rate",  "Arp / Assign Arp Rate", 1.0f, 20.0f, 8.0f, hzSmallAttrs, 0.5f);
    addC(*gArpRow, arpRange, "arp_range", "Arp / Assign Arp Range",{ "1", "2", "3", "4" }, 1);
    addC(*gArpRow, arpMode,  "arp_mode",  "Arp / Assign Arp Mode", { "Up", "Down", "U&D", "Random" }, 0);
    gArp->addChild(std::move(gArpRow));

    addC(*gArp, assigner,  "assigner",  "Arp / Assign Assigner",   { "Solo", "Unison", "Poly-1", "Poly-2" }, 3);
    addF(*gArp, portaTime, "porta_time","Arp / Assign Portamento", 0.0f, 2.0f, 0.0f, timeAttrs, 0.4f);
    addB(*gArp, portaOn,   "porta_on",  "Arp / Assign Porta On",  false);
    addParameterGroup(std::move(gArp));

    // 8. Master
    auto gMaster = std::make_unique<Group>("master", "Master", "|");
    addC(*gMaster, chorus, "chorus", "Master Chorus", { "Off", "I", "II" }, 2);
    addF(*gMaster, tune,   "tune",   "Master Tune",  -50.0f, 50.0f, 0.0f, centAttrs, 1.0f, 1.0f);
    addF(*gMaster, volume, "volume", "Master Volume", -24.0f, 12.0f, -6.0f, dbAttrs, 1.0f, 0.1f);
    addF(*gMaster, bendPitch,  "bend_pitch",  "Master Bend Pitch",  0.0f, 12.0f, 2.0f, st1Attrs, 1.0f, 0.1f);
    addF(*gMaster, bendFilter, "bend_filter", "Master Bend Filter", 0.0f, 4.0f,  0.0f, octAttrs, 1.0f, 0.1f);

    auto gModLfo = std::make_unique<Group>("modlfo", "Mod LFO", "|");
    addF(*gModLfo, modRise, "mod_rise", "Master Mod LFO Rise", 0.0f, 2.0f, 0.1f, timeAttrs, 0.4f);
    addF(*gModLfo, modVco,  "mod_vco",  "Master Mod LFO VCO",  0.0f, 1.0f, 0.0f, pctAttrs);
    addF(*gModLfo, modVcf,  "mod_vcf",  "Master Mod LFO VCF",  0.0f, 1.0f, 0.0f, pctAttrs);
    gMaster->addChild(std::move(gModLfo));
    addParameterGroup(std::move(gMaster));

    reset();
}

// ---------------------------------------------------------------------------
// Parameter helpers
// ---------------------------------------------------------------------------
double PluginProcessor::readFlt(Param p) const noexcept
{
    const auto* pr = fltParams[p];
    if (pr == nullptr) return 0.0;
    const double v = pr->get();
    const auto& r = pr->getNormalisableRange();
    return finiteValue(v) ? juce::jlimit(static_cast<double>(r.start),
                                          static_cast<double>(r.end), v) : r.start;
}

int PluginProcessor::readChc(Param p) const noexcept
{
    const auto* pr = chcParams[p];
    return pr != nullptr ? juce::jlimit(0, pr->choices.size() - 1, pr->getIndex()) : 0;
}

bool PluginProcessor::readBol(Param p) const noexcept
{
    const auto* pr = bolParams[p];
    return pr != nullptr && pr->get();
}

// ---------------------------------------------------------------------------
// Prepare / Reset
// ---------------------------------------------------------------------------
void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const double sr = finiteValue(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
    currentSampleRate = sr;
    dt = 1.0 / sr;
    chorusSize = std::max(16, static_cast<int>(std::ceil(0.03 * sr)) + 4);
    chorusBuffer.setSize(2, chorusSize, false, true, false);
    reset();
}

void PluginProcessor::reset()
{
    for (auto& v : voices)
    {
        v.hardReset();
        const auto idx = static_cast<uint32_t>(&v - &voices[0]);
        v.noiseSeed = 0x9e3779b9u + idx * 0x45d9f3bu;
    }
    noteAge       = 0;
    pitchBend     = 0.0;
    modWheel      = 0.0;
    modLevel      = 0.0;
    modLfoPhase   = 0.0;
    sustainDown   = false;
    lastFreqHz    = 261.63;
    lastNoteActive = false;
    monoStackSize = 0;
    arpHeldSize   = 0;
    arpCurrentNote = -1;
    arpPhase      = 0.0;
    arpStep       = 0;
    arpDir        = 1;
    chorusBuffer.clear();
    chorusWrite   = 0;
    chorusPhase   = 0.0;
    smCutoff      = readFlt(vcfCutoff);
    smReso        = readFlt(vcfReso);
    smHpf         = readFlt(hpfCutoff);
    smMasterGain  = std::pow(10.0, readFlt(volume) / 20.0);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo()
        || out == juce::AudioChannelSet::mono();
}

// ---------------------------------------------------------------------------
// Note handling
// ---------------------------------------------------------------------------
void PluginProcessor::triggerNoteOn(int note) noexcept
{
    const int assign = readChc(assigner);
    const double targetHz = 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0);
    const bool porta = readBol(portaOn) && readFlt(portaTime) >= 0.001;
    const double keyScale1 = readBol(env1Key)
        ? juce::jlimit(0.25, 4.0, std::exp2((60.0 - static_cast<double>(note)) / 24.0)) : 1.0;
    const double keyScale2 = readBol(env2Key)
        ? juce::jlimit(0.25, 4.0, std::exp2((60.0 - static_cast<double>(note)) / 24.0)) : 1.0;

    if (assign == 0 || assign == 1) // Solo / Unison
    {
        bool found = false;
        for (int i = 0; i < monoStackSize; ++i)
            if (monoStack[static_cast<size_t>(i)] == note) { found = true; break; }
        if (!found && monoStackSize < maxHeld)
            monoStack[static_cast<size_t>(monoStackSize++)] = note;

        const int count = (assign == 0) ? 1 : maxVoices;
        for (int i = 0; i < count; ++i)
        {
            auto& v = voices[static_cast<size_t>(i)];
            const bool wasActive = v.active && v.env2.stage != EnvStage::Idle
                                            && v.env2.stage != EnvStage::Release;
            v.active = true;
            v.held = true;
            v.sustained = false;
            v.note = note;
            v.age = ++noteAge;
            v.targetFreqHz = targetHz;
            v.keyScale1 = keyScale1;
            v.keyScale2 = keyScale2;

            if (!wasActive)
            {
                v.phase1 = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
                v.phase2 = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
                v.lfoPhase = 0.0;
                v.lfoDelayEnv = 0.0;
                v.clearFilters();
                v.env1.noteOn();
                v.env2.noteOn();
                v.stealGain = 1.0;
                v.freqHz = (porta && lastNoteActive) ? lastFreqHz : targetHz;
            }
            else if (!porta) v.freqHz = targetHz;
        }
        lastFreqHz = targetHz;
        lastNoteActive = true;
        return;
    }

    // Poly-1 / Poly-2
    int chosen = -1;
    for (int i = 0; i < maxVoices; ++i)
        if (voices[static_cast<size_t>(i)].active &&
            voices[static_cast<size_t>(i)].note == note)
        { chosen = i; break; }

    if (chosen < 0)
        for (int i = 0; i < maxVoices; ++i)
            if (!voices[static_cast<size_t>(i)].active ||
                 voices[static_cast<size_t>(i)].env2.stage == EnvStage::Idle)
            { chosen = i; break; }

    if (chosen < 0 && assign == 3) // Poly-2 steals oldest
    {
        uint64_t oldest = UINT64_MAX;
        for (int i = 0; i < maxVoices; ++i)
            if (voices[static_cast<size_t>(i)].age < oldest)
            {
                oldest = voices[static_cast<size_t>(i)].age;
                chosen = i;
            }
    }

    if (chosen < 0) return;

    auto& v = voices[static_cast<size_t>(chosen)];
    const bool stealing = v.active && v.env2.stage != EnvStage::Idle && v.note != note;

    if (!v.active || v.env2.stage == EnvStage::Idle)
    {
        v.phase1 = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
        v.phase2 = nextBipolar(v.noiseSeed) * 0.5 + 0.5;
        v.lfoPhase = 0.0;
        v.lfoDelayEnv = 0.0;
        v.clearFilters();
    }

    v.active = true;
    v.held = true;
    v.sustained = false;
    v.note = note;
    v.age = ++noteAge;
    v.targetFreqHz = targetHz;
    v.keyScale1 = keyScale1;
    v.keyScale2 = keyScale2;

    bool legato = false;
    for (auto& o : voices)
        if (&o != &v && o.active && o.held) { legato = true; break; }
    v.freqHz = (porta && (legato || lastNoteActive)) ? lastFreqHz : targetHz;
    v.stealGain = stealing ? 0.85 : 1.0;
    v.env1.noteOn();
    v.env2.noteOn();
    lastFreqHz = targetHz;
    lastNoteActive = true;
}

void PluginProcessor::triggerNoteOff(int note) noexcept
{
    const int assign = readChc(assigner);

    if (assign == 0 || assign == 1) // mono
    {
        for (int i = 0; i < monoStackSize; ++i)
            if (monoStack[static_cast<size_t>(i)] == note)
            {
                for (int j = i; j < monoStackSize - 1; ++j)
                    monoStack[static_cast<size_t>(j)] = monoStack[static_cast<size_t>(j + 1)];
                --monoStackSize;
                break;
            }

        const int count = (assign == 0) ? 1 : maxVoices;

        if (monoStackSize > 0)
        {
            const int prev = monoStack[static_cast<size_t>(monoStackSize - 1)];
            const double prevHz = 440.0 * std::pow(2.0, (static_cast<double>(prev) - 69.0) / 12.0);
            for (int i = 0; i < count; ++i)
            {
                auto& v = voices[static_cast<size_t>(i)];
                if (!v.active) continue;
                v.note = prev;
                v.targetFreqHz = prevHz;
                if (!(readBol(portaOn) && readFlt(portaTime) >= 0.001))
                    v.freqHz = prevHz;
            }
            lastFreqHz = prevHz;
            lastNoteActive = true;
        }
        else
        {
            for (int i = 0; i < count; ++i)
            {
                auto& v = voices[static_cast<size_t>(i)];
                if (!v.active) continue;
                v.held = false;
                if (sustainDown) v.sustained = true;
                else { v.env1.noteOff(); v.env2.noteOff(); }
            }
            lastNoteActive = false;
        }
        return;
    }

    // Poly
    for (auto& v : voices)
    {
        if (v.active && v.note == note && v.held)
        {
            v.held = false;
            if (sustainDown) v.sustained = true;
            else { v.env1.noteOff(); v.env2.noteOff(); }
        }
    }
    bool anyHeld = false;
    for (auto& v : voices)
        if (v.active && v.held) { anyHeld = true; break; }
    lastNoteActive = anyHeld;
}

void PluginProcessor::arpNoteOn(int note) noexcept
{
    for (int i = 0; i < arpHeldSize; ++i)
        if (arpHeld[static_cast<size_t>(i)] == note) return;
    if (arpHeldSize >= maxHeld) return;

    int pos = arpHeldSize;
    while (pos > 0 && arpHeld[static_cast<size_t>(pos - 1)] > note)
    {
        arpHeld[static_cast<size_t>(pos)] = arpHeld[static_cast<size_t>(pos - 1)];
        --pos;
    }
    arpHeld[static_cast<size_t>(pos)] = note;
    ++arpHeldSize;
}

void PluginProcessor::arpNoteOff(int note) noexcept
{
    for (int i = 0; i < arpHeldSize; ++i)
        if (arpHeld[static_cast<size_t>(i)] == note)
        {
            for (int j = i; j < arpHeldSize - 1; ++j)
                arpHeld[static_cast<size_t>(j)] = arpHeld[static_cast<size_t>(j + 1)];
            --arpHeldSize;
            break;
        }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& msg) noexcept
{
    const bool arp = readBol(arpOn);

    if (msg.isNoteOn())
    {
        if (arp) arpNoteOn(msg.getNoteNumber());
        else     triggerNoteOn(msg.getNoteNumber());
    }
    else if (msg.isNoteOff())
    {
        if (arp) arpNoteOff(msg.getNoteNumber());
        else     triggerNoteOff(msg.getNoteNumber());
    }
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        sustainDown = false;
        monoStackSize = 0;
        arpHeldSize = 0;
        arpCurrentNote = -1;
        for (auto& v : voices)
        {
            v.held = v.sustained = false;
            v.env1.noteOff();
            v.env2.noteOff();
        }
        lastNoteActive = false;
    }
    else if (msg.isPitchWheel())
    {
        pitchBend = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0;
    }
    else if (msg.isController())
    {
        const int cc = msg.getControllerNumber();
        const double val = static_cast<double>(msg.getControllerValue()) / 127.0;
        if (cc == 1) modWheel = val;
        else if (cc == 64)
        {
            sustainDown = val >= 0.5;
            if (!sustainDown)
                for (auto& v : voices)
                    if (v.active && v.sustained)
                    {
                        v.sustained = false;
                        v.env1.noteOff();
                        v.env2.noteOff();
                    }
        }
    }
}

// ---------------------------------------------------------------------------
// Render  (§7 fixes applied — no hidden output limiter, feedback soft-clip,
//          filter state sanitisation, hard [-2,2] safety clamp)
// ---------------------------------------------------------------------------
template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    const auto* outBus = getBus(false, 0);
    const int samples = audio.getNumSamples();
    if (!outBus || !outBus->isEnabled() || audio.getNumChannels() == 0 || samples == 0)
    {
        audio.clear();
        return;
    }

    auto* outL = audio.getWritePointer(0);
    auto* outR = audio.getNumChannels() > 1 ? audio.getWritePointer(1) : nullptr;
    audio.clear();

    // ---- read parameters --------------------------------------------------
    static constexpr std::array<double, 4> kRangeMult { 0.5, 1.0, 2.0, 4.0 };

    const int    w1         = readChc(vco1Wave);
    const int    w2         = readChc(vco2Wave);
    const double r1m        = kRangeMult[static_cast<size_t>(readChc(vco1Range))];
    const double r2m        = kRangeMult[static_cast<size_t>(readChc(vco2Range))];
    const bool   lowFreq    = readBol(vco2Low);
    const double subSt      = readFlt(vco2Sub);
    const double fineMul    = std::pow(2.0, readFlt(vco2Fine) / 1200.0);
    const bool   syncOn     = readBol(vco2Sync);
    const double cross      = readFlt(crossMod);
    const double lvl1       = readFlt(vco1Level);
    const double lvl2       = readFlt(vco2Level);
    const double vcoLfoDepth = readFlt(vcoLfoMod);
    const double vcoEnvDepth = readFlt(vcoEnvMod);
    const int    modSw      = readChc(vcoModSw);
    const double pwmKnob    = readFlt(pwm);
    const int    pwmModeVal = readChc(pwmMode);

    const double vcfEnvDepth  = readFlt(vcfEnvMod);
    const int    vcfEnvSelVal = readChc(vcfEnvSel);
    const double vcfLfoDepth  = readFlt(vcfLfoMod);
    const double vcfKeyValue  = readFlt(vcfKey);
    const bool   fourPole     = readChc(vcfSlope) == 1;

    const double vcaLvl       = readFlt(vcaLevel);
    const double vcaLfoDepth  = static_cast<double>(readChc(vcaLfo)) / 3.0;

    const double a1 = readFlt(env1A), d1 = readFlt(env1D),
                 s1 = readFlt(env1S), r1 = readFlt(env1R);
    const double a2 = readFlt(env2A), d2 = readFlt(env2D),
                 s2 = readFlt(env2S), r2 = readFlt(env2R);
    const bool   env1Inv     = readChc(env1Pol) == 1;

    const int    lfoWaveVal  = readChc(lfoWave);
    const double lfoRateVal  = readFlt(lfoRate);
    const double lfoDelayVal = readFlt(lfoDelay);

    const int    chorusMode      = readChc(chorus);
    const double portaTimeVal    = readFlt(portaTime);
    const bool   portaOnVal      = readBol(portaOn);
    const bool   arpOnVal        = readBol(arpOn);
    const double arpRateVal      = readFlt(arpRate);
    const int    arpRangeVal     = readChc(arpRange) + 1;
    const int    arpModeVal      = readChc(arpMode);

    const double tuneMul        = std::pow(2.0, readFlt(tune) / 1200.0);
    const double bendPitchVal   = readFlt(bendPitch);
    const double bendFilterOct  = readFlt(bendFilter);
    const double modRiseVal     = readFlt(modRise);
    const double modVcoSens     = readFlt(modVco);
    const double modVcfSens     = readFlt(modVcf);

    const double portaCoef = (!portaOnVal || portaTimeVal < 0.001)
                                 ? 1.0
                                 : 1.0 - std::exp(-1.0 / (portaTimeVal * currentSampleRate));

    // Chorus presets (BBD-style: I = gentle, II = wider)
    double choRate = 0.0, choDepth = 0.0, choMix = 0.0;
    if (chorusMode == 1) { choRate = 0.513; choDepth = 0.0010; choMix = 0.5; }
    if (chorusMode == 2) { choRate = 0.863; choDepth = 0.0022; choMix = 0.65; }

    const double voiceNorm = 1.0 / std::sqrt(static_cast<double>(maxVoices));

    // Parameter smoothing deltas
    const double invS  = 1.0 / static_cast<double>(samples);
    const double dCut  = (readFlt(vcfCutoff) - smCutoff) * invS;
    const double dRes  = (readFlt(vcfReso)   - smReso)   * invS;
    const double dHpf  = (readFlt(hpfCutoff) - smHpf)    * invS;
    const double dMst  = (std::pow(10.0, readFlt(volume) / 20.0) - smMasterGain) * invS;

    // ---- per-sample loop --------------------------------------------------
    auto midiIt  = midi.cbegin();
    const auto midiEnd = midi.cend();

    for (int n = 0; n < samples; ++n)
    {
        // Process MIDI events at this sample position
        while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
        {
            handleMidi((*midiIt).getMessage());
            ++midiIt;
        }

        // Smooth parameters
        smCutoff     += dCut;
        smReso       += dRes;
        smHpf        += dHpf;
        smMasterGain += dMst;

        // Arpeggiator
        if (arpOnVal)
        {
            if (arpHeldSize > 0)
            {
                arpPhase += arpRateVal * dt;
                if (arpPhase >= 1.0)
                {
                    arpPhase -= std::floor(arpPhase);
                    const int total = arpHeldSize * arpRangeVal;
                    int idx = 0;
                    if (arpModeVal == 0) // Up
                        idx = arpStep % total;
                    else if (arpModeVal == 1) // Down
                        idx = total - 1 - (arpStep % total);
                    else if (arpModeVal == 2) // U&D
                    {
                        const int period = total > 1 ? (total - 1) * 2 : 1;
                        const int s = arpStep % period;
                        idx = s < total ? s : period - s;
                    }
                    else // Random
                        idx = static_cast<int>(xorshift32(arpSeed) % static_cast<uint32_t>(total));

                    const int noteVal = arpHeld[static_cast<size_t>(idx % arpHeldSize)]
                                        + 12 * (idx / arpHeldSize);

                    if (arpCurrentNote >= 0 && arpCurrentNote != noteVal)
                        triggerNoteOff(arpCurrentNote);
                    if (arpCurrentNote != noteVal)
                    {
                        triggerNoteOn(noteVal);
                        arpCurrentNote = noteVal;
                    }
                    else
                    {
                        triggerNoteOff(noteVal);
                        triggerNoteOn(noteVal);
                    }
                    ++arpStep;
                }
            }
            else if (arpCurrentNote >= 0)
            {
                triggerNoteOff(arpCurrentNote);
                arpCurrentNote = -1;
                arpStep = 0;
                arpPhase = 0.0;
            }
        }
        else if (arpCurrentNote >= 0)
        {
            triggerNoteOff(arpCurrentNote);
            arpCurrentNote = -1;
            arpHeldSize = 0;
            arpStep = 0;
            arpPhase = 0.0;
        }

        // Performance (Mod Wheel) LFO — triangle, 5 Hz, with rise smoothing
        modLfoPhase = wrap01(modLfoPhase + 5.0 * dt);
        const double modLfoVal = modLfoPhase < 0.5
                                     ? (4.0 * modLfoPhase - 1.0)
                                     : (3.0 - 4.0 * modLfoPhase);
        if (modRiseVal > 0.001)
        {
            const double c = 1.0 - std::exp(-1.0 / (modRiseVal * currentSampleRate));
            modLevel += (modWheel - modLevel) * c;
        }
        else
            modLevel = modWheel;

        const double modPitchMul = std::pow(2.0, modLevel * modVcoSens * modLfoVal);
        const double modFilterMul = std::pow(2.0, modLevel * modVcfSens * modLfoVal);

        // Pitch-bend
        const double bendMul = std::pow(2.0, pitchBend * bendPitchVal / 12.0);
        const double bendFilterMul = std::pow(2.0, pitchBend * bendFilterOct);

        // ---- voice loop ---------------------------------------------------
        double sum = 0.0;

        for (auto& v : voices)
        {
            if (!v.active) continue;

            // Portamento
            v.freqHz += (v.targetFreqHz - v.freqHz) * portaCoef;

            // Envelopes
            const double e1raw = v.env1.process(dt * v.keyScale1, a1, d1, s1, r1);
            const double e2    = v.env2.process(dt * v.keyScale2, a2, d2, s2, r2);

            // Check if voice is done
            if (v.env2.stage == EnvStage::Idle && !v.held)
            {
                v.active = false;
                continue;
            }

            // Per-voice LFO
            v.lfoPhase = wrap01(v.lfoPhase + lfoRateVal * dt);
            double rawLfo = 0.0;
            switch (lfoWaveVal)
            {
                case 0: rawLfo = std::sin(kTwoPi * v.lfoPhase); break;
                case 1: rawLfo = v.lfoPhase < 0.5 ? (4.0 * v.lfoPhase - 1.0)
                                                   : (3.0 - 4.0 * v.lfoPhase); break;
                case 2: rawLfo = 2.0 * v.lfoPhase - 1.0; break;
                case 3: rawLfo = v.lfoPhase < 0.5 ? 1.0 : -1.0; break;
                case 4: // S&H random
                {
                    const double prevPhase = v.lfoPhase - lfoRateVal * dt;
                    if (prevPhase < 0.0 || v.lfoPhase < prevPhase + lfoRateVal * dt * 0.5)
                    {
                        if (v.lfoPhase < lfoRateVal * dt * 1.5)
                            v.lfoHold = nextBipolar(v.noiseSeed);
                    }
                    rawLfo = v.lfoHold;
                    break;
                }
                default: break;
            }

            // LFO delay envelope
            if (lfoDelayVal > 0.001)
            {
                const double c = 1.0 - std::exp(-1.0 / (lfoDelayVal * currentSampleRate));
                v.lfoDelayEnv += (1.0 - v.lfoDelayEnv) * c;
            }
            else
                v.lfoDelayEnv = 1.0;

            const double lfoVal = rawLfo * v.lfoDelayEnv;
            const double e1 = env1Inv ? -e1raw : e1raw;

            // VCO pitch modulation
            const double vcoPitchSemis = (lfoVal * vcoLfoDepth + e1 * vcoEnvDepth) * 12.0;
            const double vcoPitchMul = std::pow(2.0, vcoPitchSemis / 12.0);

            // §7: clamp oscillator frequency below Nyquist * 0.45
            const double baseFreq = juce::jlimit(12.0, 0.42 * currentSampleRate,
                                                  v.freqHz * tuneMul * bendMul * modPitchMul);

            // Pulse width
            double pulseWidth = 0.5;
            if (pwmModeVal == 0)
                pulseWidth = 0.05 + 0.9 * pwmKnob;
            else if (pwmModeVal == 1)
                pulseWidth = juce::jlimit(0.05, 0.95, 0.5 + lfoVal * pwmKnob * 0.45);
            else
                pulseWidth = juce::jlimit(0.05, 0.95, 0.5 + e1raw * pwmKnob * 0.45);

            // ---- VCO-1 (Cross Mod: previous VCO-2 sample modulates freq) --
            const double f1 = juce::jlimit(12.0, 0.44 * currentSampleRate,
                                           baseFreq * r1m * vcoPitchMul
                                           * (1.0 + cross * v.prevVco2 * 0.7));
            const double step1 = f1 * dt;
            const bool wrapped1 = (v.phase1 + step1) >= 1.0;
            v.phase1 = wrap01(v.phase1 + step1);
            const double osc1 = evalOsc(w1, v.phase1, step1, pulseWidth, v.noiseSeed);

            // ---- VCO-2 (Sync: VCO-1 wrap resets VCO-2; Low Freq mode) ----
            double f2 = 0.0;
            if (lowFreq)
                f2 = juce::jlimit(0.05, 40.0,
                                  1.0 * std::pow(2.0, subSt / 12.0) * fineMul);
            else
                f2 = juce::jlimit(12.0, 0.44 * currentSampleRate,
                                  baseFreq * r2m * fineMul * vcoPitchMul);

            if (syncOn && wrapped1 && !lowFreq)
                v.phase2 = 0.0;

            const double step2 = f2 * dt;
            v.phase2 = wrap01(v.phase2 + step2);

            double osc2 = 0.0;
            if (w2 == 3) // Noise replaces Square on VCO-2
                osc2 = evalNoise(v.noiseSeed);
            else
                osc2 = evalOsc(w2, v.phase2, step2, pulseWidth, v.noiseSeed);

            v.prevVco2 = osc2;

            // ---- Mixer ----------------------------------------------------
            const bool mod1 = (modSw == 0 || modSw == 1);
            const bool mod2 = (modSw == 2 || modSw == 1);
            double sig = 0.0;
            if (mod1 || mod2)
                sig = (mod1 ? osc1 * lvl1 : 0.0) + (mod2 ? osc2 * lvl2 : 0.0);
            else
                sig = osc1 * lvl1 + osc2 * lvl2;
            sig *= 0.5;

            // ---- HPF (1-pole, non-resonant) -------------------------------
            const double hpfFc = juce::jlimit(20.0, 0.44 * currentSampleRate, smHpf);
            const double hpfAlpha = std::exp(-kTwoPi * hpfFc / currentSampleRate);
            double hp = hpfAlpha * (v.hpfY1 + sig - v.hpfX1);
            v.hpfX1 = sig;
            v.hpfY1 = finiteValue(hp) && std::abs(hp) < 100.0 ? hp : 0.0;
            hp = v.hpfY1;

            // ---- VCF (Ladder filter) --------------------------------------
            // §7: cutoff clamped to sampleRate * 0.45, feedback soft-clipped
            const double envForFilter = (vcfEnvSelVal == 0) ? e1 : e2;
            const double cutMod = vcfEnvDepth * envForFilter * 10000.0
                                + vcfLfoDepth * lfoVal * 4000.0
                                + vcfKeyValue * (v.freqHz - 261.63) * 0.8;

            const double cutFreq = juce::jlimit(20.0, currentSampleRate * 0.45,
                                                (smCutoff + cutMod) * bendFilterMul * modFilterMul);

            const double g = std::tan(kPi * cutFreq / currentSampleRate);
            const double gn = g / (1.0 + g);

            // §7: resonance feedback with soft-clip INSIDE the feedback loop
            const double resoFb = juce::jlimit(0.0, 4.0, (smReso - 0.5) / 11.5 * 4.0);
            double fb = resoFb * v.ladS4;
            // Soft-clip in feedback only (§7: allowed inside feedback loops)
            fb /= (1.0 + std::abs(fb) * 0.25);

            double u = hp - fb;

            // 4-stage one-pole cascade
            v.ladS1 += gn * (u       - v.ladS1);
            v.ladS2 += gn * (v.ladS1 - v.ladS2);
            v.ladS3 += gn * (v.ladS2 - v.ladS3);
            v.ladS4 += gn * (v.ladS3 - v.ladS4);

            double fltOut = fourPole ? v.ladS4 : v.ladS2;

            // §7: State sanitisation — bitwise-safe magnitude check
            if (!(std::abs(v.ladS1) < 100.0) || !(std::abs(v.ladS2) < 100.0) ||
                !(std::abs(v.ladS3) < 100.0) || !(std::abs(v.ladS4) < 100.0))
            {
                v.ladS1 = v.ladS2 = v.ladS3 = v.ladS4 = 0.0;
                fltOut = 0.0;
            }

            // ---- VCA -----------------------------------------------------
            const double trem = juce::jmax(0.0,
                1.0 - vcaLfoDepth * 0.5 + lfoVal * vcaLfoDepth * 0.5);
            const double amp = e2 * vcaLvl * trem * v.stealGain * voiceNorm;

            sum += fltOut * amp;
        }

        // ---- BBD Chorus ---------------------------------------------------
        double gL = sum, gR = sum;
        if (chorusSize >= 16 && chorusMode != 0)
        {
            double* cL = chorusBuffer.getWritePointer(0);
            double* cR = chorusBuffer.getWritePointer(1);
            cL[chorusWrite] = finiteValue(gL) ? gL : 0.0;
            cR[chorusWrite] = finiteValue(gR) ? gR : 0.0;

            chorusPhase = wrap01(chorusPhase + choRate * dt);
            const double modL = std::sin(kTwoPi * chorusPhase);
            const double modR = std::cos(kTwoPi * chorusPhase);

            const double baseSamp = 0.008 * currentSampleRate;
            const double swing    = choDepth * currentSampleRate;
            const double wL = readLinear(cL, chorusSize, chorusWrite,
                                         baseSamp + modL * swing);
            const double wR = readLinear(cR, chorusSize, chorusWrite,
                                         baseSamp + modR * swing);

            gL += choMix * (wL - gL) * 0.7;
            gR += choMix * (wR - gR) * 0.7;

            if (++chorusWrite >= chorusSize) chorusWrite = 0;
        }
        else if (chorusSize >= 16)
        {
            double* cL = chorusBuffer.getWritePointer(0);
            double* cR = chorusBuffer.getWritePointer(1);
            cL[chorusWrite] = finiteValue(gL) ? gL : 0.0;
            cR[chorusWrite] = finiteValue(gR) ? gR : 0.0;
            if (++chorusWrite >= chorusSize) chorusWrite = 0;
        }

        // ---- Master gain --------------------------------------------------
        double yL = gL * smMasterGain;
        double yR = gR * smMasterGain;

        // §7 FIX: REMOVED hidden soft-clipper that was here:
        //   yL /= std::sqrt(1.0 + yL * yL * 0.25);   <-- VIOLATED §7
        //   yR /= std::sqrt(1.0 + yR * yR * 0.25);   <-- VIOLATED §7
        // "No hidden output limiters: do NOT put an unrequested tanh /
        //  soft-clipper or arbitrary gain cut on the master output bus"

        // §7: Mandatory hard safety clamp at [-2.0, +2.0] (+6 dBFS)
        yL = juce::jlimit(-2.0, 2.0, yL);
        yR = juce::jlimit(-2.0, 2.0, yR);

        // Dither + final clamp (ditherOut also contains [-2,2] jlimit)
        outL[n] = ditherOut<T>(yL, fpdL);
        if (outR) outR[n] = ditherOut<T>(yR, fpdR);
    }

    // Drain remaining MIDI
    while (midiIt != midiEnd)
    {
        handleMidi((*midiIt).getMessage());
        ++midiIt;
    }
}

// ---------------------------------------------------------------------------
// processBlock (float / double)
// ---------------------------------------------------------------------------
void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    render(buffer, midi);
}
void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    render(buffer, midi);
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("jupiter8");
    for (auto* p : getParameters())
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(pid->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml || !xml->hasTagName("jupiter8")) return;
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (!pid || !xml->hasAttribute(pid->paramID)) continue;
        const double val = xml->getDoubleAttribute(pid->paramID);
        if (finiteValue(val))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, val)));
    }
}

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------
juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Jupiter8Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
