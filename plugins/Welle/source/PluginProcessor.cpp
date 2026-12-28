#include "PluginProcessor.h"
#include "WelleEditor.h"
#include <juce_dsp/juce_dsp.h>

#include <bit>
#include <cmath>

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kButterworthQ = 0.7071067811865476;
// Gain staging (full map in design/welle/welle-design.md). Every value here
// is a fixed, documented trim -- no hidden limiter, no level detector, no
// makeup that depends on the signal. A single default-patch voice peaks
// near -11 dBFS per channel after the default master gain; an 8-voice
// chord stays clear of the final +-2.0 safety guard.
constexpr double kVoiceGain = 0.55;     // per-voice VCA gain after the filter
constexpr double kSubTrim = 1.5;        // sub sine mixer trim (level 1.0 = 1.5x peak)
constexpr double kChorusFeedback = 0.35;
constexpr double kChorusWetGain = 0.8;  // chorus knob 100% -> modulated tap added at 0.8x its own level ([DESIGN])
constexpr double kReverbInputGain = 0.25;
constexpr double kReverbWetGain = 2.0;  // reverb knob 100% -> wet near dry level (measured)
constexpr double kLoopSoftClipCeiling = 0.5; // DSP_RULES rule 2 feedback-product ceiling
constexpr double kResonancePeakGain = 2.0;   // static Q compensation caps the peak at +6 dB
constexpr double kMaxCutoffRatio = 0.44; // strictly below Nyquist (AGENTS.md section 7)

bool finiteValue(double x) noexcept
{
    // Bitwise exponent test: std::isnan/isinf are unreliable under /fp:fast.
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}

bool finiteValue(float x) noexcept
{
    return (std::bit_cast<uint32_t>(x) & 0x7f800000u) != 0x7f800000u;
}

double sanitizeVal(double x, double lo, double hi, double fallback) noexcept
{
    return finiteValue(x) ? std::clamp(x, lo, hi) : fallback;
}

// Volume parameter domain: the automatable parameter is in dB (linear
// taper in the dB domain, parameter-rules sections 4/6); DSP consumes
// linear gain. Range endpoints preserve the old gain range exactly:
// +20*log10(1.25) dB at the top, -60 dB (gain ~0.001) at the bottom.
constexpr float kVolumeMinDb = -60.0f;
constexpr float kVolumeMaxDb = 1.9382003f; // 20*log10(1.25)

double volumeDbToGain(float db) noexcept
{
    if (!finiteValue(db) || db <= kVolumeMinDb + 0.05f)
        return 0.0f;
    return std::clamp(std::pow(10.0f, std::clamp(db, kVolumeMinDb, kVolumeMaxDb) / 20.0f), 0.0f, 1.25f);
}

float volumeGainToDb(float gain) noexcept
{
    if (!finiteValue(gain) || gain <= 0.001f)
        return kVolumeMinDb;
    return std::clamp(20.0f * std::log10(gain), kVolumeMinDb, kVolumeMaxDb);
}

// Returns 0.0 for non-finite input, otherwise wraps into [0, 1).
double wrap01(double x) noexcept
{
    if (!finiteValue(x))
        return 0.0;
    const double r = x - std::floor(x);
    return (r >= 0.0 && r < 1.0) ? r : 0.0;
}

double polyBlep(double t, double step) noexcept
{
    if (step <= 0.0 || step >= 0.5)
        return 0.0;
    if (t < step)
    {
        const double x = t / step;
        return x + x - x * x - 1.0;
    }
    if (t > 1.0 - step)
    {
        const double x = (t - 1.0) / step;
        return x * x + x + x + 1.0;
    }
    return 0.0;
}

double sanitizeOsc(double x) noexcept
{
    return finiteValue(x) ? std::clamp(x, -1.5, 1.5) : 0.0;
}

// Soft-clipper for feedback products inside delay loops (DSP_RULES rule 2):
// unity small-signal gain, bounded to +-kLoopSoftClipCeiling, so the loop
// gain of a product fb*x through this clipper never exceeds fb.
double softClipProduct(double x) noexcept
{
    if (!finiteValue(x))
        return 0.0;
    return kLoopSoftClipCeiling * std::tanh(x / kLoopSoftClipCeiling);
}

uint32_t xorshift32(uint32_t& seed) noexcept
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

double nextNoise(uint32_t& seed) noexcept
{
    const uint32_t s = xorshift32(seed);
    const double u = static_cast<double>((s >> 8) & 0xffffffu) * (1.0 / 16777216.0);
    return u * 2.0 - 1.0;
}

double evalOsc(int wave, double phase, double step, double pulseWidth, uint32_t& noiseSeed) noexcept
{
    const double t = wrap01(phase);
    const double dtp = sanitizeVal(step, 0.0, 0.49, 0.0);
    switch (wave)
    {
        case welle::kWaveSine:
            return sanitizeOsc(std::sin(kTwoPi * t));
        case welle::kWaveTriangle:
            return sanitizeOsc(t < 0.5 ? 4.0 * t - 1.0 : 3.0 - 4.0 * t);
        case welle::kWaveSaw:
            return sanitizeOsc(2.0 * t - 1.0 - polyBlep(t, dtp));
        case welle::kWaveSquare:
        {
            double s = t < 0.5 ? 1.0 : -1.0;
            s += polyBlep(t, dtp);
            s -= polyBlep(wrap01(t - 0.5 + 1.0), dtp);
            return sanitizeOsc(s);
        }
        case welle::kWaveNoise:
            return sanitizeOsc(nextNoise(noiseSeed) * 0.8);
        case welle::kWavePulse:
        default:
        {
            const double pw = sanitizeVal(pulseWidth, 0.05, 0.95, 0.5);
            double s = t < pw ? 1.0 : -1.0;
            s += polyBlep(t, dtp);
            s -= polyBlep(wrap01(t - pw + 1.0), dtp);
            return sanitizeOsc(s);
        }
    }
}

// Modified Bessel function I0 (series expansion), used by the Kaiser window
// for the half-band decimator coefficients computed in prepareToPlay.
double besselI0(double x) noexcept
{
    double sum = 1.0;
    double term = 1.0;
    const double y = (x * x) / 4.0;
    for (int k = 1; k < 20; ++k)
    {
        term *= y / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
    }
    return sum;
}

// 63-tap windowed-sinc half-band lowpass for 2:1 decimation at the voice-core
// rate. Cutoff 0.21 * fs_os (passband to ~84% of host Nyquist), Kaiser beta
// 8.6, normalised to unity DC gain. Symmetric, linear phase.
std::array<double, 63> makeDecimatorCoeffs()
{
    constexpr int kTaps = 63; // matches Voice::HalfbandDecimator::kTaps
    constexpr int kCentre = kTaps / 2;
    constexpr double kCutoff = 0.21;
    constexpr double kBeta = 8.6;
    std::array<double, kTaps> coeffs {};
    const double norm = besselI0(kBeta);
    double sum = 0.0;
    for (int k = 0; k < kTaps; ++k)
    {
        const double m = static_cast<double>(k - kCentre);
        double sinc = 1.0;
        if (std::abs(m) > 1.0e-12)
            sinc = std::sin(kTwoPi * kCutoff * m) / (kPi * m);
        const double windowArg = kBeta * std::sqrt(std::max(0.0, 1.0 - (m / static_cast<double>(kCentre)) * (m / static_cast<double>(kCentre))));
        const double w = besselI0(windowArg) / norm;
        coeffs[static_cast<size_t>(k)] = 2.0 * kCutoff * sinc * w;
        sum += coeffs[static_cast<size_t>(k)];
    }
    if (finiteValue(sum) && std::abs(sum) > 1.0e-12)
        for (auto& c : coeffs)
            c /= sum;
    return coeffs;
}

double evalLfo(int wave, double phase) noexcept
{
    const double t = wrap01(phase);
    double out = 0.0;
    switch (wave)
    {
        case 1:
            out = t < 0.5 ? 4.0 * t - 1.0 : 3.0 - 4.0 * t;
            break;
        case 2:
            out = 2.0 * t - 1.0;
            break;
        case 3: // soft square: bounded, no click into modulation targets
            out = std::tanh(4.0 * std::sin(kTwoPi * t));
            break;
        case 0:
        default:
            out = std::sin(kTwoPi * t);
            break;
    }
    return finiteValue(out) ? std::clamp(out, -1.0, 1.0) : 0.0;
}

double midiToHz(double semi) noexcept
{
    const double expArg = sanitizeVal((semi - 69.0) / 12.0, -10.0, 10.0, 0.0);
    return 440.0 * std::exp2(expArg);
}

double clampHz(double freq, double sampleRate) noexcept
{
    const double maxHz = std::max(20.0, 0.45 * sampleRate);
    return sanitizeVal(freq, 1.0, maxHz, 440.0);
}

// 1-LSB TPDF dither for single-precision output (Keks pattern).
template <typename T>
double ditherOut(double x, uint32_t& seed) noexcept
{
    if (!finiteValue(x))
        x = 0.0;
    if (x == 0.0 || std::abs(x) < static_cast<double>(std::numeric_limits<T>::min()))
        return 0.0;

    const uint32_t r1 = xorshift32(seed);
    const uint32_t r2 = xorshift32(seed);
    const double u1 = static_cast<double>(r1) / 4294967296.0;
    const double u2 = static_cast<double>(r2) / 4294967296.0;
    const double lsb = (sizeof(T) == 4) ? 1.1920928955078125e-7 : 2.220446049250313e-16;
    return x + (u1 + u2 - 1.0) * lsb;
}

// Mandatory final safety guard (AGENTS.md section 7): finite-check plus a
// hard clamp at +/-2.0. Applied after dither so the bound is exact.
template <typename T>
T applyOutputGuard(double sample) noexcept
{
    if (!finiteValue(sample))
        sample = 0.0;
    return static_cast<T>(std::clamp(sample, -2.0, 2.0));
}

} // namespace

// =============================================================================
// Envelope (linear attack, exponential decay/release — J8X pattern)
// =============================================================================

double PluginProcessor::Env::process(double dt, double aSec, double dSec, double sLevel, double rSec) noexcept
{
    const double stepDt = finiteValue(dt) && dt > 0.0 ? dt : 1.0 / 44100.0;
    const double a = sanitizeVal(aSec, 0.001, 5.0, 0.01);
    const double d = sanitizeVal(dSec, 0.002, 8.0, 0.4);
    const double s = sanitizeVal(sLevel, 0.0, 1.0, 0.0);
    const double r = sanitizeVal(rSec, 0.002, 8.0, 0.6);

    double out = level;
    switch (stage)
    {
        case EnvStage::Idle:
            out = 0.0;
            break;
        case EnvStage::Attack:
        {
            level += stepDt / std::max(0.001, a);
            if (level >= 1.0)
            {
                level = 1.0;
                stage = EnvStage::Decay;
            }
            out = level;
            break;
        }
        case EnvStage::Decay:
        {
            const double k = 1.0 - std::exp(-4.60517 * stepDt / std::max(0.002, d));
            level += (s - level) * k;
            if (std::abs(level - s) < 1.0e-4)
            {
                level = s;
                stage = EnvStage::Sustain;
            }
            out = level;
            break;
        }
        case EnvStage::Sustain:
            level = s;
            out = level;
            break;
        case EnvStage::Release:
        {
            const double k = 1.0 - std::exp(-4.60517 * stepDt / std::max(0.002, r));
            level -= level * k;
            if (level < 1.0e-4)
            {
                level = 0.0;
                stage = EnvStage::Idle;
            }
            out = level;
            break;
        }
    }

    if (!finiteValue(out))
    {
        level = 0.0;
        stage = EnvStage::Idle;
        return 0.0;
    }
    return std::clamp(out, 0.0, 1.0);
}

// =============================================================================
// Construction: grouped parameters, no APVTS (AGENTS.md sections 4-5)
// =============================================================================

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;
    const welle::SoundParams def;

    auto pctAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; });
    auto bipolarPctAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int)
        {
            const int pct = juce::roundToInt(v * 100.0f);
            return (pct > 0 ? "+" : "") + juce::String(pct) + "%";
        });
    auto hzAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float f, int)
        {
            return f >= 1000.0f ? juce::String(f / 1000.0f, 2) + " kHz" : juce::String(f, 0) + " Hz";
        });
    auto hz2Attrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float f, int) { return juce::String(f, 2) + " Hz"; });
    auto timeAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int)
        {
            return v < 1.0f ? juce::String(juce::roundToInt(v * 1000.0f)) + " ms"
                            : juce::String(v, 2) + " s";
        });
    auto centsAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v)) + " ct"; });
    auto stAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return juce::String(juce::roundToInt(v)) + " st"; });
    auto qAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float v, int) { return "Q " + juce::String(v, 2); });
    // Raw parameter value IS dB here (not display-only): string functions
    // format/parse the same domain the DSP converts from (see helpers above).
    auto volumeAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("dB")
        .withStringFromValueFunction(
            [](float v, int)
            {
                if (!finiteValue(v) || v <= kVolumeMinDb + 0.05f)
                    return juce::String("-inf dB");
                return juce::String(std::clamp(v, kVolumeMinDb, kVolumeMaxDb), 1) + " dB";
            })
        .withValueFromStringFunction(
            [](const juce::String& text)
            {
                const auto trimmed = text.trim().toLowerCase();
                if (trimmed.startsWith("-inf"))
                    return kVolumeMinDb;
                const float db = trimmed.replace("db", "").trim().getFloatValue();
                if (!finiteValue(db))
                    return kVolumeMinDb;
                return std::clamp(db, kVolumeMinDb, kVolumeMaxDb);
            });

    auto addF = [&](Group& g, Param p, const char* id, const char* name, float lo, float hi, float init,
                    juce::AudioParameterFloatAttributes attrs, float skew = 1.0f, float interval = 0.0f)
    {
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
            juce::NormalisableRange<float>(lo, hi, interval, skew), init, attrs);
        fltParams[static_cast<size_t>(p)] = param.get();
        g.addChild(std::move(param));
    };
    auto addC = [&](Group& g, Param p, const char* id, const char* name, const juce::StringArray& choices, int init)
    {
        auto param = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID(id, 1), name, choices, init);
        chcParams[static_cast<size_t>(p)] = param.get();
        g.addChild(std::move(param));
    };
    // Power-law skew (setSkewForCentre), NOT a logarithmic taper --
    // JUCE skew is a power law in normalised space (parameter-rules 3.1).
    auto addSkewedHz = [&](Group& g, Param p, const char* id, const char* name, float lo, float hi, float init,
                        juce::AudioParameterFloatAttributes attrs)
    {
        juce::NormalisableRange<float> range(lo, hi, 0.0f);
        range.setSkewForCentre(std::sqrt(lo * hi) * 1.4f);
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name, range, init, attrs);
        fltParams[static_cast<size_t>(p)] = param.get();
        g.addChild(std::move(param));
    };
    auto addTime = [&](Group& g, Param p, const char* id, const char* name, float lo, float hi, float init)
    {
        // Keks makeTimeParam pattern: zero-based times (glide) get a fixed
        // 0.4 power skew so short times keep knob resolution; positive
        // ranges place the knob centre at 1.4x the geometric centre.
        juce::NormalisableRange<float> range(lo, hi, 0.0005f, lo > 0.0f ? 1.0f : 0.4f);
        if (lo > 0.0f)
            range.setSkewForCentre(std::sqrt(lo * hi) * 1.4f);
        auto param = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name, range, init, timeAttrs);
        fltParams[static_cast<size_t>(p)] = param.get();
        g.addChild(std::move(param));
    };

    const juce::StringArray waveChoices { "Sine", "Triangle", "Saw", "Pulse", "Square", "Noise" };

    // 1. OSC 1
    {
        auto g = std::make_unique<Group>("osc1", "Osc 1", "|");
        addC(*g, osc1Wave, "osc1_wave", "Osc 1 Wave", waveChoices, def.osc1Wave);
        addF(*g, osc1Oct, "osc1_oct", "Osc 1 Octave", -3.0f, 3.0f, def.osc1Oct, stAttrs, 1.0f, 1.0f);
        addF(*g, osc1Detune, "osc1_detune", "Osc 1 Detune", -100.0f, 100.0f, def.osc1Detune, centsAttrs, 1.0f, 1.0f);
        addF(*g, osc1Pw, "osc1_pw", "Osc 1 Pulse Width", 0.05f, 0.95f, def.osc1Pw, pctAttrs);
        addF(*g, osc1Level, "osc1_level", "Osc 1 Level", 0.0f, 1.0f, def.osc1Level, pctAttrs);
        addF(*g, crossMod, "cross_mod", "Osc 1 Cross Mod", 0.0f, 1.0f, def.crossMod, pctAttrs);
        addParameterGroup(std::move(g));
    }

    // 2. OSC 2
    {
        auto g = std::make_unique<Group>("osc2", "Osc 2", "|");
        addC(*g, osc2Wave, "osc2_wave", "Osc 2 Wave", waveChoices, def.osc2Wave);
        addF(*g, osc2Semi, "osc2_semi", "Osc 2 Semitones", -24.0f, 24.0f, def.osc2Semi, stAttrs, 1.0f, 1.0f);
        addF(*g, osc2Fine, "osc2_fine", "Osc 2 Fine", -100.0f, 100.0f, def.osc2Fine, centsAttrs, 1.0f, 1.0f);
        addF(*g, osc2Pw, "osc2_pw", "Osc 2 Pulse Width", 0.05f, 0.95f, def.osc2Pw, pctAttrs);
        addF(*g, osc2Level, "osc2_level", "Osc 2 Level", 0.0f, 1.0f, def.osc2Level, pctAttrs);
        addC(*g, osc2Sync, "osc2_sync", "Osc 2 Sync", { "Off", "On" }, def.osc2Sync ? 1 : 0);
        addParameterGroup(std::move(g));
    }

    // 3. SUB + NOISE
    {
        auto g = std::make_unique<Group>("subnoise", "Sub + Noise", "|");
        addF(*g, subLevel, "sub_level", "Sub Level", 0.0f, 1.0f, def.subLevel, pctAttrs);
        addF(*g, noiseLevel, "noise_level", "Noise Level", 0.0f, 1.0f, def.noiseLevel, pctAttrs);
        addParameterGroup(std::move(g));
    }

    // 4. FILTER
    {
        auto g = std::make_unique<Group>("filter", "Filter", "|");
        addSkewedHz(*g, cutoff, "cutoff", "Cutoff", 20.0f, 20000.0f, def.cutoffHz, hzAttrs);
        addF(*g, resonance, "resonance", "Resonance", 0.5f, 12.0f, def.resonanceQ, qAttrs);
        addF(*g, drive, "drive", "Drive", 0.0f, 1.0f, def.drive, pctAttrs);
        addF(*g, keyTrack, "key_track", "Key Track", 0.0f, 1.0f, def.keyTrack, pctAttrs);
        addF(*g, filterEnvAmt, "filter_env_amt", "Filter Env Amt", -1.0f, 1.0f, def.filterEnvAmt, bipolarPctAttrs);
        addC(*g, filterSlope, "filter_slope", "Filter Slope", { "-12 dB", "-24 dB" }, def.filterSlope);
        addParameterGroup(std::move(g));
    }

    // 5. AMP ENV
    {
        auto g = std::make_unique<Group>("ampenv", "Amp Env", "|");
        addTime(*g, ampAttack, "amp_attack", "Amp Attack", 0.001f, 2.0f, def.ampAttack);
        addTime(*g, ampDecay, "amp_decay", "Amp Decay", 0.005f, 8.0f, def.ampDecay);
        addF(*g, ampSustain, "amp_sustain", "Amp Sustain", 0.0f, 1.0f, def.ampSustain, pctAttrs);
        addTime(*g, ampRelease, "amp_release", "Amp Release", 0.005f, 8.0f, def.ampRelease);
        addParameterGroup(std::move(g));
    }

    // 6. FILTER ENV
    {
        auto g = std::make_unique<Group>("filterenv", "Filter Env", "|");
        addTime(*g, filAttack, "filter_attack", "Filter Attack", 0.001f, 2.0f, def.filAttack);
        addTime(*g, filDecay, "filter_decay", "Filter Decay", 0.005f, 8.0f, def.filDecay);
        addF(*g, filSustain, "filter_sustain", "Filter Sustain", 0.0f, 1.0f, def.filSustain, pctAttrs);
        addTime(*g, filRelease, "filter_release", "Filter Release", 0.005f, 8.0f, def.filRelease);
        addF(*g, pwEnvAmt, "pw_env_amt", "PW Env Amt", -1.0f, 1.0f, def.pwEnvAmt, bipolarPctAttrs);
        addParameterGroup(std::move(g));
    }

    // 7. LFO
    {
        auto g = std::make_unique<Group>("lfo", "LFO", "|");
        juce::NormalisableRange<float> lfoRange(0.05f, 40.0f, 0.001f);
        lfoRange.setSkewForCentre(3.0f);
        auto lfoRateParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_rate", 1), "LFO Rate", lfoRange, def.lfoRateHz, hz2Attrs);
        fltParams[static_cast<size_t>(lfoRate)] = lfoRateParam.get();
        g->addChild(std::move(lfoRateParam));
        addC(*g, lfoWave, "lfo_wave", "LFO Wave", { "Sine", "Triangle", "Saw", "Square" }, def.lfoWave);
        addF(*g, lfoAmt, "lfo_amt", "LFO Amount", 0.0f, 1.0f, def.lfoAmt, pctAttrs);
        addC(*g, lfoDest, "lfo_dest", "LFO Dest", { "Filter", "Pitch", "Pan", "Tremolo", "PWM" }, def.lfoDest);
        addF(*g, modAmt, "mod_amt", "Mod Wheel", 0.0f, 1.0f, def.modAmt, pctAttrs);
        addC(*g, modDest, "mod_dest", "Mod Dest", { "None", "Filter", "Pitch", "Pan", "Tremolo", "PWM" }, def.modDest);
        addF(*g, aftertouchAmt, "aftertouch_amt", "Aftertouch", 0.0f, 1.0f, def.aftertouchAmt, pctAttrs);
        addParameterGroup(std::move(g));
    }

    // 8. PERF
    {
        auto g = std::make_unique<Group>("perf", "Perf", "|");
        addTime(*g, glide, "glide", "Glide", 0.0f, 1.5f, def.glideSec);
        addF(*g, velSens, "vel_sens", "Velocity Sens", 0.0f, 1.0f, def.velSens, pctAttrs);
        addF(*g, bendRange, "bend_range", "Bend Range", 1.0f, 24.0f, def.bendRangeSt, stAttrs, 1.0f, 1.0f);
        addF(*g, transpose, "transpose", "Transpose", -12.0f, 12.0f, def.transposeSt, stAttrs, 1.0f, 1.0f);
        addF(*g, tune, "tune", "Master Tune", -100.0f, 100.0f, def.tuneCents, centsAttrs, 1.0f, 1.0f);
        addC(*g, unison, "unison", "Unison", { "1", "2", "3" }, def.unison - 1);
        addF(*g, unisonDetune, "unison_detune", "Unison Detune", 0.0f, 50.0f, def.unisonDetuneCents, centsAttrs);
        addF(*g, spread, "spread", "Spread", 0.0f, 1.0f, def.spread, pctAttrs);
        addC(*g, arpOn, "arp_on", "Arp On", { "Off", "On" }, def.arpOn ? 1 : 0);
        addSkewedHz(*g, arpRate, "arp_rate", "Arp Rate", 1.0f, 20.0f, def.arpRateHz, hz2Attrs);
        addC(*g, arpRange, "arp_range", "Arp Range", { "1", "2", "3", "4" }, def.arpRange - 1);
        addC(*g, arpMode, "arp_mode", "Arp Mode", { "Up", "Down", "UpDown", "Random" }, def.arpMode);
        addParameterGroup(std::move(g));
    }

    // 9. MASTER
    {
        auto g = std::make_unique<Group>("master", "Master", "|");
        // dB-domain range, linear taper, 0.01 dB steps. Version hint 2:
        // v1 was a linear-gain parameter (0..1.25, skew 0.5) with dB only
        // in the display functions; setStateInformation migrates v1 state.
        juce::NormalisableRange<float> volRange(kVolumeMinDb, kVolumeMaxDb, 0.01f);
        auto volParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("volume", 2), "Volume", volRange, volumeGainToDb(def.volume), volumeAttrs);
        fltParams[static_cast<size_t>(volume)] = volParam.get();
        g->addChild(std::move(volParam));
        addF(*g, chorus, "chorus", "Chorus", 0.0f, 1.0f, def.chorus, pctAttrs);
        addF(*g, reverb, "reverb", "Reverb", 0.0f, 1.0f, def.reverb, pctAttrs);
        addTime(*g, reverbTime, "reverb_time", "Reverb Time", 0.2f, 10.0f, def.reverbTimeSec);
        addF(*g, width, "width", "Width", 0.0f, 2.0f, def.width, pctAttrs);
        addParameterGroup(std::move(g));
    }
}

// =============================================================================
// Parameter access / sanitisation
// =============================================================================

float PluginProcessor::readFlt(Param p) const noexcept
{
    const auto* param = fltParams[static_cast<size_t>(p)];
    return param != nullptr ? param->get() : 0.0f;
}

int PluginProcessor::readChc(Param p) const noexcept
{
    const auto* param = chcParams[static_cast<size_t>(p)];
    return param != nullptr ? param->getIndex() : 0;
}

double PluginProcessor::sanitizeValue(double x, double lo, double hi, double fallback) noexcept
{
    return sanitizeVal(x, lo, hi, fallback);
}

int PluginProcessor::sanitizeChoice(int x, int maxIndex) noexcept
{
    return std::clamp(x, 0, std::max(0, maxIndex));
}

welle::SoundParams PluginProcessor::sanitizeSoundParams(const welle::SoundParams& in) noexcept
{
    const welle::SoundParams def;
    welle::SoundParams s;
    s.osc1Wave = sanitizeChoice(in.osc1Wave, 5);
    s.osc1Oct = static_cast<float>(sanitizeValue(in.osc1Oct, -3.0, 3.0, def.osc1Oct));
    s.osc1Detune = static_cast<float>(sanitizeValue(in.osc1Detune, -100.0, 100.0, def.osc1Detune));
    s.osc1Pw = static_cast<float>(sanitizeValue(in.osc1Pw, 0.05, 0.95, def.osc1Pw));
    s.osc1Level = static_cast<float>(sanitizeValue(in.osc1Level, 0.0, 1.0, def.osc1Level));

    s.osc2Wave = sanitizeChoice(in.osc2Wave, 5);
    s.osc2Sync = in.osc2Sync;
    s.crossMod = static_cast<float>(sanitizeValue(in.crossMod, 0.0, 1.0, def.crossMod));
    s.osc2Semi = static_cast<float>(sanitizeValue(in.osc2Semi, -24.0, 24.0, def.osc2Semi));
    s.osc2Fine = static_cast<float>(sanitizeValue(in.osc2Fine, -100.0, 100.0, def.osc2Fine));
    s.osc2Pw = static_cast<float>(sanitizeValue(in.osc2Pw, 0.05, 0.95, def.osc2Pw));
    s.osc2Level = static_cast<float>(sanitizeValue(in.osc2Level, 0.0, 1.0, def.osc2Level));

    s.subLevel = static_cast<float>(sanitizeValue(in.subLevel, 0.0, 1.0, def.subLevel));
    s.noiseLevel = static_cast<float>(sanitizeValue(in.noiseLevel, 0.0, 1.0, def.noiseLevel));

    s.cutoffHz = static_cast<float>(sanitizeValue(in.cutoffHz, 20.0, 20000.0, def.cutoffHz));
    s.resonanceQ = static_cast<float>(sanitizeValue(in.resonanceQ, 0.5, 12.0, def.resonanceQ));
    s.drive = static_cast<float>(sanitizeValue(in.drive, 0.0, 1.0, def.drive));
    s.keyTrack = static_cast<float>(sanitizeValue(in.keyTrack, 0.0, 1.0, def.keyTrack));
    s.filterEnvAmt = static_cast<float>(sanitizeValue(in.filterEnvAmt, -1.0, 1.0, def.filterEnvAmt));
    s.filterSlope = sanitizeChoice(in.filterSlope, 1);
    s.pwEnvAmt = static_cast<float>(sanitizeValue(in.pwEnvAmt, -1.0, 1.0, def.pwEnvAmt));

    s.ampAttack = static_cast<float>(sanitizeValue(in.ampAttack, 0.001, 2.0, def.ampAttack));
    s.ampDecay = static_cast<float>(sanitizeValue(in.ampDecay, 0.005, 8.0, def.ampDecay));
    s.ampSustain = static_cast<float>(sanitizeValue(in.ampSustain, 0.0, 1.0, def.ampSustain));
    s.ampRelease = static_cast<float>(sanitizeValue(in.ampRelease, 0.005, 8.0, def.ampRelease));

    s.filAttack = static_cast<float>(sanitizeValue(in.filAttack, 0.001, 2.0, def.filAttack));
    s.filDecay = static_cast<float>(sanitizeValue(in.filDecay, 0.005, 8.0, def.filDecay));
    s.filSustain = static_cast<float>(sanitizeValue(in.filSustain, 0.0, 1.0, def.filSustain));
    s.filRelease = static_cast<float>(sanitizeValue(in.filRelease, 0.005, 8.0, def.filRelease));

    s.lfoRateHz = static_cast<float>(sanitizeValue(in.lfoRateHz, 0.05, 40.0, def.lfoRateHz));
    s.lfoWave = sanitizeChoice(in.lfoWave, 3);
    s.lfoAmt = static_cast<float>(sanitizeValue(in.lfoAmt, 0.0, 1.0, def.lfoAmt));
    s.lfoDest = sanitizeChoice(in.lfoDest, 4);
    s.modAmt = static_cast<float>(sanitizeValue(in.modAmt, 0.0, 1.0, def.modAmt));
    s.modDest = sanitizeChoice(in.modDest, 5);
    s.aftertouchAmt = static_cast<float>(sanitizeValue(in.aftertouchAmt, 0.0, 1.0, def.aftertouchAmt));

    s.glideSec = static_cast<float>(sanitizeValue(in.glideSec, 0.0, 1.5, def.glideSec));
    s.velSens = static_cast<float>(sanitizeValue(in.velSens, 0.0, 1.0, def.velSens));
    s.bendRangeSt = static_cast<float>(sanitizeValue(in.bendRangeSt, 1.0, 24.0, def.bendRangeSt));
    s.transposeSt = static_cast<float>(sanitizeValue(in.transposeSt, -12.0, 12.0, def.transposeSt));
    s.tuneCents = static_cast<float>(sanitizeValue(in.tuneCents, -100.0, 100.0, def.tuneCents));

    const double unisonD = sanitizeValue(in.unison, 1.0, 3.0, 1.0);
    s.unison = static_cast<int>(std::round(unisonD));
    s.unisonDetuneCents = static_cast<float>(sanitizeValue(in.unisonDetuneCents, 0.0, 50.0, def.unisonDetuneCents));
    s.spread = static_cast<float>(sanitizeValue(in.spread, 0.0, 1.0, def.spread));

    s.volume = static_cast<float>(sanitizeValue(in.volume, 0.0, 1.25, def.volume));
    s.chorus = static_cast<float>(sanitizeValue(in.chorus, 0.0, 1.0, def.chorus));
    s.reverb = static_cast<float>(sanitizeValue(in.reverb, 0.0, 1.0, def.reverb));
    s.reverbTimeSec = static_cast<float>(sanitizeValue(in.reverbTimeSec, 0.2, 10.0, def.reverbTimeSec));
    s.width = static_cast<float>(sanitizeValue(in.width, 0.0, 2.0, def.width));

    s.arpOn = in.arpOn;
    s.arpRateHz = static_cast<float>(sanitizeValue(in.arpRateHz, 1.0, 20.0, def.arpRateHz));
    s.arpRange = static_cast<int>(std::round(sanitizeValue(in.arpRange, 1.0, 4.0, static_cast<double>(def.arpRange))));
    s.arpMode = sanitizeChoice(in.arpMode, 3);
    return s;
}

welle::SoundParams PluginProcessor::readSoundParams() const noexcept
{
    welle::SoundParams p;
    p.osc1Wave = readChc(osc1Wave);
    p.osc1Oct = readFlt(osc1Oct);
    p.osc1Detune = readFlt(osc1Detune);
    p.osc1Pw = readFlt(osc1Pw);
    p.osc1Level = readFlt(osc1Level);

    p.osc2Wave = readChc(osc2Wave);
    p.osc2Semi = readFlt(osc2Semi);
    p.osc2Fine = readFlt(osc2Fine);
    p.osc2Pw = readFlt(osc2Pw);
    p.osc2Level = readFlt(osc2Level);
    p.osc2Sync = readChc(osc2Sync) != 0;
    p.crossMod = readFlt(crossMod);

    p.subLevel = readFlt(subLevel);
    p.noiseLevel = readFlt(noiseLevel);

    p.cutoffHz = readFlt(cutoff);
    p.resonanceQ = readFlt(resonance);
    p.drive = readFlt(drive);
    p.keyTrack = readFlt(keyTrack);
    p.filterEnvAmt = readFlt(filterEnvAmt);
    p.filterSlope = readChc(filterSlope);
    p.pwEnvAmt = readFlt(pwEnvAmt);

    p.ampAttack = readFlt(ampAttack);
    p.ampDecay = readFlt(ampDecay);
    p.ampSustain = readFlt(ampSustain);
    p.ampRelease = readFlt(ampRelease);

    p.filAttack = readFlt(filAttack);
    p.filDecay = readFlt(filDecay);
    p.filSustain = readFlt(filSustain);
    p.filRelease = readFlt(filRelease);

    p.lfoRateHz = readFlt(lfoRate);
    p.lfoWave = readChc(lfoWave);
    p.lfoAmt = readFlt(lfoAmt);
    p.lfoDest = readChc(lfoDest);
    p.modAmt = readFlt(modAmt);
    p.modDest = readChc(modDest);
    p.aftertouchAmt = readFlt(aftertouchAmt);

    p.glideSec = readFlt(glide);
    p.velSens = readFlt(velSens);
    p.bendRangeSt = readFlt(bendRange);
    p.transposeSt = readFlt(transpose);
    p.tuneCents = readFlt(tune);

    p.unison = readChc(unison) + 1;
    p.unisonDetuneCents = readFlt(unisonDetune);
    p.spread = readFlt(spread);

    p.volume = volumeDbToGain(readFlt(volume)); // parameter is dB; SoundParams stays linear gain
    p.chorus = readFlt(chorus);
    p.reverb = readFlt(reverb);
    p.reverbTimeSec = readFlt(reverbTime);
    p.width = readFlt(width);
    p.arpOn = readChc(arpOn) != 0;
    p.arpRateHz = readFlt(arpRate);
    p.arpRange = readChc(arpRange) + 1;
    p.arpMode = readChc(arpMode);

    return sanitizeSoundParams(p);
}

void PluginProcessor::applySoundParams(const welle::SoundParams& raw)
{
    const welle::SoundParams p = sanitizeSoundParams(raw);
    auto setFlt = [this](Param param, float actual)
    {
        if (auto* paramPtr = fltParams[static_cast<size_t>(param)])
            paramPtr->setValueNotifyingHost(paramPtr->convertTo0to1(actual));
    };
    auto setChc = [this](Param param, int index)
    {
        if (auto* paramPtr = chcParams[static_cast<size_t>(param)])
        {
            const int maxIndex = static_cast<int>(paramPtr->choices.size()) - 1;
            const int clamped = sanitizeChoice(index, maxIndex);
            const float norm = maxIndex > 0 ? static_cast<float>(clamped) / static_cast<float>(maxIndex) : 0.0f;
            paramPtr->setValueNotifyingHost(norm);
        }
    };

    setChc(osc1Wave, p.osc1Wave);
    setFlt(osc1Oct, p.osc1Oct);
    setFlt(osc1Detune, p.osc1Detune);
    setFlt(osc1Pw, p.osc1Pw);
    setFlt(osc1Level, p.osc1Level);
    setFlt(crossMod, p.crossMod);

    setChc(osc2Wave, p.osc2Wave);
    setFlt(osc2Semi, p.osc2Semi);
    setFlt(osc2Fine, p.osc2Fine);
    setFlt(osc2Pw, p.osc2Pw);
    setFlt(osc2Level, p.osc2Level);
    setChc(osc2Sync, p.osc2Sync ? 1 : 0);

    setFlt(subLevel, p.subLevel);
    setFlt(noiseLevel, p.noiseLevel);

    setFlt(cutoff, p.cutoffHz);
    setFlt(resonance, p.resonanceQ);
    setFlt(drive, p.drive);
    setFlt(keyTrack, p.keyTrack);
    setFlt(filterEnvAmt, p.filterEnvAmt);
    setChc(filterSlope, p.filterSlope);
    setFlt(pwEnvAmt, p.pwEnvAmt);

    setFlt(ampAttack, p.ampAttack);
    setFlt(ampDecay, p.ampDecay);
    setFlt(ampSustain, p.ampSustain);
    setFlt(ampRelease, p.ampRelease);

    setFlt(filAttack, p.filAttack);
    setFlt(filDecay, p.filDecay);
    setFlt(filSustain, p.filSustain);
    setFlt(filRelease, p.filRelease);

    setFlt(lfoRate, p.lfoRateHz);
    setChc(lfoWave, p.lfoWave);
    setFlt(lfoAmt, p.lfoAmt);
    setChc(lfoDest, p.lfoDest);
    setFlt(modAmt, p.modAmt);
    setChc(modDest, p.modDest);
    setFlt(aftertouchAmt, p.aftertouchAmt);

    setFlt(glide, p.glideSec);
    setFlt(velSens, p.velSens);
    setFlt(bendRange, p.bendRangeSt);
    setFlt(transpose, p.transposeSt);
    setFlt(tune, p.tuneCents);

    setChc(unison, p.unison - 1);
    setFlt(unisonDetune, p.unisonDetuneCents);
    setFlt(spread, p.spread);

    // Volume raw domain is dB; SoundParams carries linear gain.
    if (auto* volPtr = fltParams[static_cast<size_t>(volume)])
        volPtr->setValueNotifyingHost(volPtr->convertTo0to1(volumeGainToDb(p.volume)));
    setFlt(chorus, p.chorus);
    setFlt(reverb, p.reverb);
    setFlt(reverbTime, p.reverbTimeSec);
    setFlt(width, p.width);
    setChc(arpOn, p.arpOn ? 1 : 0);
    setFlt(arpRate, p.arpRateHz);
    setChc(arpRange, p.arpRange - 1);
    setChc(arpMode, p.arpMode);
}

// =============================================================================
// Factory presets (each starts from the init patch, then applies a delta)
// =============================================================================

const std::array<PluginProcessor::FactoryPreset, 12>& PluginProcessor::getFactoryPresets()
{
    static const std::array<FactoryPreset, 12> presets = []
    {
        std::array<FactoryPreset, 12> result {};
        const welle::SoundParams base;

        result[0] = { "Init Saw", base };

        {
            auto p = base;
            p.osc1Wave = welle::kWaveTriangle;
            p.osc2Wave = welle::kWaveSaw;
            p.osc2Fine = 8.0f;
            p.cutoffHz = 750.0f;
            p.resonanceQ = 0.7f;
            p.ampAttack = 0.45f;
            p.ampDecay = 0.8f;
            p.ampSustain = 0.85f;
            p.ampRelease = 1.6f;
            p.filAttack = 0.3f;
            p.filDecay = 0.9f;
            p.filSustain = 0.6f;
            p.filterEnvAmt = 0.25f;
            p.chorus = 0.3f;
            p.reverb = 0.35f;
            p.reverbTimeSec = 3.2f;
            p.unison = 2;
            p.unisonDetuneCents = 9.0f;
            p.spread = 0.7f;
            result[1] = { "Warm Pad", p };
        }

        {
            auto p = base;
            p.osc1Wave = welle::kWaveSine;
            p.osc1Oct = 1.0f;
            p.osc2Wave = welle::kWaveSine;
            p.osc2Semi = 12.0f;
            p.osc2Level = 0.35f;
            p.subLevel = 0.1f;
            p.cutoffHz = 5200.0f;
            p.resonanceQ = 1.4f;
            p.glideSec = 0.09f;
            p.ampDecay = 0.25f;
            p.ampSustain = 0.8f;
            p.ampRelease = 0.7f;
            p.filterEnvAmt = 0.2f;
            p.reverb = 0.25f;
            p.reverbTimeSec = 2.4f;
            result[2] = { "Glass Lead", p };
        }

        {
            auto p = base;
            p.osc1Wave = welle::kWaveTriangle;
            p.osc1Level = 0.35f;
            p.osc2Level = 0.0f;
            p.subLevel = 0.95f;
            p.noiseLevel = 0.12f;
            p.cutoffHz = 320.0f;
            p.resonanceQ = 1.1f;
            p.drive = 0.35f;
            p.filterEnvAmt = 0.85f;
            p.filAttack = 0.003f;
            p.filDecay = 0.22f;
            p.filSustain = 0.05f;
            p.filRelease = 0.25f;
            p.ampAttack = 0.003f;
            p.ampDecay = 0.28f;
            p.ampSustain = 0.25f;
            p.ampRelease = 0.3f;
            p.volume = 0.9f;
            result[3] = { "Deep Bass", p };
        }

        {
            auto p = base;
            p.osc2Wave = welle::kWavePulse;
            p.osc2Pw = 0.35f;
            p.osc2Level = 0.5f;
            p.osc2Fine = -4.0f;
            p.cutoffHz = 1700.0f;
            p.resonanceQ = 1.6f;
            p.drive = 0.3f;
            p.filterEnvAmt = 0.9f;
            p.filDecay = 0.18f;
            p.filSustain = 0.12f;
            p.ampDecay = 0.2f;
            p.ampSustain = 0.3f;
            p.ampRelease = 0.35f;
            p.chorus = 0.18f;
            result[4] = { "Analog Stab", p };
        }

        {
            auto p = base;
            p.osc1Oct = -1.0f;
            p.osc2Semi = 7.0f;
            p.osc2Fine = 10.0f;
            p.osc2Level = 0.5f;
            p.cutoffHz = 240.0f;
            p.resonanceQ = 2.6f;
            p.drive = 0.45f;
            p.ampAttack = 0.9f;
            p.ampDecay = 1.2f;
            p.ampSustain = 0.95f;
            p.ampRelease = 2.8f;
            p.filAttack = 0.8f;
            p.filSustain = 0.7f;
            p.filterEnvAmt = 0.3f;
            p.unison = 3;
            p.unisonDetuneCents = 22.0f;
            p.spread = 0.85f;
            p.reverb = 0.5f;
            p.reverbTimeSec = 6.0f;
            result[5] = { "Dark Drone", p };
        }

        {
            auto p = base;
            p.osc1Wave = welle::kWaveSine;
            p.osc2Wave = welle::kWaveSine;
            p.osc2Semi = 12.0f;
            p.osc2Level = 0.45f;
            p.subLevel = 0.05f;
            p.cutoffHz = 6500.0f;
            p.resonanceQ = 0.6f;
            p.ampAttack = 0.002f;
            p.ampDecay = 1.4f;
            p.ampSustain = 0.0f;
            p.ampRelease = 2.2f;
            p.filterEnvAmt = 0.5f;
            p.filDecay = 0.8f;
            p.filSustain = 0.1f;
            p.chorus = 0.1f;
            p.reverb = 0.4f;
            p.reverbTimeSec = 3.8f;
            result[6] = { "Ephemeral Bell", p };
        }

        {
            auto p = base;
            p.osc2Fine = 12.0f;
            p.osc2Level = 0.55f;
            p.cutoffHz = 7200.0f;
            p.resonanceQ = 1.0f;
            p.drive = 0.2f;
            p.ampDecay = 0.3f;
            p.ampSustain = 0.85f;
            p.filterEnvAmt = 0.3f;
            p.unison = 3;
            p.unisonDetuneCents = 17.0f;
            p.spread = 0.8f;
            p.chorus = 0.35f;
            p.reverb = 0.22f;
            p.reverbTimeSec = 2.0f;
            result[7] = { "Bright Unison", p };
        }

        {
            // Hard sync + cross-mod: OSC 2 slaves OSC 1 and FM-sweeps it.
            auto p = base;
            p.osc1Wave = welle::kWaveSaw;
            p.osc1Level = 0.8f;
            p.osc2Wave = welle::kWaveSquare;
            p.osc2Semi = 7.0f;
            p.osc2Level = 0.65f;
            p.osc2Sync = true;
            p.crossMod = 0.45f;
            p.cutoffHz = 3200.0f;
            p.resonanceQ = 2.2f;
            p.drive = 0.35f;
            p.filterEnvAmt = 0.7f;
            p.filDecay = 0.25f;
            p.filSustain = 0.2f;
            p.ampDecay = 0.25f;
            p.ampSustain = 0.4f;
            p.ampRelease = 0.4f;
            result[8] = { "Sync Metal", p };
        }

        {
            // Slow PWM sweep through the pulse width.
            auto p = base;
            p.osc1Wave = welle::kWavePulse;
            p.osc1Pw = 0.35f;
            p.osc1Level = 0.8f;
            p.osc2Wave = welle::kWaveTriangle;
            p.osc2Semi = -12.0f;
            p.osc2Level = 0.4f;
            p.pwEnvAmt = 0.7f;
            p.cutoffHz = 900.0f;
            p.resonanceQ = 0.8f;
            p.filterSlope = 0;
            p.ampAttack = 0.6f;
            p.ampDecay = 1.0f;
            p.ampSustain = 0.9f;
            p.ampRelease = 1.8f;
            p.lfoRateHz = 0.7f;
            p.lfoWave = 0;
            p.lfoAmt = 0.55f;
            p.lfoDest = welle::kDestPwm;
            p.unison = 2;
            p.unisonDetuneCents = 8.0f;
            p.reverb = 0.3f;
            p.reverbTimeSec = 2.8f;
            result[9] = { "PWM Strings", p };
        }

        {
            // Fast arpeggiated glass notes.
            auto p = base;
            p.osc1Wave = welle::kWaveSine;
            p.osc1Oct = 1.0f;
            p.osc1Level = 0.85f;
            p.osc2Wave = welle::kWaveSine;
            p.osc2Semi = 12.0f;
            p.osc2Level = 0.3f;
            p.subLevel = 0.05f;
            p.cutoffHz = 5000.0f;
            p.resonanceQ = 0.7f;
            p.filterEnvAmt = 0.35f;
            p.ampAttack = 0.002f;
            p.ampDecay = 0.35f;
            p.ampSustain = 0.0f;
            p.ampRelease = 0.5f;
            p.arpOn = true;
            p.arpRateHz = 9.0f;
            p.arpRange = 2;
            p.arpMode = welle::kArpUp;
            p.chorus = 0.15f;
            p.reverb = 0.35f;
            p.reverbTimeSec = 2.6f;
            result[10] = { "Glass Arp", p };
        }

        {
            // Tight resonant sub pulse.
            auto p = base;
            p.osc1Wave = welle::kWaveSquare;
            p.osc1Oct = -1.0f;
            p.osc1Level = 0.55f;
            p.osc2Wave = welle::kWaveNoise;
            p.osc2Level = 0.08f;
            p.subLevel = 0.85f;
            p.cutoffHz = 180.0f;
            p.resonanceQ = 3.5f;
            p.drive = 0.5f;
            p.filterEnvAmt = 1.0f;
            p.filAttack = 0.002f;
            p.filDecay = 0.12f;
            p.filSustain = 0.0f;
            p.filRelease = 0.15f;
            p.ampAttack = 0.002f;
            p.ampDecay = 0.18f;
            p.ampSustain = 0.15f;
            p.ampRelease = 0.2f;
            p.volume = 0.95f;
            result[11] = { "Sub Pulse", p };
        }

        return result;
    }();
    return presets;
}

int PluginProcessor::getFactoryPresetCount() const noexcept
{
    return static_cast<int>(getFactoryPresets().size());
}

const juce::String PluginProcessor::getFactoryPresetName(int index) const
{
    const auto& presets = getFactoryPresets();
    if (index >= 0 && index < static_cast<int>(presets.size()))
        return presets[static_cast<size_t>(index)].name;
    return "Default";
}

void PluginProcessor::setFactoryPreset(int index)
{
    setCurrentProgram(index);
}

void PluginProcessor::setCurrentProgram(int index)
{
    const auto& presets = getFactoryPresets();
    const int clamped = std::clamp(index, 0, static_cast<int>(presets.size()) - 1);
    currentProgramIndex = clamped;
    applySoundParams(presets[static_cast<size_t>(clamped)].params);
}

int PluginProcessor::getNumPrograms()
{
    return getFactoryPresetCount();
}

const juce::String PluginProcessor::getProgramName(int index)
{
    return getFactoryPresetName(index);
}

// =============================================================================
// GUI keyboard queue (bounded lock-free SPSC, Keks pattern)
// =============================================================================

void PluginProcessor::queueKeyboardNoteOn(int note, float velocity) noexcept
{
    note = juce::jlimit(0, 127, note);
    velocity = finiteValue(velocity) ? juce::jlimit(0.0f, 1.0f, velocity) : 0.0f;
    const auto write = keyboardWrite.load(std::memory_order_relaxed);
    const auto next = (write + 1u) & keyboardQueueMask;
    if (next == keyboardRead.load(std::memory_order_acquire))
    {
        keyboardOverflow.store(true, std::memory_order_release);
        return;
    }
    keyboardQueue[write] = { note, velocity, true };
    keyboardWrite.store(next, std::memory_order_release);
}

void PluginProcessor::queueKeyboardNoteOff(int note) noexcept
{
    note = juce::jlimit(0, 127, note);
    const auto write = keyboardWrite.load(std::memory_order_relaxed);
    const auto next = (write + 1u) & keyboardQueueMask;
    if (next == keyboardRead.load(std::memory_order_acquire))
    {
        keyboardOverflow.store(true, std::memory_order_release);
        return;
    }
    keyboardQueue[write] = { note, 0.0f, false };
    keyboardWrite.store(next, std::memory_order_release);
}

bool PluginProcessor::popKeyboardEvent(KeyboardEvent& event) noexcept
{
    const auto read = keyboardRead.load(std::memory_order_relaxed);
    if (read == keyboardWrite.load(std::memory_order_acquire))
        return false;
    event = keyboardQueue[read];
    keyboardRead.store((read + 1u) & keyboardQueueMask, std::memory_order_release);
    return true;
}

void PluginProcessor::copyOscilloscope(std::array<float, welle::kScopeSize>& dest) const noexcept
{
    const uint32_t writePos = scopeWriteIndex.load(std::memory_order_acquire);
    for (int i = 0; i < welle::kScopeSize; ++i)
    {
        const uint32_t idx = (writePos - static_cast<uint32_t>(welle::kScopeSize) + static_cast<uint32_t>(i))
                             % static_cast<uint32_t>(welle::kScopeSize);
        dest[static_cast<size_t>(i)] = scopeRing[idx].load(std::memory_order_relaxed);
    }
}

// =============================================================================
// Preparation / reset (allocation lives here, never in processBlock)
// =============================================================================

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double sr = finiteValue(sampleRate) && sampleRate > 0.0
        ? juce::jlimit(8000.0, 384000.0, sampleRate) : 44100.0;
    const auto maxBlock = static_cast<juce::uint32>(std::max(1, samplesPerBlock));
    currentSampleRate = sr;
    dt = 1.0 / sr;
    dcCoeff = 1.0 - std::exp(-kTwoPi * 10.0 * dt);
    acCoeff = 1.0 - std::exp(-kTwoPi * 5.0 * dt);
    acCoeffOs = 1.0 - std::exp(-kTwoPi * 5.0 * dt * 0.5);
    controllerCoeff = 1.0 - std::exp(-1.0 / (0.005 * sr)); // ~5 ms controller smoothing
    voiceGainCoeff = 1.0 - std::exp(-1.0 / (0.003 * sr)); // ~3 ms voice-count gain smoothing
    if (!finiteValue(voiceGainCoeff) || voiceGainCoeff <= 0.0 || voiceGainCoeff >= 1.0)
        voiceGainCoeff = 0.01;
    loopHpCoeff = 1.0 - std::exp(-kTwoPi * 15.0 * dt); // in-loop DC blockers
    if (!finiteValue(loopHpCoeff) || loopHpCoeff <= 0.0 || loopHpCoeff >= 1.0)
        loopHpCoeff = 0.0022;

    const juce::dsp::ProcessSpec monoSpec { sr, maxBlock, 1 };
    const juce::dsp::ProcessSpec osMonoSpec { sr * 2.0, maxBlock, 1 }; // 2x voice core
    const juce::dsp::ProcessSpec stereoSpec { sr, maxBlock, 2 };

    const double maxCutoffOs = kMaxCutoffRatio * sr * 2.0;
    const auto decimatorCoeffs = makeDecimatorCoeffs();
    for (auto& v : voices)
    {
        v.stage1.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        v.stage1.prepare(osMonoSpec);
        v.stage1.setCutoffFrequency(std::clamp(static_cast<double>(readFlt(cutoff)), 16.0, maxCutoffOs));
        v.stage1.setResonance(kButterworthQ);
        v.stage2.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        v.stage2.prepare(osMonoSpec);
        v.stage2.setCutoffFrequency(std::clamp(static_cast<double>(readFlt(cutoff)), 16.0, maxCutoffOs));
        v.stage2.setResonance(kButterworthQ);
        v.decimator.coeffs = decimatorCoeffs;
        v.decimator.reset();
    }

    chorusMaxSamples = std::max(16, static_cast<int>(std::ceil(0.03 * sr)) + 4);
    chorusDelay.setMaximumDelayInSamples(chorusMaxSamples);
    chorusDelay.prepare(stereoSpec);

    // Freeverb comb lengths (samples at 44.1 kHz) expressed in ms so the
    // tuning is sample-rate independent; right channel offset by 23 samples.
    constexpr std::array<double, kNumReverbCombs> combMs {
        1116.0 / 44.1, 1188.0 / 44.1, 1277.0 / 44.1, 1356.0 / 44.1,
        1422.0 / 44.1, 1491.0 / 44.1, 1557.0 / 44.1, 1617.0 / 44.1
    };
    constexpr std::array<double, 2> allpassMs { 556.0 / 44.1, 441.0 / 44.1 };
    for (int ch = 0; ch < 2; ++ch)
    {
        const double stereoOffsetMs = ch == 0 ? 0.0 : 23.0 / 44.1;
        for (int i = 0; i < kNumReverbCombs; ++i)
        {
            const int length = std::max(8, juce::roundToInt((combMs[static_cast<size_t>(i)] + stereoOffsetMs) * 0.001 * sr));
            reverbLineLengths[static_cast<size_t>(ch)][static_cast<size_t>(i)] = length;
            reverbLines[static_cast<size_t>(ch)][static_cast<size_t>(i)].setMaximumDelayInSamples(length + 2);
            reverbLines[static_cast<size_t>(ch)][static_cast<size_t>(i)].prepare(monoSpec);
        }
        for (int i = 0; i < 2; ++i)
        {
            const int length = std::max(8, juce::roundToInt((allpassMs[static_cast<size_t>(i)] + stereoOffsetMs) * 0.001 * sr));
            reverbAllpassLengths[static_cast<size_t>(ch)][static_cast<size_t>(i)] = length;
            reverbAllpassLines[static_cast<size_t>(ch)][static_cast<size_t>(i)].setMaximumDelayInSamples(length + 2);
            reverbAllpassLines[static_cast<size_t>(ch)][static_cast<size_t>(i)].prepare(monoSpec);
        }
    }

    smCutoff.reset(sr, 0.02);
    smCutoff.setCurrentAndTargetValue(sanitizeValue(readFlt(cutoff), 20.0, 20000.0, 2800.0));
    smReso.reset(sr, 0.02);
    smReso.setCurrentAndTargetValue(sanitizeValue(readFlt(resonance), 0.5, 12.0, 0.9));
    smMaster.reset(sr, 0.02);
    smMaster.setCurrentAndTargetValue(sanitizeValue(static_cast<double>(volumeDbToGain(readFlt(volume))), 0.0, 1.25, 0.8));
    smChorus.reset(sr, 0.05);
    smChorus.setCurrentAndTargetValue(sanitizeValue(readFlt(chorus), 0.0, 1.0, 0.0));
    smReverb.reset(sr, 0.05);
    smReverb.setCurrentAndTargetValue(sanitizeValue(readFlt(reverb), 0.0, 1.0, 0.18));
    smReverbTime.reset(sr, 0.05);
    smReverbTime.setCurrentAndTargetValue(sanitizeValue(readFlt(reverbTime), 0.2, 10.0, 1.8));
    smWidth.reset(sr, 0.02);
    smWidth.setCurrentAndTargetValue(sanitizeValue(readFlt(width), 0.0, 2.0, 1.0));

    dspPrepared = true;
    pendingDspReset.store(false, std::memory_order_release);
    resetEngineState();
}

void PluginProcessor::releaseResources()
{
    pendingDspReset.store(true, std::memory_order_release);
}

void PluginProcessor::reset()
{
    // Hosts may call reset() off the audio thread; voices are only ever
    // touched by processBlock, which consumes this flag (Keks pattern).
    pendingDspReset.store(true, std::memory_order_release);
}

void PluginProcessor::resetEngineState() noexcept
{
    keyboardRead.store(keyboardWrite.load(std::memory_order_acquire), std::memory_order_release);
    keyboardOverflow.store(false, std::memory_order_release);
    for (auto& v : voices)
    {
        const auto idx = static_cast<uint32_t>(&v - &voices[0]);
        v.hardReset();
        v.noiseSeed = 0x9e3779b9u + idx * 0x45d9f3bu;
    }
    noteAge = 0;
    pitchBend = 0.0;
    modWheel = 0.0;
    pressure = 0.0;
    bendSmooth = 0.0;
    wheelSmooth = 0.0;
    pressureSmooth = 0.0;
    voiceSumGain = 1.0;
    sustainDown = false;
    lfoPhase = 0.0;
    arpHeldSize = 0;
    arpCurrentNote = -1;
    arpPhase = 0.0;
    arpStep = 0;
    arpDir = 1;
    arpEnabled = false;
    chorusDelay.reset();
    chorusPhase = 0.0;
    chorusDampL = 0.0;
    chorusDampR = 0.0;
    chorusLoopHpL = 0.0;
    chorusLoopHpR = 0.0;
    for (auto& line : reverbLines)
        for (auto& l : line)
            l.reset();
    for (auto& line : reverbAllpassLines)
        for (auto& l : line)
            l.reset();
    for (auto& damp : reverbDampState)
        damp.fill(0.0);
    for (auto& hp : reverbLoopHpState)
        hp.fill(0.0);
    dcStateL = dcStateR = 0.0;
    scopeDecim = 0;
    scopeWriteIndex.store(0, std::memory_order_relaxed);
    for (auto& s : scopeRing)
        s.store(0.0f, std::memory_order_relaxed);
    voiceMask.store(0, std::memory_order_relaxed);
    peakLBlock.store(0.0f, std::memory_order_relaxed);
    peakRBlock.store(0.0f, std::memory_order_relaxed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;

    const auto mainOut = layouts.getMainOutputChannelSet();
    return mainOut == juce::AudioChannelSet::mono()
        || mainOut == juce::AudioChannelSet::stereo();
}

// =============================================================================
// Note handling
// =============================================================================

void PluginProcessor::triggerNoteOn(int note, double velocity, const welle::SoundParams& p) noexcept
{
    note = juce::jlimit(0, 127, note);
    velocity = sanitizeVal(velocity, 0.0, 1.0, 1.0);

    Voice* chosen = nullptr;
    for (auto& v : voices)
        if (v.active && v.note == note)
            chosen = &v;

    if (chosen == nullptr)
    {
        for (auto& v : voices)
            if (!v.active)
            {
                chosen = &v;
                break;
            }
    }
    if (chosen == nullptr)
    {
        // Prefer the oldest voice already in release.
        uint64_t oldestAge = std::numeric_limits<uint64_t>::max();
        for (auto& v : voices)
            if (v.active && v.ampEnv.isRelease() && v.age < oldestAge)
            {
                oldestAge = v.age;
                chosen = &v;
            }
    }
    if (chosen == nullptr)
    {
        uint64_t oldestAge = std::numeric_limits<uint64_t>::max();
        for (auto& v : voices)
            if (v.age < oldestAge)
            {
                oldestAge = v.age;
                chosen = &v;
            }
    }
    if (chosen == nullptr)
        return;

    auto& v = *chosen;
    if (!v.active)
    {
        // Fresh voice: snap pitch (no glide from silence/stale state),
        // clear filter and coupling state so nothing stale can burst.
        v.glideSemi = static_cast<double>(note) + static_cast<double>(p.transposeSt);
        v.stage1.reset();
        v.stage2.reset();
        v.hpState = 0.0;
        v.prevOsc2 = 0.0;
        v.syncSlavePhase = -1.0;
        v.pressureTarget = 0.0;
        v.pressureSmooth = 0.0;
        v.decimator.reset();
        v.phase1 = v.phase1a = v.phase1b = v.phase2 = v.phaseSub = 0.0;
    }

    v.note = note;
    v.held = true;
    v.sustained = false;
    v.active = true;
    v.velocity = velocity;
    v.age = ++noteAge;
    v.ampEnv.noteOn();
    v.filEnv.noteOn();
}

void PluginProcessor::triggerNoteOff(int note) noexcept
{
    for (auto& v : voices)
    {
        if (!v.active || !v.held || v.note != note)
            continue;
        v.held = false;
        if (sustainDown)
        {
            v.sustained = true;
        }
        else
        {
            v.ampEnv.noteOff();
            v.filEnv.noteOff();
        }
    }
}

void PluginProcessor::allNotesOff() noexcept
{
    for (auto& v : voices)
    {
        v.held = false;
        v.sustained = false;
        v.ampEnv.noteOff();
        v.filEnv.noteOff();
    }
    arpHeldSize = 0;
    arpCurrentNote = -1;
    arpPhase = 0.0;
    arpStep = 0;
}

void PluginProcessor::arpNoteOn(int note, double velocity) noexcept
{
    note = juce::jlimit(0, 127, note);
    velocity = sanitizeVal(velocity, 0.0, 1.0, 1.0);
    for (int i = 0; i < arpHeldSize; ++i)
    {
        if (arpHeld[static_cast<size_t>(i)] == note)
        {
            arpVelocities[static_cast<size_t>(i)] = velocity;
            return;
        }
    }
    if (arpHeldSize >= maxArpHeld)
        return;
    int pos = arpHeldSize;
    while (pos > 0 && arpHeld[static_cast<size_t>(pos - 1)] > note)
    {
        arpHeld[static_cast<size_t>(pos)] = arpHeld[static_cast<size_t>(pos - 1)];
        arpVelocities[static_cast<size_t>(pos)] = arpVelocities[static_cast<size_t>(pos - 1)];
        --pos;
    }
    arpHeld[static_cast<size_t>(pos)] = note;
    arpVelocities[static_cast<size_t>(pos)] = velocity;
    ++arpHeldSize;
}

void PluginProcessor::arpNoteOff(int note) noexcept
{
    for (int i = 0; i < arpHeldSize; ++i)
    {
        if (arpHeld[static_cast<size_t>(i)] == note)
        {
            for (int j = i; j < arpHeldSize - 1; ++j)
            {
                arpHeld[static_cast<size_t>(j)] = arpHeld[static_cast<size_t>(j + 1)];
                arpVelocities[static_cast<size_t>(j)] = arpVelocities[static_cast<size_t>(j + 1)];
            }
            --arpHeldSize;
            return;
        }
    }
}

void PluginProcessor::syncArpMode(const welle::SoundParams& p) noexcept
{
    if (p.arpOn == arpEnabled)
        return;
    if (arpCurrentNote >= 0)
        triggerNoteOff(arpCurrentNote);
    // Release every voice on a mode switch so a note started in one mode can
    // never stick when its note-off arrives in the other mode (J8X pattern).
    for (auto& v : voices)
    {
        v.held = false;
        v.sustained = false;
        v.ampEnv.noteOff();
        v.filEnv.noteOff();
    }
    arpCurrentNote = -1;
    arpHeldSize = 0;
    arpPhase = 0.0;
    arpStep = 0;
    arpDir = 1;
    arpEnabled = p.arpOn;
}

void PluginProcessor::runArpeggiator(const welle::SoundParams& p) noexcept
{
    if (!p.arpOn || arpHeldSize <= 0)
    {
        if (arpCurrentNote >= 0)
        {
            triggerNoteOff(arpCurrentNote);
            arpCurrentNote = -1;
        }
        return;
    }

    const int range = std::clamp(p.arpRange, 1, 4);
    const int total = arpHeldSize * range;
    auto selectStep = [this, p, total](int& outNote, double& outVelocity)
    {
        int idx = 0;
        if (p.arpMode == welle::kArpRandom)
        {
            idx = static_cast<int>(xorshift32(arpSeed) % static_cast<uint32_t>(std::max(1, total)));
        }
        else if (p.arpMode == welle::kArpDown)
        {
            const int m = ((arpStep % total) + total) % total;
            idx = total - 1 - m;
        }
        else if (p.arpMode == welle::kArpUpDown)
        {
            if (total > 1)
            {
                const int period = 2 * total - 2;
                const int m = ((arpStep % period) + period) % period;
                idx = m < total ? m : period - m;
            }
        }
        else
        {
            idx = ((arpStep % total) + total) % total;
        }
        const int baseIdx = idx % arpHeldSize;
        int note = arpHeld[static_cast<size_t>(baseIdx)] + 12 * (idx / arpHeldSize);
        while (note > 127)
            note -= 12;
        outNote = std::clamp(note, 0, 127);
        outVelocity = arpVelocities[static_cast<size_t>(baseIdx)];
    };

    if (arpCurrentNote < 0)
    {
        int note = -1;
        double velocity = 1.0;
        selectStep(note, velocity);
        triggerNoteOn(note, velocity, p);
        arpCurrentNote = note;
    }

    arpPhase += static_cast<double>(p.arpRateHz) * dt;
    if (!finiteValue(arpPhase))
        arpPhase = 0.0;
    while (arpPhase >= 1.0)
    {
        arpPhase -= 1.0;
        ++arpStep;
        int note = -1;
        double velocity = 1.0;
        selectStep(note, velocity);
        if (note != arpCurrentNote)
        {
            if (arpCurrentNote >= 0)
                triggerNoteOff(arpCurrentNote);
            triggerNoteOn(note, velocity, p);
            arpCurrentNote = note;
        }
    }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& msg, const welle::SoundParams& p) noexcept
{
    if (msg.isNoteOn())
    {
        if (p.arpOn)
            arpNoteOn(msg.getNoteNumber(), static_cast<double>(msg.getFloatVelocity()));
        else
            triggerNoteOn(msg.getNoteNumber(), static_cast<double>(msg.getFloatVelocity()), p);
    }
    else if (msg.isNoteOff())
    {
        if (p.arpOn)
            arpNoteOff(msg.getNoteNumber());
        else
            triggerNoteOff(msg.getNoteNumber());
    }
    else if (msg.isPitchWheel())
    {
        pitchBend = std::clamp((static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0, -1.0, 1.0);
    }
    else if (msg.isAftertouch())
    {
        const int note = msg.getNoteNumber();
        const double value = std::clamp(static_cast<double>(msg.getAfterTouchValue()) / 127.0, 0.0, 1.0);
        for (auto& v : voices)
            if (v.active && v.note == note)
                v.pressureTarget = value;
    }
    else if (msg.isChannelPressure())
    {
        pressure = std::clamp(static_cast<double>(msg.getChannelPressureValue()) / 127.0, 0.0, 1.0);
    }
    else if (msg.isController())
    {
        const int cc = msg.getControllerNumber();
        const double val = static_cast<double>(msg.getControllerValue()) / 127.0;
        if (cc == 1)
        {
            modWheel = std::clamp(val, 0.0, 1.0);
        }
        else if (cc == 64)
        {
            sustainDown = val >= 0.5;
            if (!sustainDown)
            {
                for (auto& v : voices)
                {
                    if (v.active && v.sustained)
                    {
                        v.sustained = false;
                        v.ampEnv.noteOff();
                        v.filEnv.noteOff();
                    }
                }
            }
        }
        else if (cc == 123)
        {
            allNotesOff();
        }
    }
}

// =============================================================================
// Voice rendering
// =============================================================================

void PluginProcessor::renderVoice(Voice& v, const welle::SoundParams& p, const VoiceMod& mod,
                                  double cutoffSm, double resoSm, double& outL, double& outR) noexcept
{
    // Per-voice pressure smoothing (host rate), zipper suppression.
    const double coeff = (controllerCoeff > 0.0 && finiteValue(controllerCoeff)) ? controllerCoeff : 1.0;
    v.pressureSmooth += (v.pressureTarget - v.pressureSmooth) * coeff;
    if (!finiteValue(v.pressureSmooth))
        v.pressureSmooth = 0.0;

    const double pressureAmt = std::max(pressureSmooth, v.pressureSmooth)
                             * sanitizeVal(p.aftertouchAmt, 0.0, 1.0, 0.5);
    double lfoDepth = mod.lfoDepth;
    double wheelDepth = mod.wheelDepth;
    if (p.modDest == welle::kModDestNone)
        lfoDepth = std::clamp(lfoDepth + pressureAmt, 0.0, 1.5);
    else
        wheelDepth = std::clamp(wheelDepth + pressureAmt, 0.0, 1.5);
    const double lfoOut = mod.lfoOut;

    // Waveform switch handling: crossfade over 64 host samples (128 substeps).
    if (p.osc1Wave != v.osc1Wave)
    {
        v.osc1PrevWave = v.osc1Wave;
        v.osc1Wave = p.osc1Wave;
        v.osc1Blend = 0.0;
    }
    if (p.osc2Wave != v.osc2Wave)
    {
        v.osc2PrevWave = v.osc2Wave;
        v.osc2Wave = p.osc2Wave;
        v.osc2Blend = 0.0;
    }
    const double blend1 = v.osc1Blend;
    const double blend2 = v.osc2Blend;

    // Pan and tremolo are host-rate (they multiply the decimated output).
    // Keyboard spread: full pan at +-2 octaves from centre (note 60 stays
    // centred at any spread setting, by definition).
    double pan = std::clamp((static_cast<double>(v.note) - 60.0) / 24.0, -1.0, 1.0)
               * static_cast<double>(p.spread);
    if (p.lfoDest == welle::kLfoDestPan)
        pan += lfoOut * lfoDepth * 0.5;
    if (p.modDest == welle::kModDestPan)
        pan += (wheelDepth - 0.5) * 0.7;
    pan = std::clamp(finiteValue(pan) ? pan : 0.0, -1.0, 1.0);
    const double panAngle = (pan + 1.0) * 0.25 * kPi; // constant-power law
    const double panL = std::cos(panAngle);
    const double panR = std::sin(panAngle);

    // Tremolo depth: at amount 100% the gain dips to 0.4 (-8 dB) at the
    // LFO trough; the clamp below is the safety bound at depth > 1.
    double tremoloGain = 1.0;
    if (p.lfoDest == welle::kLfoDestTremolo)
        tremoloGain *= 1.0 - 0.6 * lfoDepth * (0.5 - 0.5 * lfoOut);
    if (p.modDest == welle::kModDestTremolo)
        tremoloGain *= 1.0 - 0.65 * std::clamp(wheelDepth, 0.0, 1.0);
    tremoloGain = finiteValue(tremoloGain) ? std::clamp(tremoloGain, 0.0, 1.0) : 1.0;

    const double velGain = std::clamp(1.0 - static_cast<double>(p.velSens) * (1.0 - v.velocity), 0.0, 1.0);

    const double glideSec = sanitizeVal(p.glideSec, 0.0, 1.5, 0.0);
    const double osRate = currentSampleRate * 2.0;
    const double subDt = dt * 0.5;
    const double glideCoeff = glideSec < 0.001
        ? 1.0 : (1.0 - std::exp(-1.0 / (glideSec * osRate)));
    const double targetSemi = static_cast<double>(v.note) + static_cast<double>(p.transposeSt);
    const double tuneSemi = static_cast<double>(p.tuneCents) / 100.0;
    double pitchModSemi = (p.lfoDest == welle::kLfoDestPitch ? lfoOut * lfoDepth * 2.0 : 0.0)
                        + (p.modDest == welle::kModDestPitch ? wheelDepth * 2.0 : 0.0);
    pitchModSemi = finiteValue(pitchModSemi) ? std::clamp(pitchModSemi, -6.0, 6.0) : 0.0;

    double hostOut = 0.0;
    for (int sub = 0; sub < 2; ++sub)
    {
        // Glide smoothing in the log domain at the oversampled rate.
        if (glideCoeff >= 1.0)
            v.glideSemi = targetSemi;
        else
            v.glideSemi += (targetSemi - v.glideSemi) * glideCoeff;
        if (!finiteValue(v.glideSemi))
            v.glideSemi = targetSemi;

        const double semi1 = v.glideSemi + static_cast<double>(p.osc1Oct) * 12.0
                           + static_cast<double>(p.osc1Detune) / 100.0 + tuneSemi + mod.bendSemi + pitchModSemi;
        const double semi2 = v.glideSemi + static_cast<double>(p.osc2Semi)
                           + static_cast<double>(p.osc2Fine) / 100.0 + tuneSemi + mod.bendSemi + pitchModSemi;
        const double semiSub = v.glideSemi - 12.0 + tuneSemi + mod.bendSemi + pitchModSemi;

        const double freq1Base = clampHz(midiToHz(semi1), osRate);
        const double freq2 = clampHz(midiToHz(semi2), osRate);
        const double freqSub = clampHz(midiToHz(semiSub), osRate);
        const double step2 = freq2 * subDt;
        const double stepSub = freqSub * subDt;

        // Apply a hard-sync reset owed from the previous substep's master
        // wrap (fractional timing, below). OSC 2 is the slave: it resets
        // when OSC 1 wraps, at the position OSC 1 actually reached.
        if (v.syncSlavePhase >= 0.0)
        {
            if (p.osc2Sync)
                v.phase2 = v.syncSlavePhase;
            v.syncSlavePhase = -1.0;
        }
        // Cross-mod: true exponential FM of OSC 1 by the previous OSC 2
        // sample -- +-2 octaves at 100% (frequency factor 0.25..4.0).
        const double fmFactor = std::exp2(static_cast<double>(p.crossMod)
                                          * std::clamp(v.prevOsc2, -1.0, 1.0) * 2.0);
        const double freq1 = clampHz(freq1Base * fmFactor, osRate);
        const double step1 = freq1 * subDt;
        const double phase1Before = v.phase1;

        // Envelopes at substep rate (filter env first: PW and cutoff follow).
        const double filEnvOut = v.filEnv.process(subDt, p.filAttack, p.filDecay, p.filSustain, p.filRelease);
        const double ampEnvOut = v.ampEnv.process(subDt, p.ampAttack, p.ampDecay, p.ampSustain, p.ampRelease);
        if (v.ampEnv.isIdle())
        {
            v.active = false;
            v.held = false;
            v.sustained = false;
            return;
        }

        double pwMod = filEnvOut * static_cast<double>(p.pwEnvAmt) * 0.35;
        if (p.lfoDest == welle::kDestPwm)
            pwMod += lfoOut * lfoDepth * 0.35;
        if (p.modDest == welle::kModDestPwm)
            pwMod += (wheelDepth - 0.5) * 0.45;
        pwMod = finiteValue(pwMod) ? pwMod : 0.0;
        const double pw1 = std::clamp(static_cast<double>(p.osc1Pw) + pwMod, 0.05, 0.95);
        const double pw2 = std::clamp(static_cast<double>(p.osc2Pw) + pwMod, 0.05, 0.95);

        auto evalOsc1 = [&](double phase, double step)
        {
            const double cur = evalOsc(v.osc1Wave, phase, step, pw1, v.noiseSeed);
            if (blend1 >= 1.0)
                return cur;
            const double prev = evalOsc(v.osc1PrevWave, phase, step, pw1, v.noiseSeed);
            return sanitizeOsc(prev * (1.0 - blend1) + cur * blend1);
        };
        auto evalOsc2 = [&](double phase, double step)
        {
            const double cur = evalOsc(v.osc2Wave, phase, step, pw2, v.noiseSeed);
            if (blend2 >= 1.0)
                return cur;
            const double prev = evalOsc(v.osc2PrevWave, phase, step, pw2, v.noiseSeed);
            return sanitizeOsc(prev * (1.0 - blend2) + cur * blend2);
        };

        const double osc2Out = evalOsc2(v.phase2, step2);
        v.prevOsc2 = osc2Out;

        const double osc1Main = evalOsc1(v.phase1, step1);
        double osc1Stack = osc1Main;
        if (p.unison > 1)
        {
            const double det = static_cast<double>(p.unisonDetuneCents);
            const double freqDown = clampHz(freq1 * std::exp2(-det / 1200.0), osRate);
            const double freqUp = clampHz(freq1 * std::exp2(det / 1200.0), osRate);
            const double down = evalOsc1(v.phase1a, freqDown * subDt);
            double sum = osc1Main + down;
            double count = 2.0;
            if (p.unison > 2)
            {
                sum += evalOsc1(v.phase1b, freqUp * subDt);
                count = 3.0;
            }
            osc1Stack = sum / std::sqrt(count);
            v.phase1a = wrap01(v.phase1a + freqDown * subDt);
            if (p.unison > 2)
                v.phase1b = wrap01(v.phase1b + freqUp * subDt);
        }
        osc1Stack = sanitizeOsc(osc1Stack);

        const double subOut = evalOsc(welle::kWaveSine, v.phaseSub, stepSub, 0.5, v.noiseSeed);
        const double noiseOut = nextNoise(v.noiseSeed);

        v.phase1 = wrap01(phase1Before + step1);
        v.phase2 = wrap01(v.phase2 + step2);
        v.phaseSub = wrap01(v.phaseSub + stepSub);

        // Hard-sync detection on the pitch OSC 1 actually advanced by
        // (including cross-mod FM). The wrap falls frac through this
        // substep, so the slave phase owed at the next substep is the
        // distance it travels in the remainder: step2 * (1 - frac).
        // A noise master has no periodic wrap to sync to.
        v.syncSlavePhase = -1.0;
        if (p.osc2Sync && v.osc1Wave != welle::kWaveNoise && step1 > 0.0
            && phase1Before + step1 >= 1.0)
        {
            const double frac = (phase1Before + step1 - 1.0) / step1;
            v.syncSlavePhase = step2 * (1.0 - std::clamp(frac, 0.0, 1.0));
        }
        if (v.osc1Blend < 1.0)
            v.osc1Blend = std::min(1.0, v.osc1Blend + 1.0 / 128.0);
        if (v.osc2Blend < 1.0)
            v.osc2Blend = std::min(1.0, v.osc2Blend + 1.0 / 128.0);

        // Mixer sum: unity summing, sub sine trimmed up (kSubTrim) so it
        // balances the saw stack at equal knob settings. Bound by
        // construction: |osc1|<=1.5 and |osc2|<=1.5 (sanitizeOsc),
        // |sub|<=1.5 (sine peak 1 x trim 1.5), |noise|<1, levels <=1,
        // so |mix| <= 5.5 with no clamp needed. Only the finite check
        // remains, as defence against corrupted oscillator state (the
        // sanitised sources above keep mix finite in normal operation).
        double mix = osc1Stack * p.osc1Level + osc2Out * p.osc2Level
                   + subOut * p.subLevel * kSubTrim + noiseOut * p.noiseLevel;
        mix = finiteValue(mix) ? mix : 0.0;

        // 5 Hz AC coupling at the oversampled rate, before the saturator.
        v.hpState = finiteValue(v.hpState) ? std::clamp(v.hpState, -8.0, 8.0) : 0.0;
        const double hpOut = mix - v.hpState;
        v.hpState += acCoeffOs * (mix - v.hpState);

        // Drive saturator (explicit sound control): pregain into tanh,
        // referenced so a full-scale (1.0) mixer peak maps to 1.0 at every
        // setting while small-signal gain rises with drive (shape s =
        // 5*drive, gain s/tanh(s), up to +14 dB at 100%). By concavity of
        // tanh on [0,inf): for |x|<1 the output magnitude exceeds |x|
        // (gain > 1), at |x|=1 the output is exactly 1, and for |x|>1
        // the gain is below 1 (smooth compression above the reference;
        // output bounded by 1/tanh(s)). So drive adds harmonics and RMS
        // at normal levels -- unlike the old tanh(g*x)/g law, whose
        // ceiling fell as 1/(1+3d) and stole level. 0% is exactly linear
        // by branch (parameter-rules: a neutral point must be exact).
        // The +-3 clamp is a hard bound at the filter input: it engages
        // only for drive < ~7% with a stacked-maximum mixer signal
        // (|hpOut| > ~3, bound 5.5 by construction); for larger drive
        // the 1/tanh(s) ceiling sits below 3. It is part of this law's
        // stated contract, not a normal-patch limiter.
        const double driveAmt = std::clamp(finiteValue(p.drive) ? static_cast<double>(p.drive) : 0.0, 0.0, 1.0);
        double driven = 0.0;
        if (driveAmt <= 0.0)
        {
            // Exactly linear: no clamp here (hpOut is a difference of the
            // bounded mixer sum and the sanitised HP state, finite by
            // construction). A clamp at this neutral point would make
            // "0 % = clean" false for large signals and discontinuous
            // against tiny drive values.
            driven = finiteValue(hpOut) ? hpOut : 0.0;
        }
        else
        {
            const double shape = 5.0 * driveAmt;
            driven = std::tanh(shape * hpOut) / std::tanh(shape);
            driven = finiteValue(driven) ? std::clamp(driven, -3.0, 3.0) : 0.0;
        }

        // Two serial TPT lowpasses (24 dB/oct; first stage alone is 12 dB/oct).
        // Cutoff is clamped strictly below the oversampled Nyquist after
        // key-track + filter-env + LFO/wheel modulation. Stage 2 always runs
        // so slope switching cannot resurrect stale state.
        double octaves = filEnvOut * static_cast<double>(p.filterEnvAmt) * 7.0;
        if (p.lfoDest == welle::kLfoDestFilter)
            octaves += lfoOut * lfoDepth * 3.5;
        if (p.modDest == welle::kModDestFilter)
            octaves += wheelDepth * 3.0;
        const double keyMul = std::exp2((static_cast<double>(v.note) - 60.0) / 12.0
                                        * static_cast<double>(p.keyTrack));
        const double maxCutoffOs = kMaxCutoffRatio * osRate;
        double voiceCutoff = cutoffSm * keyMul * std::exp2(octaves);
        voiceCutoff = finiteValue(voiceCutoff)
            ? std::clamp(voiceCutoff, 16.0, maxCutoffOs)
            : std::clamp(cutoffSm, 16.0, maxCutoffOs);

        v.stage1.setCutoffFrequency(voiceCutoff);
        v.stage1.setResonance(std::clamp(resoSm, 0.5, 12.0));
        v.stage2.setCutoffFrequency(voiceCutoff);

        // Static resonance compensation (depends only on the Q knob, no
        // detector): a 2-pole lowpass peaks at ~Q x passband at cutoff, so
        // above Q = kResonancePeakGain the stage-1 input is scaled by
        // peakGain/Q, capping the resonant peak at +6 dB over passband.
        // The compensation is exactly 1.0 at the default Q 0.9
        // (min(1, 2/Q_sm)) and engages only above Q = 2; passband level
        // falls at extreme Q by the same factor (ladder-like).
        const double resoComp = std::min(1.0, kResonancePeakGain
                                         / std::clamp(resoSm, 0.5, 12.0));
        const double stage1Out = v.stage1.processSample(0, driven * resoComp);
        const double stage2Out = v.stage2.processSample(0, stage1Out);
        double y = (p.filterSlope == 0) ? stage1Out : stage2Out;
        if (!finiteValue(stage1Out) || !finiteValue(stage2Out)
            || std::abs(stage1Out) > 16.0 || std::abs(stage2Out) > 16.0)
        {
            // State-reset guard: a poisoned stage is cleared, not propagated.
            // In the else path y is already within +-16 (both stages were
            // checked), so no rim clamp is needed here.
            v.stage1.reset();
            v.stage2.reset();
            y = 0.0;
        }

        const double voiceMono = y * ampEnvOut * velGain * tremoloGain * kVoiceGain;
        // Stated hard bound at the decimator input: voiceMono inherits
        // the +-16 bound on y from the state-reset guard above
        // (x kVoiceGain 0.55 = 8.8), so this engages only at the
        // extreme of that bound -- reachable at 0%
        // drive with a stacked patch (driven = hpOut, up to ~13 by
        // construction), not in ordinary patches.
        const double monoGuarded = finiteValue(voiceMono) ? std::clamp(voiceMono, -8.0, 8.0) : 0.0;
        const double decimated = v.decimator.push(monoGuarded);
        if (sub == 1)
            hostOut = decimated;
    }

    if (!finiteValue(hostOut) || std::abs(hostOut) > 4.0)
    {
        v.stage1.reset();
        v.stage2.reset();
        v.decimator.reset();
        hostOut = 0.0;
    }

    outL += hostOut * panL;
    outR += hostOut * panR;
}

// =============================================================================
// Master chain: DC blockers, chorus and comb reverb (saturated loops)
// =============================================================================

void PluginProcessor::renderSample(const welle::SoundParams& p, double& outL, double& outR) noexcept
{
    // Smoothed parameters advance exactly once per sample.
    const double cutoffSm = smCutoff.getNextValue();
    const double resoSm = smReso.getNextValue();
    const double masterSm = smMaster.getNextValue();
    const double chorusSm = smChorus.getNextValue();
    const double reverbSm = smReverb.getNextValue();
    const double reverbTimeSm = smReverbTime.getNextValue();
    const double widthSm = smWidth.getNextValue();

    // Smoothed controllers: 7-bit wheel steps and bend steps never zipper.
    const double ctrlCoeff = (controllerCoeff > 0.0 && finiteValue(controllerCoeff)) ? controllerCoeff : 1.0;
    bendSmooth += (pitchBend - bendSmooth) * ctrlCoeff;
    wheelSmooth += (modWheel - wheelSmooth) * ctrlCoeff;
    pressureSmooth += (pressure - pressureSmooth) * ctrlCoeff;
    if (!finiteValue(bendSmooth)) bendSmooth = 0.0;
    if (!finiteValue(wheelSmooth)) wheelSmooth = 0.0;
    if (!finiteValue(pressureSmooth)) pressureSmooth = 0.0;

    lfoPhase = wrap01(lfoPhase + static_cast<double>(p.lfoRateHz) * dt);
    const double lfoOut = evalLfo(p.lfoWave, lfoPhase);

    runArpeggiator(p);

    VoiceMod mod;
    mod.lfoOut = lfoOut;
    mod.bendSemi = std::clamp(bendSmooth * static_cast<double>(p.bendRangeSt), -24.0, 24.0);
    const double wheelToLfo = p.modDest == welle::kModDestNone
        ? wheelSmooth * static_cast<double>(p.modAmt) : 0.0;
    double lfoDepth = static_cast<double>(p.lfoAmt) + wheelToLfo;
    mod.lfoDepth = finiteValue(lfoDepth) ? std::clamp(lfoDepth, 0.0, 1.5) : 0.0;
    mod.wheelDepth = p.modDest == welle::kModDestNone
        ? 0.0
        : std::clamp(wheelSmooth * static_cast<double>(p.modAmt), 0.0, 1.5);

    // Voice-sum power normalisation: sqrt(2/count) for count > 2 (1.0 for
    // one or two voices, 0.5 at eight). This is the polyphony headroom law
    // that lets a single voice sit near -10 dBFS peak while an 8-voice
    // chord stays clear of the safety guard without any level detector.
    int activeCount = 0;
    for (auto& v : voices)
        if (v.active)
            ++activeCount;
    const double sumGainTarget = std::sqrt(2.0 / static_cast<double>(std::max(2, activeCount)));
    const double gainCoeff = (voiceGainCoeff > 0.0 && finiteValue(voiceGainCoeff)) ? voiceGainCoeff : 1.0;
    voiceSumGain += (sumGainTarget - voiceSumGain) * gainCoeff;
    if (!finiteValue(voiceSumGain))
        voiceSumGain = sumGainTarget;
    voiceSumGain = std::clamp(voiceSumGain, 0.25, 1.0);

    double sumL = 0.0;
    double sumR = 0.0;
    for (auto& v : voices)
    {
        if (v.active)
            renderVoice(v, p, mod, cutoffSm, resoSm, sumL, sumR);
    }
    sumL *= voiceSumGain;
    sumR *= voiceSumGain;

    // 10 Hz DC blockers, states clamped (DSP_RULES feedback-loop order:
    // blocker before the saturating feedback writes below).
    dcStateL = finiteValue(dcStateL) ? std::clamp(dcStateL, -8.0, 8.0) : 0.0;
    dcStateR = finiteValue(dcStateR) ? std::clamp(dcStateR, -8.0, 8.0) : 0.0;
    const double dryL = sumL - dcStateL;
    const double dryR = sumR - dcStateR;
    dcStateL += dcCoeff * (sumL - dcStateL);
    dcStateR += dcCoeff * (sumR - dcStateR);

    // Stereo modulated chorus (1.9% base delay +-0.4% at 0.23 Hz, R offset 90%).
    chorusPhase = wrap01(chorusPhase + 0.23 * dt);
    const double modL = 0.019 + 0.004 * std::sin(kTwoPi * chorusPhase);
    const double modR = 0.019 + 0.004 * std::sin(kTwoPi * wrap01(chorusPhase + 0.25));
    const double maxDelay = static_cast<double>(std::max(4, chorusMaxSamples - 2));
    const double delayL = std::clamp(modL * currentSampleRate, 1.0, maxDelay);
    const double delayR = std::clamp(modR * currentSampleRate, 1.0, maxDelay);
    double tapL = chorusDelay.popSample(0, delayL, true);
    double tapR = chorusDelay.popSample(1, delayR, true);
    // Buffer writes are |in|<=8 plus the +-0.5 feedback clip, and the
    // interpolation is convex, so |tap|<=8.5 by construction; only the
    // finite (poison) check remains -- no asymmetric wet-only limiter.
    tapL = finiteValue(tapL) ? tapL : 0.0;
    tapR = finiteValue(tapR) ? tapR : 0.0;
    // Effects inputs hard-bounded at +-8: engages only when the dry sum
    // itself exceeds +-8 (measured default-patch output peaks are far
    // below: single note 0.29, 8-voice chord 1.59). The dry path into
    // the mix below is bounded separately at the fx sum clamp.
    const double inL = finiteValue(dryL) ? std::clamp(dryL, -8.0, 8.0) : 0.0;
    const double inR = finiteValue(dryR) ? std::clamp(dryR, -8.0, 8.0) : 0.0;
    // Canonical loop order (DSP_RULES rules 1-3): HP the circulating tap,
    // one-pole damp it, soft-clip the feedback product only, sum with the
    // (unprocessed) input and write. The dry input is never passed through
    // a saturator. Effective loop gain <= 0.35 * |softClip'| * |damp| *
    // |interp| <= 0.35 < 1 at every setting (the chorus mix knob is
    // outside the loop).
    // HP states are one-poles toward the tap (|tap|<=8.5 by
    // construction), so |state|<=8.5; finite check only.
    chorusLoopHpL = finiteValue(chorusLoopHpL) ? chorusLoopHpL : 0.0;
    chorusLoopHpR = finiteValue(chorusLoopHpR) ? chorusLoopHpR : 0.0;
    double tapHpL = tapL - chorusLoopHpL;
    double tapHpR = tapR - chorusLoopHpR;
    chorusLoopHpL += loopHpCoeff * (tapL - chorusLoopHpL);
    chorusLoopHpR += loopHpCoeff * (tapR - chorusLoopHpR);
    // |tapHp| <= |tap| + |hpState| <= 17 by construction, and the
    // damping one-poles stay within that bound; finite checks only.
    tapHpL = finiteValue(tapHpL) ? tapHpL : 0.0;
    tapHpR = finiteValue(tapHpR) ? tapHpR : 0.0;
    chorusDampL += 0.35 * (tapHpL - chorusDampL);
    chorusDampR += 0.35 * (tapHpR - chorusDampR);
    if (!finiteValue(chorusDampL)) chorusDampL = tapHpL;
    if (!finiteValue(chorusDampR)) chorusDampR = tapHpR;
    chorusDelay.pushSample(0, inL + softClipProduct(kChorusFeedback * chorusDampL));
    chorusDelay.pushSample(1, inR + softClipProduct(kChorusFeedback * chorusDampR));

    // Stereo eight-comb reverb (Freeverb topology) with two series
    // allpass diffusers per channel. Canonical loop order per comb
    // (DSP_RULES rules 1-3): read -> in-loop HP DC blocker -> one-pole
    // damping -> soft-clip the feedback product (fb * damped) -> sum with
    // the scaled input -> write. Loop gain per comb is at most
    // fb * |softClip'| * |damp| * |HP| <= 0.985 < 1 for every RT60, delay
    // length and sample rate, and DC loop gain is zero (the HP runs
    // inside): that proves every comb decays -- it says nothing about
    // level. The level bound comes from staging: the effects input is
    // clamped to +-8 and scaled by kReverbInputGain (0.25) plus a
    // +-0.5 clipped feedback term, so every comb write is within +-2.5
    // and the 8-comb mean within +-2.5; each allpass has |H| = 1, so
    // sustained wet is within +-2.5 before the <= 2.0 wet send. The
    // state checks below are finite (poison) checks only, except the
    // final allpass output bound: its adversarial transient bound
    // (delay-periodic alignment, 22.5) exceeds the +-16 clamp, while
    // sustained content stays within +-2.5. Measured default-patch
    // output peaks: single note 0.29, 8-voice chord 1.59; the +-8
    // fx-sum clamp and the +-2.0 final guard engage only in contrived
    // all-gains-maximum patches.
    constexpr double dampingAlpha = 0.3;
    constexpr double allpassGain = 0.5;
    const double rt60 = std::clamp(finiteValue(reverbTimeSm) ? reverbTimeSm : 1.8, 0.1, 10.0);
    double revWetL = 0.0;
    double revWetR = 0.0;
    for (int ch = 0; ch < 2; ++ch)
    {
        const double input = ch == 0 ? inL : inR;
        double reverbSum = 0.0;
        for (int i = 0; i < kNumReverbCombs; ++i)
        {
            const int length = reverbLineLengths[static_cast<size_t>(ch)][static_cast<size_t>(i)];
            if (length <= 0)
                continue;
            auto& line = reverbLines[static_cast<size_t>(ch)][static_cast<size_t>(i)];
            double delayed = line.popSample(0, static_cast<double>(length), true);
            // Past writes are within +-2.5 (see header comment); the
            // one-pole HP/damp states stay within |delayedHp| <= 5.
            delayed = finiteValue(delayed) ? delayed : 0.0;
            reverbSum += delayed;

            double& hpState = reverbLoopHpState[static_cast<size_t>(ch)][static_cast<size_t>(i)];
            hpState = finiteValue(hpState) ? hpState : 0.0;
            double delayedHp = delayed - hpState;
            hpState += loopHpCoeff * (delayed - hpState);
            delayedHp = finiteValue(delayedHp) ? delayedHp : 0.0;

            double& damp = reverbDampState[static_cast<size_t>(ch)][static_cast<size_t>(i)];
            damp += dampingAlpha * (delayedHp - damp);
            if (!finiteValue(damp))
                damp = delayedHp;

            const double fb = std::clamp(std::pow(0.001, (static_cast<double>(length) * dt) / rt60), 0.0, 0.985);
            const double write = input * kReverbInputGain + softClipProduct(fb * damp);
            line.pushSample(0, finiteValue(write) ? write : 0.0);
        }

        double wet = reverbSum * (1.0 / static_cast<double>(kNumReverbCombs));

        // Schroeder allpasses in series (Freeverb form): buf = x + g*delayed,
        // y = delayed - x. The delay-loop gain is g = 0.5 < 1 for every
        // frequency and |H| = 1. Stored samples obey |buf| <= |x|/(1-g):
        // stage 1 input within +-2.5 (buf <= 5), stage 2 input is stage
        // 1's output (<= 7.5 adversarial, ~2.5 sustained), so all buf
        // values stay below +-16 by construction -- finite checks only
        // there. The output clamp below is the one reachable bound:
        // stage 2's adversarial output bound is 22.5, so +-16 engages
        // only under delay-periodic adversarial alignment.
        for (int ap = 0; ap < 2; ++ap)
        {
            const int apLength = reverbAllpassLengths[static_cast<size_t>(ch)][static_cast<size_t>(ap)];
            if (apLength <= 0)
                continue;
            auto& apLine = reverbAllpassLines[static_cast<size_t>(ch)][static_cast<size_t>(ap)];
            double apDelayed = apLine.popSample(0, static_cast<double>(apLength), true);
            apDelayed = finiteValue(apDelayed) ? apDelayed : 0.0;
            const double buf = wet + allpassGain * apDelayed;
            apLine.pushSample(0, finiteValue(buf) ? buf : 0.0);
            wet = apDelayed - wet;
            wet = finiteValue(wet) ? std::clamp(wet, -16.0, 16.0) : 0.0;
        }

        if (ch == 0)
            revWetL = wet;
        else
            revWetR = wet;
    }

    // Chorus balance law ([DESIGN], parallel): dry always passes at
    // unity; the knob scales the modulated delay tap from 0 (dry only,
    // exact) to kChorusWetGain = 0.8 at 100%. The tap is the delayed
    // input plus the loop's bounded feedback term, so for sustained
    // material its level tracks the input level (it is not a copy of
    // the instantaneous dry sample). For decorrelated content the wet
    // sum's RMS is sqrt(1 + 0.8^2) = 1.28x dry at 100% -- chorus adds
    // level, as parallel chorus does; no dry level is removed at any
    // setting. Reverb is a wet-level send over the same sum. The +-8
    // clamp on the sum is a stated hard bound before width/master: it
    // engages only with a near-maximal dry sum plus chorus and reverb
    // at maximum (measured default-patch peaks: single note 0.29,
    // 8-voice chord 1.59 at the output).
    const double chorusWet = kChorusWetGain
                           * std::clamp(finiteValue(chorusSm) ? chorusSm : 0.0, 0.0, 1.0);
    const double reverbWet = kReverbWetGain
                           * std::clamp(finiteValue(reverbSm) ? reverbSm : 0.0, 0.0, 1.0);
    double fxL = dryL + chorusWet * tapL + reverbWet * revWetL;
    double fxR = dryR + chorusWet * tapR + reverbWet * revWetR;
    fxL = finiteValue(fxL) ? std::clamp(fxL, -8.0, 8.0) : 0.0;
    fxR = finiteValue(fxR) ? std::clamp(fxR, -8.0, 8.0) : 0.0;

    // Stereo width (mid/side scaling) before the master gain.
    const double widthScale = finiteValue(widthSm) ? std::clamp(widthSm, 0.0, 2.0) : 1.0;
    const double mid = 0.5 * (fxL + fxR);
    const double side = 0.5 * (fxL - fxR);
    fxL = finiteValue(mid + widthScale * side) ? std::clamp(mid + widthScale * side, -8.0, 8.0) : 0.0;
    fxR = finiteValue(mid - widthScale * side) ? std::clamp(mid - widthScale * side, -8.0, 8.0) : 0.0;

    outL = fxL * masterSm;
    outR = fxR * masterSm;

    // Decimated oscilloscope ring update (every 4 samples).
    if ((scopeDecim++ & 3u) == 0u)
    {
        const uint32_t idx = scopeWriteIndex.load(std::memory_order_relaxed);
        scopeRing[idx % welle::kScopeSize].store(static_cast<float>((outL + outR) * 0.5), std::memory_order_relaxed);
        scopeWriteIndex.store(idx + 1u, std::memory_order_release);
    }
}

// =============================================================================
// Block processing
// =============================================================================

template <typename T>
void PluginProcessor::processBlockInternal(juce::AudioBuffer<T>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const auto* outBus = getBus(false, 0);
    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    if (outBus == nullptr || !outBus->isEnabled() || numChannels <= 0 || numSamples <= 0 || !dspPrepared)
    {
        buffer.clear();
        midiMessages.clear();
        return;
    }

    if (pendingDspReset.exchange(false, std::memory_order_acq_rel))
        resetEngineState();

    for (int ch = 0; ch < numChannels; ++ch)
        buffer.clear(ch, 0, numSamples);

    const welle::SoundParams params = readSoundParams();

    smCutoff.setTargetValue(params.cutoffHz);
    smReso.setTargetValue(params.resonanceQ);
    smMaster.setTargetValue(params.volume);
    smChorus.setTargetValue(params.chorus);
    smReverb.setTargetValue(params.reverb);
    smReverbTime.setTargetValue(params.reverbTimeSec);
    smWidth.setTargetValue(params.width);

    // GUI keyboard notes arrive through the lock-free queue, never through
    // MidiKeyboardState (which takes a lock in processNextMidiBuffer).
    if (keyboardOverflow.exchange(false, std::memory_order_acq_rel))
        allNotesOff();

    KeyboardEvent keyboardEvent;
    while (popKeyboardEvent(keyboardEvent))
    {
        if (keyboardEvent.isNoteOn)
            triggerNoteOn(keyboardEvent.note, static_cast<double>(keyboardEvent.velocity), params);
        else
            triggerNoteOff(keyboardEvent.note);
    }

    syncArpMode(params);

    auto* outL = buffer.getWritePointer(0);
    auto* outR = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;
    double blockPeakL = 0.0;
    double blockPeakR = 0.0;

    auto midiIt = midiMessages.cbegin();
    const auto midiEnd = midiMessages.cend();

    for (int n = 0; n < numSamples; ++n)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= n)
        {
            handleMidi((*midiIt).getMessage(), params);
            ++midiIt;
        }

        double sL = 0.0;
        double sR = 0.0;
        renderSample(params, sL, sR);
        if (finiteValue(sL)) blockPeakL = std::max(blockPeakL, std::abs(sL));
        if (finiteValue(sR)) blockPeakR = std::max(blockPeakR, std::abs(sR));

        if (outR != nullptr)
        {
            outL[n] = applyOutputGuard<T>(ditherOut<T>(sL, fpdL));
            outR[n] = applyOutputGuard<T>(ditherOut<T>(sR, fpdR));
        }
        else
        {
            outL[n] = applyOutputGuard<T>(ditherOut<T>(0.5 * (sL + sR), fpdL));
        }
    }

    // Events stamped at or beyond the block end still update note state.
    while (midiIt != midiEnd)
    {
        handleMidi((*midiIt).getMessage(), params);
        ++midiIt;
    }

    for (auto& v : voices)
    {
        v.stage1.snapToZero();
        v.stage2.snapToZero();
    }

    peakLBlock.store(static_cast<float>(std::clamp(blockPeakL, 0.0, 2.0)), std::memory_order_relaxed);
    peakRBlock.store(static_cast<float>(std::clamp(blockPeakR, 0.0, 2.0)), std::memory_order_relaxed);

    uint32_t mask = 0;
    for (int i = 0; i < maxVoices; ++i)
        if (voices[static_cast<size_t>(i)].active)
            mask |= (1u << static_cast<uint32_t>(i));
    voiceMask.store(mask, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processBlockInternal(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    processBlockInternal(buffer, midiMessages);
}

// =============================================================================
// State (XML root tag "welle" — frozen once shipped)
// =============================================================================

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("welle");
    xml.setAttribute("state_version", 2); // v2: volume parameter is dB-domain (v1: linear gain)
    xml.setAttribute("program", currentProgramIndex);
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
    if (!xml || !xml->hasTagName("welle"))
        return;
    // State without state_version is v1: its "volume" normalised value
    // addressed the old linear-gain range (0..1.25, skew 0.5, i.e.
    // gain = 1.25 * norm^2). Migrate that one parameter to the dB domain
    // so old sessions load at the same gain; everything else is unchanged.
    const bool legacyVolume = !xml->hasAttribute("state_version");
    for (auto* p : getParameters())
    {
        auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (!pid || !xml->hasAttribute(pid->paramID))
            continue;
        const double val = xml->getDoubleAttribute(pid->paramID);
        if (!finiteValue(val))
            continue;
        const double norm = juce::jlimit(0.0, 1.0, val);
        if (legacyVolume && pid->paramID == "volume")
        {
            if (auto* volPtr = fltParams[static_cast<size_t>(volume)])
            {
                const float oldGain = static_cast<float>(1.25 * norm * norm);
                volPtr->setValueNotifyingHost(
                    volPtr->convertTo0to1(volumeGainToDb(oldGain)));
            }
            continue;
        }
        p->setValueNotifyingHost(static_cast<float>(norm));
    }
    if (xml->hasAttribute("program"))
    {
        const double prog = xml->getDoubleAttribute("program");
        if (finiteValue(prog))
            currentProgramIndex = juce::jlimit(0, getFactoryPresetCount() - 1, juce::roundToInt(prog));
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new WelleEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
