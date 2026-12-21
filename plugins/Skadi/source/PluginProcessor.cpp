#include "PluginProcessor.h"
#include "SkadiEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kButterworthQ = 0.7071067811865476;
constexpr double kMaxDelaySeconds = 2.5;
constexpr double kChorusMaxSeconds = 0.06;
constexpr int kFilterUpdateInterval = 32;

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

// AGENTS.md section 7 state sanitisation: magnitude guard for DSP state
// (filter inputs, delay taps pushed back into feedback loops). The negated
// range test also rejects NaN (both comparisons are false) and +/-Inf, and
// does not rely on std::isnan/std::isinf, which /fp:fast can optimise away.
double sanitizeState(double x) noexcept
{
    return (x >= -100.0 && x <= 100.0) ? x : 0.0;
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

// Sub-audio LFO shapes (rates are <= 20 Hz, so naive shapes are fine, and
// the explicit phase is also published to the editor as lock-free telemetry).
double lfoShape(int wave, double phase) noexcept
{
    switch (wave)
    {
        case 1: // triangle: -1 .. +1
            return 2.0 * std::abs(2.0 * (phase - std::floor(phase + 0.5))) - 1.0;
        case 2: // saw
            return 2.0 * phase - 1.0;
        case 3: // square
            return phase < 0.5 ? 1.0 : -1.0;
        default: // sine
            return std::sin(kTwoPi * phase);
    }
}

// Host-tempo sync: snap a free-running rate to one of eight beat divisions.
double syncedHz(double hz, bool sync, double tempo) noexcept
{
    if (!sync)
        return hz;
    static constexpr double divisions[8] { 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0 };
    const double lo = std::log(0.02), hi = std::log(20.0);
    const double norm = std::clamp((std::log(std::max(0.02, hz)) - lo) / (hi - lo), 0.0, 1.0);
    const int i = std::clamp(static_cast<int>(std::lround(norm * 7.0)), 0, 7);
    return (tempo / 60.0) / divisions[i];
}

// Explicit master soft clip (visible control, not a hidden limiter).
double softClipShape(double x) noexcept
{
    constexpr double knee = 0.7;
    const double a = std::abs(x);
    if (a <= knee)
        return x;
    return std::copysign(knee + (1.0 - knee) * std::tanh((a - knee) / (1.0 - knee)), x);
}
} // namespace

// ===========================================================================
// Envelopes: juce::ADSR per voice (ampA / ampB / filter env). Sample rate is
// pushed in prepareToPlay(); parameters are refreshed per block in render().
// ===========================================================================

// ===========================================================================
// Schroeder plate (4 damped combs + 2 allpasses, soft-clipped feedback)
// ===========================================================================
void PluginProcessor::Schroeder::prepare(double sr, double maxSeconds, double chanScale)
{
    sampleRate = sr;
    channelScale = chanScale;
    const int maxS = static_cast<int>(std::ceil(maxSeconds * sr)) + 16;
    const juce::dsp::ProcessSpec spec { sr, 64, 1 };
    for (auto& d : combs) { d.setMaximumDelayInSamples(maxS); d.prepare(spec); }
    for (auto& d : allpass) { d.setMaximumDelayInSamples(static_cast<int>(0.02 * sr) + 8); d.prepare(spec); }
    reset();
}

void PluginProcessor::Schroeder::reset() noexcept
{
    for (auto& d : combs) d.reset();
    for (auto& d : allpass) d.reset();
    lp.fill(0.0);
}

void PluginProcessor::Schroeder::setParams(double size01, double decaySeconds, double damp01) noexcept
{
    static constexpr double base[4] { 0.0297, 0.0371, 0.0411, 0.0437 };
    const double scale = (0.55 + 1.1 * std::clamp(size01, 0.0, 1.0)) * channelScale;
    const double decay = std::max(0.05, decaySeconds);
    for (size_t i = 0; i < static_cast<size_t>(numComb); ++i)
    {
        combDelaySec[i] = base[i] * scale;
        combGain[i] = std::exp(-6.9078 * combDelaySec[i] / decay);
    }
    dampCoef = 1.0 - 0.92 * std::clamp(damp01, 0.0, 1.0);
}

double PluginProcessor::Schroeder::process(double x) noexcept
{
    double acc = 0.0;
    for (size_t i = 0; i < static_cast<size_t>(numComb); ++i)
    {
        // Sanitise the delay tap before it re-enters the loop (section 7):
        // a poisoned tap must never circulate forever.
        double d = sanitizeState(combs[i].popSample(0, combDelaySec[i] * sampleRate));
        if (d == 0.0 && !finiteValue(lp[i]))
            lp[i] = 0.0;
        lp[i] = sanitizeState(lp[i] + (d - lp[i]) * dampCoef);
        // Soft clipper inside the feedback loop (blow-up protection).
        const double fb = std::tanh(lp[i]) * combGain[i];
        combs[i].pushSample(0, sanitizeState(x * 0.25 + fb));
        acc += d;
    }
    acc *= 0.25;
    for (size_t i = 0; i < static_cast<size_t>(numAp); ++i)
    {
        const double d = allpass[i].popSample(0, apDelaySec[i] * sampleRate);
        const double y = d - apGain * acc;
        allpass[i].pushSample(0, acc + apGain * y);
        acc = y;
    }
    return acc;
}

// ===========================================================================
// Parameters
// ===========================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;
    using Attr = juce::AudioParameterFloatAttributes;

    auto pctFmt = [](float v, int) { return juce::String(static_cast<int>(std::lround(v))) + "%"; };
    auto stFmt  = [](float v, int) { return juce::String(v, 1) + " st"; };
    auto ctFmt  = [](float v, int) { return juce::String(static_cast<int>(std::lround(v))) + " ct"; };
    auto msFmt  = [](float v, int)
    {
        return v < 1000.0f ? juce::String(v, v < 10.0f ? 1 : 0) + " ms"
                           : juce::String(v / 1000.0f, 2) + " s";
    };
    auto secFmt = [](float v, int) { return juce::String(v, 2) + " s"; };
    auto hzFmt  = [](float v, int)
    {
        return v >= 1000.0f ? juce::String(v / 1000.0f, 2) + " kHz" : juce::String(v, 1) + " Hz";
    };
    auto rateFmt = [](float v, int) { return juce::String(v, 2) + " Hz"; };
    auto dBFmt  = [](float v, int) { return juce::String(v, 1) + " dB"; };
    auto panFmt = [](float v, int)
    {
        const int pan = static_cast<int>(std::lround(v));
        if (pan == 0) return juce::String("C");
        return pan < 0 ? juce::String(-pan) + "L" : juce::String(pan) + "R";
    };
    auto intFmt = [](float v, int) { return juce::String(static_cast<int>(std::lround(v))); };

    auto addF = [this](Group& g, Param i, const char* id, const char* name,
                       juce::NormalisableRange<float> range, float def, const Attr& attrs)
    {
        auto par = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { id, 1 }, name, range, def, attrs);
        p[i] = par.get(); flt[i] = par.get();
        g.addChild(std::move(par));
    };
    auto addC = [this](Group& g, Param i, const char* id, const char* name,
                       juce::StringArray choices, int def)
    {
        auto par = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { id, 1 }, name, choices, def);
        p[i] = par.get(); chc[i] = par.get();
        g.addChild(std::move(par));
    };
    auto addB = [this](Group& g, Param i, const char* id, const char* name, bool def)
    {
        auto par = std::make_unique<juce::AudioParameterBool>(juce::ParameterID { id, 1 }, name, def);
        p[i] = par.get(); bol[i] = par.get();
        g.addChild(std::move(par));
    };

    auto range = [](float lo, float hi, float interval = 1.0f, float centre = -1.0f)
    {
        juce::NormalisableRange<float> r(lo, hi, interval);
        if (centre > 0.0f) r.setSkewForCentre(centre);
        return r;
    };

    // ---- Voice ----
    {
        auto g = std::make_unique<Group>("voice", "Voice", "|");
        addF(*g, polyphony, "polyphony", "Polyphony", { 1.0f, 16.0f, 1.0f }, 8.0f, Attr().withLabel("").withStringFromValueFunction(intFmt));
        addF(*g, velocity, "velocity", "Velocity", { 0.0f, 100.0f, 1.0f }, 100.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, portamento, "portamento", "Portamento", range(0.0f, 500.0f, 1.0f, 60.0f), 0.0f, Attr().withLabel("ms").withStringFromValueFunction(msFmt));
        addC(*g, voices, "voices", "Voices", { "Poly", "Mono" }, 0);
        addF(*g, atk, "atk", "Vel Atk", { 0.0f, 100.0f, 1.0f }, 60.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, gshift, "gshift", "Shift", { -24.0f, 24.0f, 1.0f }, 0.0f, Attr().withLabel("st").withStringFromValueFunction(stFmt));
        addF(*g, gmod, "gmod", "Mod", { 0.0f, 100.0f, 1.0f }, 100.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, keytrack, "keytrack", "Keytrack", { 0.0f, 100.0f, 1.0f }, 50.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, ktshift, "ktshift", "KT Shift", { -12.0f, 12.0f, 1.0f }, 0.0f, Attr().withLabel("st").withStringFromValueFunction(stFmt));
        addF(*g, spread, "spread", "Spread", { 0.0f, 100.0f, 1.0f }, 40.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addParameterGroup(std::move(g));
    }

    // ---- MOD A ----
    {
        auto g = std::make_unique<Group>("modA", "MOD A", "|");
        addC(*g, ma_wave, "ma_wave", "Wave", { "Sine", "Triangle", "Saw", "Square" }, 0);
        addB(*g, ma_sync, "ma_sync", "Sync", false);
        addB(*g, ma_env, "ma_env", "Env", false);
        addB(*g, ma_lfo, "ma_lfo", "LFO", true);
        addF(*g, ma_rate, "ma_rate", "Rate", range(0.02f, 20.0f, 0.01f, 1.0f), 5.0f, Attr().withLabel("Hz").withStringFromValueFunction(rateFmt));
        addF(*g, ma_pitch, "ma_pitch", "Pitch", { 0.0f, 100.0f, 1.0f }, 0.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, ma_index, "ma_index", "Index", { 0.0f, 100.0f, 1.0f }, 0.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, ma_shift, "ma_shift", "Shift", { 0.0f, 100.0f, 1.0f }, 0.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addParameterGroup(std::move(g));
    }

    // ---- MOD C ----
    {
        auto g = std::make_unique<Group>("modC", "MOD C", "|");
        addC(*g, mc_wave, "mc_wave", "Wave", { "Sine", "Triangle", "Saw", "Square" }, 0);
        addB(*g, mc_sync, "mc_sync", "Sync", false);
        addB(*g, mc_env, "mc_env", "Env", false);
        addB(*g, mc_lfo, "mc_lfo", "LFO", true);
        addF(*g, mc_rate, "mc_rate", "Rate", range(0.02f, 20.0f, 0.01f, 0.5f), 0.5f, Attr().withLabel("Hz").withStringFromValueFunction(rateFmt));
        addF(*g, mc_motion, "mc_motion", "Motion", { 0.0f, 100.0f, 1.0f }, 45.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, mc_vol, "mc_vol", "Vol", { 0.0f, 100.0f, 1.0f }, 0.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, mc_filter, "mc_filter", "Filter", range(20.0f, 20000.0f, 1.0f, 1000.0f), 1500.0f, Attr().withLabel("Hz").withStringFromValueFunction(hzFmt));
        addF(*g, mc_moda, "mc_moda", "Mod A", { 0.0f, 100.0f, 1.0f }, 0.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addParameterGroup(std::move(g));
    }

    // ---- OSC A / OSC B ----
    auto addOsc = [&](const char* gid, const char* gname, bool isB)
    {
        auto g = std::make_unique<Group>(gid, gname, "|");
        const Param w   = isB ? ob_wave   : oa_wave;
        const Param wtb = isB ? ob_wt     : oa_wt;
        const Param mot = isB ? ob_motion : oa_motion;
        const Param sw  = isB ? ob_sweep  : oa_sweep;
        const Param ix  = isB ? ob_index  : oa_index;
        const Param ixm = isB ? ob_indexmod : oa_indexmod;
        const Param sh  = isB ? ob_shift  : oa_shift;
        const Param oc  = isB ? ob_octave : oa_octave;
        const Param fi  = isB ? ob_fine   : oa_fine;
        const Param a   = isB ? ob_atk    : oa_atk;
        const Param d   = isB ? ob_dec    : oa_dec;
        const Param s   = isB ? ob_sus    : oa_sus;
        const Param r   = isB ? ob_rel    : oa_rel;
        const Param v   = isB ? ob_vol    : oa_vol;
        const char* pfx = isB ? "ob_" : "oa_";

        auto id = [&](const char* tail) { return std::string(pfx) + tail; };
        auto attr = [](const char* unit, auto fmt) { return Attr().withLabel(unit).withStringFromValueFunction(fmt); };

        addC(*g, w, id("wave").c_str(), "Wave", { "Saw", "Pulse", "Wavetable" }, isB ? 2 : 0);
        addC(*g, wtb, id("wt").c_str(), "WT Bank", { "Saw", "Square", "Pulse", "Triangle", "Formant", "Harmonic" }, 0);
        addF(*g, mot, id("motion").c_str(), "Motion", { 0.0f, 100.0f, 1.0f }, isB ? 20.0f : 25.0f, attr("%", pctFmt));
        addF(*g, sw, id("sweep").c_str(), "Sweeper", { 0.0f, 100.0f, 1.0f }, isB ? 40.0f : 50.0f, attr("%", pctFmt));
        addF(*g, ix, id("index").c_str(), "Index", { 0.0f, 100.0f, 1.0f }, 15.0f, attr("%", pctFmt));
        addF(*g, ixm, id("indexmod").c_str(), "Index", { 0.0f, 100.0f, 1.0f }, 100.0f, attr("%", pctFmt));
        addF(*g, sh, id("shift").c_str(), "Shift", { -12.0f, 12.0f, 1.0f }, 0.0f, attr("st", stFmt));
        addF(*g, oc, id("octave").c_str(), "Octave", { -2.0f, 2.0f, 1.0f }, 0.0f, attr("", intFmt));
        addF(*g, fi, id("fine").c_str(), "Cent", { -100.0f, 100.0f, 1.0f }, isB ? 7.0f : 0.0f, attr("ct", ctFmt));
        addF(*g, a, id("atk").c_str(), "Attack", range(0.1f, 5000.0f, 0.1f, 10.0f), isB ? 8.0f : 5.0f, attr("ms", msFmt));
        addF(*g, d, id("dec").c_str(), "Decay", range(1.0f, 5000.0f, 1.0f, 300.0f), isB ? 300.0f : 250.0f, attr("ms", msFmt));
        addF(*g, s, id("sus").c_str(), "Sustain", { 0.0f, 100.0f, 1.0f }, isB ? 70.0f : 75.0f, attr("%", pctFmt));
        addF(*g, r, id("rel").c_str(), "Release", range(1.0f, 8000.0f, 1.0f, 300.0f), isB ? 350.0f : 300.0f, attr("ms", msFmt));
        addF(*g, v, id("vol").c_str(), "Vol", { 0.0f, 100.0f, 1.0f }, isB ? 75.0f : 80.0f, attr("%", pctFmt));
        addParameterGroup(std::move(g));
    };
    addOsc("oscA", "OSC A", false);
    addOsc("oscB", "OSC B", true);

    // ---- Filter envelope ----
    {
        auto g = std::make_unique<Group>("fenv", "Filter Env", "|");
        addF(*g, fe_atk, "fe_atk", "Attack", range(0.1f, 5000.0f, 0.1f, 10.0f), 15.0f, Attr().withLabel("ms").withStringFromValueFunction(msFmt));
        addF(*g, fe_dec, "fe_dec", "Decay", range(1.0f, 5000.0f, 1.0f, 300.0f), 350.0f, Attr().withLabel("ms").withStringFromValueFunction(msFmt));
        addF(*g, fe_sus, "fe_sus", "Sustain", { 0.0f, 100.0f, 1.0f }, 40.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, fe_rel, "fe_rel", "Release", range(1.0f, 8000.0f, 1.0f, 300.0f), 400.0f, Attr().withLabel("ms").withStringFromValueFunction(msFmt));
        addB(*g, fe_inv, "fe_inv", "Inv", false);
        addF(*g, fe_amt, "fe_amt", "Amt", { 0.0f, 100.0f, 1.0f }, 55.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addParameterGroup(std::move(g));
    }

    // ---- Shaper ----
    {
        auto g = std::make_unique<Group>("shaper", "Shaper", "|");
        addB(*g, sh_env, "sh_env", "Env", false);
        addB(*g, sh_kbd, "sh_kbd", "Kbd", false);
        addF(*g, sh_amt, "sh_amt", "Amt", { 0.0f, 100.0f, 1.0f }, 50.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, sh_drive, "sh_drive", "Drive", { 0.0f, 100.0f, 1.0f }, 35.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, sh_mix, "sh_mix", "Mix", { 0.0f, 100.0f, 1.0f }, 100.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addC(*g, sh_curve, "sh_curve", "Curve", { "Sine", "Saturate", "Clip", "Wrap", "Noise" }, 0);
        addF(*g, sh_tone, "sh_tone", "Tone", { 0.0f, 100.0f, 1.0f }, 50.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, semi, "semi", "Semi", { -24.0f, 24.0f, 1.0f }, 0.0f, Attr().withLabel("st").withStringFromValueFunction(stFmt));
        addParameterGroup(std::move(g));
    }

    // ---- Effects slot ----
    {
        auto g = std::make_unique<Group>("fx", "Effects", "|");
        addC(*g, fx_mode, "fx_mode", "Mode", { "Chorus", "Delay", "Reverb" }, 0);
        addF(*g, fx_mix, "fx_mix", "Mix", { 0.0f, 100.0f, 1.0f }, 40.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, fx_time, "fx_time", "Time", range(1.0f, 2000.0f, 1.0f, 300.0f), 300.0f, Attr().withLabel("ms").withStringFromValueFunction(msFmt));
        addF(*g, fx_feedback, "fx_feedback", "Feedback", { 0.0f, 90.0f, 1.0f }, 30.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, fx_pan, "fx_pan", "Pan", { -100.0f, 100.0f, 1.0f }, 0.0f, Attr().withLabel("").withStringFromValueFunction(panFmt));
        addF(*g, fx_width, "fx_width", "Width", { 0.0f, 200.0f, 1.0f }, 100.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addParameterGroup(std::move(g));
    }

    // ---- Master ----
    {
        auto g = std::make_unique<Group>("master", "Master", "|");
        addB(*g, m_drive, "m_drive", "Drive", true);
        addF(*g, m_driveamt, "m_driveamt", "Drive Amt", { 0.0f, 100.0f, 1.0f }, 30.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, m_volume, "m_volume", "Volume", range(-60.0f, 6.0f, 0.1f, 0.0f), 0.0f, Attr().withLabel("dB").withStringFromValueFunction(dBFmt));
        addB(*g, m_mute, "m_mute", "Mute", false);
        addB(*g, m_softclip, "m_softclip", "Soft Clip", false);
        addB(*g, m_bypass, "m_bypass", "Bypass", false);
        addParameterGroup(std::move(g));
    }

    // ---- Reverb ----
    {
        auto g = std::make_unique<Group>("reverb", "Reverb", "|");
        addF(*g, rv_size, "rv_size", "Size", { 0.0f, 100.0f, 1.0f }, 55.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addF(*g, rv_decay, "rv_decay", "Decay", range(0.1f, 20.0f, 0.1f, 2.0f), 2.5f, Attr().withLabel("s").withStringFromValueFunction(secFmt));
        addF(*g, rv_damp, "rv_damp", "Damp", { 0.0f, 100.0f, 1.0f }, 40.0f, Attr().withLabel("%").withStringFromValueFunction(pctFmt));
        addParameterGroup(std::move(g));
    }

    // ---- Built-in wavetable banks (generated once, off the audio thread) ----
    // Six morphing sets of 16 frames; bank 0 (Saw) reproduces the original
    // PR127 bank exactly (peak-normalising cancels its old norm division).
    // Frames morph by harmonic count (Saw/Square/Pulse/Triangle), by pulse
    // width (Pulse), by formant shift (Formant), or by emphasised harmonic
    // (Harmonic). Every frame is peak-normalised to 0.95.
    for (int bank = 0; bank < wtBankCount; ++bank)
    {
        for (int fr = 0; fr < wtFrames; ++fr)
        {
            const int harmonics = 1 + fr * 4; // 1 .. 61
            const double frame01 = static_cast<double>(fr) / static_cast<double>(wtFrames - 1);
            double peak = 1.0e-9;
            for (int s = 0; s < wtSize; ++s)
            {
                const double ph = static_cast<double>(s) / static_cast<double>(wtSize);
                double acc = 0.0;
                for (int k = 1; k <= 61; ++k)
                {
                    double amp = 0.0;
                    bool useCos = false;
                    switch (bank)
                    {
                        case 1: // Square: odd harmonics
                            if (k <= harmonics && (k % 2) == 1) amp = 1.0 / k;
                            break;
                        case 2: // Pulse: Fourier series, width 50% -> 20%
                        {
                            if (k <= harmonics)
                            {
                                const double pw = 0.5 - 0.3 * frame01;
                                amp = (2.0 / (k * kPi)) * std::sin(k * kPi * pw);
                                useCos = true;
                            }
                            break;
                        }
                        case 3: // Triangle: odd harmonics, alternating 1/k^2
                            if (k <= harmonics && (k % 2) == 1)
                            {
                                const int oddIdx = (k - 1) / 2;
                                amp = ((oddIdx % 2) == 0 ? 1.0 : -1.0) / (static_cast<double>(k) * k);
                            }
                            break;
                        case 4: // Formant: saw harmonics through shifting formants
                        {
                            const double shift = 1.0 + 0.4 * frame01;
                            const double c1 = 4.0 * shift, c2 = 11.0 * shift, c3 = 19.0 * shift;
                            auto gauss = [](double x) { return std::exp(-x * x); };
                            const double env = 0.3 + gauss((k - c1) / 2.0)
                                                     + 0.7 * gauss((k - c2) / 3.5)
                                                     + 0.5 * gauss((k - c3) / 5.0);
                            amp = env / k;
                            break;
                        }
                        case 5: // Harmonic: sine emphasising harmonic fr+1
                        {
                            const double d = static_cast<double>(k - (fr + 1));
                            amp = std::exp(-0.5 * d * d);
                            break;
                        }
                        default: // Saw (bank 0): all harmonics, as before
                            if (k <= harmonics) amp = 1.0 / k;
                            break;
                    }
                    if (amp != 0.0)
                        acc += amp * (useCos ? std::cos(kTwoPi * k * ph) : std::sin(kTwoPi * k * ph));
                }
                peak = std::max(peak, std::abs(acc));
                wavetableBanks[static_cast<size_t>(bank)][static_cast<size_t>(fr * wtSize + s)] = static_cast<float>(acc);
            }
            const float gain = static_cast<float>(0.95 / peak);
            for (int s = 0; s < wtSize; ++s)
                wavetableBanks[static_cast<size_t>(bank)][static_cast<size_t>(fr * wtSize + s)] *= gain;
        }
    }

    // Shaper curve via juce::dsp::WaveShaper. The function reads the
    // per-sample mirrors (shapeDrive/shapeCurve/shapeDrive01), which
    // render() updates before each processSample() call. Set once here,
    // off the audio thread; processSample() itself never allocates.
    shaper.functionToUse = [this](double x) { return shapeSample(x); };

    jassert(p[paramCount - 1] != nullptr);
}

// ===========================================================================
// Lifecycle
// ===========================================================================
void PluginProcessor::prepareToPlay(double sr, int samplesPerBlock)
{
    sampleRate = sr;
    dt = 1.0 / sr;
    juce::ignoreUnused(samplesPerBlock);

    const juce::dsp::ProcessSpec spec { sr, static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)), 1 };
    for (auto& filt : filters)
    {
        filt.prepare(spec);
        filt.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        filt.setResonance(kButterworthQ);
        filt.reset();
    }

    const int chorusMax = static_cast<int>(kChorusMaxSeconds * sr) + 8;
    fxChorusL.setMaximumDelayInSamples(chorusMax);
    fxChorusR.setMaximumDelayInSamples(chorusMax);
    const juce::dsp::ProcessSpec stereoSpec { sr, static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)), 1 };
    fxChorusL.prepare(stereoSpec);
    fxChorusR.prepare(stereoSpec);

    const int delayMax = static_cast<int>(kMaxDelaySeconds * sr) + 8;
    fxDelayL.setMaximumDelayInSamples(delayMax);
    fxDelayR.setMaximumDelayInSamples(delayMax);
    fxDelayL.prepare(stereoSpec);
    fxDelayR.prepare(stereoSpec);

    fxReverbL.prepare(sr, 0.12, 1.0);
    fxReverbR.prepare(sr, 0.12, 1.013);
    mainReverbL.prepare(sr, 0.12, 1.0);
    mainReverbR.prepare(sr, 0.12, 1.013);

    // Shaper tone tilt filters + envelopes (sample rate first, then params).
    for (auto* filt : { &toneFilterL, &toneFilterR })
    {
        filt->prepare(spec);
        filt->setType(juce::dsp::StateVariableTPTFilterType::lowpass);
        filt->setResonance(kButterworthQ);
        filt->reset();
    }
    shaper.prepare(spec);

    for (auto& v : voiceList)
    {
        v.ampA.setSampleRate(sr);
        v.ampB.setSampleRate(sr);
        v.fenv.setSampleRate(sr);
        v.ampA.setParameters({ static_cast<float>(f(oa_atk) * 0.001),
                               static_cast<float>(f(oa_dec) * 0.001),
                               static_cast<float>(f(oa_sus) * 0.01),
                               static_cast<float>(f(oa_rel) * 0.001) });
        v.ampB.setParameters({ static_cast<float>(f(ob_atk) * 0.001),
                               static_cast<float>(f(ob_dec) * 0.001),
                               static_cast<float>(f(ob_sus) * 0.01),
                               static_cast<float>(f(ob_rel) * 0.001) });
        v.fenv.setParameters({ static_cast<float>(f(fe_atk) * 0.001),
                               static_cast<float>(f(fe_dec) * 0.001),
                               static_cast<float>(f(fe_sus) * 0.01),
                               static_cast<float>(f(fe_rel) * 0.001) });
    }

    smoothVolume.reset(sr, 0.02);
    smoothDrive.reset(sr, 0.02);
    smoothVolume.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(f(m_volume)));
    smoothDrive.setCurrentAndTargetValue(1.0 + std::pow(f(m_driveamt) * 0.01, 2.0) * 4.0);

    reset();
    prepared.store(true, std::memory_order_relaxed);
}

void PluginProcessor::releaseResources()
{
    prepared.store(false, std::memory_order_relaxed);
    reset();
}

void PluginProcessor::reset()
{
    for (auto& v : voiceList)
        v.hardReset();
    for (auto& filt : filters)
        filt.reset();
    toneFilterL.reset();
    toneFilterR.reset();
    // Delay-line history must not survive a reset / sample-rate change:
    // stale (or poisoned) taps would otherwise ring into the next take.
    fxChorusL.reset();
    fxChorusR.reset();
    fxDelayL.reset();
    fxDelayR.reset();
    fxReverbL.reset();
    fxReverbR.reset();
    mainReverbL.reset();
    mainReverbR.reset();
    smoothVolume.reset(sampleRate, 0.02);
    smoothDrive.reset(sampleRate, 0.02);
    modA.reset();
    modC.reset();
    noteAge = 0;
    sustainDown = false;
    monoStackSize = 0;
    lastMonoNote = -1;
    pitchBendSemis = 0.0;
    midiModWheel = 0.0;
    envFollower = 0.0;
    shaperSeed = 0x2B992DDFu;
    shaperLevel.store(0.0f, std::memory_order_relaxed);
    activeVoices.store(0, std::memory_order_relaxed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

// ===========================================================================
// MIDI / voice management
// ===========================================================================
void PluginProcessor::handleMidi(const juce::MidiMessage& msg) noexcept
{
    if (msg.isNoteOn())
        noteOn(msg.getNoteNumber(), msg.getFloatVelocity());
    else if (msg.isNoteOff())
        noteOff(msg.getNoteNumber());
    else if (msg.isSustainPedalOn())
    {
        sustainDown = true;
    }
    else if (msg.isSustainPedalOff())
    {
        sustainDown = false;
        for (auto& v : voiceList)
            if (v.sustained)
            {
                v.sustained = false;
                if (!v.held)
                    v.ampA.noteOff(), v.ampB.noteOff(), v.fenv.noteOff();
            }
    }
    else if (msg.isController())
    {
        if (msg.getControllerNumber() == 1)
            midiModWheel = msg.getControllerValue() / 127.0;
        else if (msg.getControllerNumber() == 64)
        {
            const bool down = msg.getControllerValue() >= 64;
            if (down && !sustainDown)
                sustainDown = true;
            else if (!down && sustainDown)
            {
                sustainDown = false;
                for (auto& v : voiceList)
                    if (v.sustained)
                    {
                        v.sustained = false;
                        if (!v.held)
                            v.ampA.noteOff(), v.ampB.noteOff(), v.fenv.noteOff();
                    }
            }
        }
        else if (msg.getControllerNumber() == 120 || msg.getControllerNumber() == 123)
            allNotesOff();
    }
    else if (msg.isPitchWheel())
    {
        pitchBendSemis = 2.0 * (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0;
    }
}

void PluginProcessor::noteOn(int note, float velocity01) noexcept
{
    const bool mono = c(voices) == 1;
    const int limit = juce::jlimit(1, maxVoices, static_cast<int>(std::lround(f(polyphony))));
    const double vel01 = juce::jlimit(0.0, 1.0, static_cast<double>(velocity01));
    const double baseFreq = 440.0 * std::exp2((static_cast<double>(note) - 69.0) / 12.0);
    const double atkScale = 1.0 - 0.9 * (f(atk) / 100.0) * vel01;

    if (mono)
    {
        auto& v = voiceList[0];
        if (monoStackSize < static_cast<int>(monoStack.size()))
            monoStack[static_cast<size_t>(monoStackSize++)] = note;
        lastMonoNote = note;

        const bool legato = v.active && v.held;
        v.active = true;
        v.held = true;
        v.sustained = false;
        v.note = note;
        v.velocity = vel01;
        v.atkScale = atkScale;
        v.targetFreq = baseFreq;
        if (!legato)
        {
            v.age = ++noteAge;
            v.freq = baseFreq;
            v.phaseA = v.phaseB = 0.0;
            v.sweepA = v.sweepB = 0.0;
            v.ampA.noteOn();
            v.ampB.noteOn();
            v.fenv.noteOn();
            if (b(ma_env)) modA.reset();
            if (b(mc_env)) modC.reset();
        }
        return;
    }

    int activeCount = 0;
    for (const auto& v : voiceList)
        if (v.active) ++activeCount;

    Voice* slot = nullptr;
    if (activeCount < limit)
        for (auto& v : voiceList)
            if (!v.active) { slot = &v; break; }

    if (slot == nullptr)
    {
        // Steal the oldest active voice.
        uint64_t oldest = UINT64_MAX;
        for (auto& v : voiceList)
            if (v.active && v.age < oldest) { oldest = v.age; slot = &v; }
    }
    if (slot == nullptr)
        return;

    slot->hardReset();
    slot->active = true;
    slot->held = true;
    slot->sustained = false;
    slot->note = note;
    slot->age = ++noteAge;
    slot->velocity = vel01;
    slot->atkScale = atkScale;
    slot->freq = slot->targetFreq = baseFreq;
    slot->smCutoff = juce::jlimit(20.0, sampleRate * 0.45, static_cast<double>(f(mc_filter)));
    slot->ampA.noteOn();
    slot->ampB.noteOn();
    slot->fenv.noteOn();
    if (b(ma_env)) modA.reset();
    if (b(mc_env)) modC.reset();
}

void PluginProcessor::noteOff(int note) noexcept
{
    if (c(voices) == 1)
    {
        for (int i = monoStackSize - 1; i >= 0; --i)
            if (monoStack[static_cast<size_t>(i)] == note)
            {
                for (int k = i; k < monoStackSize - 1; ++k)
                    monoStack[static_cast<size_t>(k)] = monoStack[static_cast<size_t>(k + 1)];
                --monoStackSize;
                break;
            }

        auto& v = voiceList[0];
        v.held = false;
        if (monoStackSize > 0)
        {
            // Legato back to the previous held note without retriggering.
            const int prev = monoStack[static_cast<size_t>(monoStackSize - 1)];
            v.note = prev;
            v.targetFreq = 440.0 * std::exp2((static_cast<double>(prev) - 69.0) / 12.0);
            v.held = true;
        }
        else if (!v.sustained)
        {
            v.ampA.noteOff();
            v.ampB.noteOff();
            v.fenv.noteOff();
        }
        return;
    }

    for (auto& v : voiceList)
        if (v.active && v.note == note && v.held)
        {
            v.held = false;
            if (sustainDown)
            {
                v.sustained = true;
            }
            else
            {
                v.ampA.noteOff();
                v.ampB.noteOff();
                v.fenv.noteOff();
            }
        }
}

void PluginProcessor::allNotesOff() noexcept
{
    sustainDown = false;
    monoStackSize = 0;
    for (auto& v : voiceList)
    {
        v.held = false;
        v.sustained = false;
        if (v.active)
        {
            v.ampA.noteOff();
            v.ampB.noteOff();
            v.fenv.noteOff();
        }
    }
}

void PluginProcessor::updateVoiceAllocation() noexcept
{
    const double spread01 = f(spread) / 100.0;
    int count = 0;
    double noteSum = 0.0;
    int noteCount = 0;

    for (size_t i = 0; i < static_cast<size_t>(maxVoices); ++i)
    {
        auto& v = voiceList[i];
        if (!v.active)
            continue;
        ++count;
        if (v.held || v.sustained)
        {
            noteSum += v.note;
            ++noteCount;
        }

        const double pos = maxVoices > 1 ? (2.0 * i / (maxVoices - 1) - 1.0) * spread01 : 0.0;
        const double angle = (juce::jlimit(-1.0, 1.0, pos) + 1.0) * kPi * 0.25;
        v.panL = std::cos(angle);
        v.panR = std::sin(angle);
    }

    activeVoices.store(count, std::memory_order_relaxed);
    if (noteCount > 0)
        avgNote = noteSum / noteCount;
}

// ===========================================================================
// Oscillator helpers
// ===========================================================================
// Deliberately not juce::dsp::Oscillator for the audio oscillators: JUCE
// ships no Wavetable class, and Oscillator is a single fixed waveform (its
// lookup table freezes one frame), so it cannot express this synth's
// per-oscillator saw<->tri morph, variable pulse width, phase-distortion
// index, or wavetable frame morph — and a lookup table alone would not
// band-limit saw/pulse anyway (docs/juce-dsp-catalog.md). PolyBLEP saw/pulse
// are the band-limited forms of those waveforms. Wavetable mode is a real
// sampling function over a built-in bank (wavetableBanks, selected by
// oa_wt/ob_wt): phase lookup with linear interpolation across samples and
// across morph frames.
double PluginProcessor::polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5)
        return 0.0;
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

double PluginProcessor::lfoValue(const Lfo& lfo, int wave) const noexcept
{
    return lfoShape(wave, lfo.phase);
}

double PluginProcessor::oscSample(int mode, double& phase, double freq, double sampleDt,
                                 double pos, double pdIndex, const float* wavetableBank) const noexcept
{
    phase += freq * sampleDt;
    phase -= std::floor(phase);

    double u = phase;
    if (pdIndex > 0.0)
        u = wrap01(phase + pdIndex * 0.5 * std::sin(kTwoPi * phase));

    const double step = freq * sampleDt;

    switch (mode)
    {
        case 0: // Saw (PolyBLEP) morphing to triangle via the sweeper
        {
            const double saw = 2.0 * u - 1.0 - polyBlep(u, step);
            const double tri = u < 0.5 ? (4.0 * u - 1.0) : (3.0 - 4.0 * u);
            return saw + (tri - saw) * pos;
        }
        case 1: // Pulse (PolyBLEP), sweeper = pulse width 10..90 %
        {
            const double pw = 0.1 + 0.8 * juce::jlimit(0.0, 1.0, pos);
            double s = u < pw ? 1.0 : -1.0;
            s += polyBlep(u, step);
            s -= polyBlep(wrap01(u - pw + 1.0), step);
            return s;
        }
        default: // Wavetable: sweeper selects the brightness frame
        {
            const double fp = juce::jlimit(0.0, 1.0, pos) * static_cast<double>(wtFrames - 1);
            const int f0 = static_cast<int>(fp);
            const int f1 = std::min(f0 + 1, wtFrames - 1);
            const double frac = fp - static_cast<double>(f0);
            const double x = u * static_cast<double>(wtSize);
            const int i = static_cast<int>(x);
            const double f = x - static_cast<double>(i);
            const int i0 = i & (wtSize - 1);
            const int i1 = (i0 + 1) & (wtSize - 1);
            const auto read = [&](int frame, int a, int b)
            {
                const double s0 = wavetableBank[static_cast<size_t>(frame * wtSize + a)];
                const double s1 = wavetableBank[static_cast<size_t>(frame * wtSize + b)];
                return s0 + (s1 - s0) * f;
            };
            const double a = read(f0, i0, i1);
            const double b = read(f1, i0, i1);
            return a + (b - a) * frac;
        }
    }
}

// ===========================================================================
// Shaper (explicit, user-selected curve — not a hidden limiter)
// ===========================================================================
// Invoked via juce::dsp::WaveShaper with shapeDrive/shapeCurve/shapeDrive01
// already updated for this sample. Curves: 0 Sine fold, 1 Saturate (tanh),
// 2 Clip (hard), 3 Wrap, 4 Noise blend. Selection/drive/mix are user
// controls (sh_curve / sh_drive / sh_mix), so bounding here is the effect
// itself; the dry path (sh_mix = 0) is untouched and full DAW headroom is
// preserved up to the mandatory [-2, 2] safety guard at the output.
double PluginProcessor::shapeSample(double x) noexcept
{
    const double y = x * shapeDrive;
    switch (shapeCurve)
    {
        case 1: return std::tanh(y);
        case 2: return juce::jlimit(-1.0, 1.0, y);
        case 3: return 2.0 * std::abs(2.0 * (0.5 * (y + 1.0) - std::floor(0.5 * (y + 1.0) + 0.5))) - 1.0;
        case 4: // noise blend scaled by drive
        {
            const double d = juce::jlimit(0.0, 1.0, shapeDrive01);
            return juce::jlimit(-1.0, 1.0, x * (1.0 - 0.6 * d) + nextBipolar(shaperSeed) * 0.6 * d);
        }
        default: return std::sin(y);
    }
}

// ===========================================================================
// Render
// ===========================================================================
template <typename Sample>
void PluginProcessor::render(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi)
{
    const int numSamples = buffer.getNumSamples();

    // Defensive: some scanners/hosts probe processBlock before prepareToPlay
    // (or after releaseResources). Delay lines/filters are not valid yet, so
    // emit silence instead of touching unprepared DSP state.
    if (! prepared.load(std::memory_order_relaxed))
    {
        buffer.clear();
        return;
    }

    if (auto* outBus = getBus(false, 0); outBus == nullptr || !outBus->isEnabled())
    {
        buffer.clear();
        return;
    }
    for (int ch = getTotalNumOutputChannels(); ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, numSamples);

    // MIDI events are applied at block boundaries (documented granularity).
    for (const auto metadata : midi)
        handleMidi(metadata.getMessage());

    if (auto* head = getPlayHead())
        if (auto pos = head->getPosition())
            if (auto tempo = pos->getBpm())
                if (*tempo > 1.0)
                    bpm = *tempo;

    updateVoiceAllocation();

    // ---- Per-block parameter snapshot -------------------------------------
    const double velAmt = f(velocity) * 0.01;
    const double portaTau = f(portamento) * 0.001;
    const bool monoMode = c(voices) == 1;
    const double glideCoef = portaTau > 1.0e-4 ? 1.0 - std::exp(-dt / portaTau) : 1.0;
    const double gsh = f(gshift);
    const double semiVal = f(semi);
    const double ktAmt = f(keytrack) * 0.01;
    const double ktSh = f(ktshift);
    const double bendNorm = std::clamp(pitchBendSemis * 0.5 + uiPitch.load(std::memory_order_relaxed), -1.0, 1.0);
    const double bendSemis = bendNorm * 2.0;
    const double modWh = std::max(midiModWheel, static_cast<double>(uiMod.load(std::memory_order_relaxed)));

    const double aHz = syncedHz(f(ma_rate), b(ma_sync), bpm);
    const double cHz = syncedHz(f(mc_rate), b(mc_sync), bpm);
    const bool aOn = b(ma_lfo);
    const bool cOn = b(mc_lfo);
    const int aWave = c(ma_wave);
    const int cWave = c(mc_wave);
    const double maPitchD = f(ma_pitch) * 0.01;
    const double maIndexD = f(ma_index) * 0.01;
    const double maShiftD = f(ma_shift) * 0.01;
    const double vibratoMax = maPitchD + modWh * (f(gmod) * 0.01);
    const double mcVolD = f(mc_vol) * 0.01 * (cOn ? 1.0 : 0.0);
    const double mcMotionD = f(mc_motion) * 0.01 * (cOn ? 1.0 : 0.0);
    const double sweepDepth = 0.35 + 0.65 * mcMotionD;
    const double mcModaD = f(mc_moda) * 0.01;

    // MOD C -> MOD A rate modulation
    double aRateHz = aHz;
    const double lfoCrateBlock = cOn ? lfoShape(cWave, modC.phase) : 0.0;
    aRateHz *= 1.0 + mcModaD * lfoCrateBlock;
    aRateHz = std::clamp(aRateHz, 0.01, sampleRate * 0.25);

    // OSC A / B
    const int waveA = c(oa_wave), waveB = c(ob_wave);
    const double motAHz = f(oa_motion) * 0.01 * 8.0;
    const double motBHz = f(ob_motion) * 0.01 * 8.0;
    const double swA = f(oa_sweep) * 0.01;
    const double swB = f(ob_sweep) * 0.01;
    const double idxA = f(oa_index) * 0.01;
    const double idxB = f(ob_index) * 0.01;
    const double idxModA = f(oa_indexmod) * 0.01;
    const double idxModB = f(ob_indexmod) * 0.01;
    const double shA = f(oa_shift), shB = f(ob_shift);
    const double ocA = f(oa_octave), ocB = f(ob_octave);
    const double fiA = f(oa_fine) * 0.01, fiB = f(ob_fine) * 0.01;
    const double volA = f(oa_vol) * 0.01, volB = f(ob_vol) * 0.01;
    const double atkA = f(oa_atk) * 0.001, decA = f(oa_dec) * 0.001, susA = f(oa_sus) * 0.01, relA = f(oa_rel) * 0.001;
    const double atkB = f(ob_atk) * 0.001, decB = f(ob_dec) * 0.001, susB = f(ob_sus) * 0.01, relB = f(ob_rel) * 0.001;

    // Filter
    // Cutoff must stay strictly below nyquist: JUCE's TPT SVF goes unstable
    // for g = tan(pi*fc/sr) < 0 (i.e. fc > sr/2), so every value that can
    // reach setCutoffFrequency() is clamped to [20 Hz, 0.45*sr].
    const double nyquistGuard = sampleRate * 0.45;
    const double cutoffBase = juce::jlimit(20.0, nyquistGuard, static_cast<double>(f(mc_filter)));
    const double feAmtOct = f(fe_amt) * 0.01 * 5.0 * (b(fe_inv) ? -1.0 : 1.0);
    const double feAtk = f(fe_atk) * 0.001, feDec = f(fe_dec) * 0.001;
    const double feSus = f(fe_sus) * 0.01, feRel = f(fe_rel) * 0.001;

    // Shaper
    const double shDrive01 = f(sh_drive) * 0.01;
    const double shDriveG = 1.0 + shDrive01 * shDrive01 * 9.0;
    const double shMix = f(sh_mix) * 0.01;
    const double shAmt = f(sh_amt) * 0.01;
    const bool shEnvOn = b(sh_env), shKbdOn = b(sh_kbd);
    const int shCurve = c(sh_curve);
    const double shTone = f(sh_tone) * 0.01;
    const double toneCoef = 0.05 + 0.95 * shTone;
    const double kbdTrack = 1.0 + shAmt * juce::jlimit(-0.9, 1.5, (avgNote - 60.0) / 40.0) * (shKbdOn ? 1.0 : 0.0);
    const double envAttCoef = 1.0 - std::exp(-dt / 0.004);
    const double envRelCoef = 1.0 - std::exp(-dt / 0.12);

    // FX slot
    const int fxMode = c(fx_mode);
    const double fxMix = f(fx_mix) * 0.01;
    const double fxTimeMs = f(fx_time);
    const double fxFb = f(fx_feedback) * 0.01;
    const double fxPanN = f(fx_pan) * 0.01;      // -1..1
    const double fxWidth = f(fx_width) * 0.01;   // 0..2
    const double chorusMs = 5.0 + (fxTimeMs / 2000.0) * 25.0;
    const double delaySec = juce::jlimit(0.001, kMaxDelaySeconds, fxTimeMs * 0.001);
    const double chorusFb = fxFb * 0.7;
    const double delayFb = fxFb * 0.95;

    // Master
    const bool masterDriveOn = b(m_drive) && !b(m_bypass);
    const double masterDriveTarget = 1.0 + std::pow(f(m_driveamt) * 0.01, 2.0) * 4.0;
    smoothDrive.setTargetValue(masterDriveTarget);
    smoothVolume.setTargetValue(b(m_bypass) ? 1.0 : juce::Decibels::decibelsToGain(f(m_volume)));
    const bool softClipOn = b(m_softclip) && !b(m_bypass);
    const bool muted = b(m_mute);

    // Always-on reverb character (REVERB module)
    mainReverbL.setParams(f(rv_size) * 0.01, f(rv_decay), f(rv_damp) * 0.01);
    mainReverbR.setParams(f(rv_size) * 0.01, f(rv_decay), f(rv_damp) * 0.01);
    if (fxMode == 2)
    {
        fxReverbL.setParams(fxFb, 0.3 + (fxTimeMs / 2000.0) * 7.7, 0.4);
        fxReverbR.setParams(fxFb, 0.3 + (fxTimeMs / 2000.0) * 7.7, 0.4);
    }

    // Shaper tone cutoff for this block: map the old one-pole coefficient
    // (0.05 .. 1.0) to the equivalent lowpass frequency, clamped below
    // Nyquist per section 7. Set once per block, not per sample.
    {
        const double toneFreq = toneCoef >= 0.999
            ? nyquistGuard
            : juce::jlimit(20.0, nyquistGuard, toneCoef / (kTwoPi * (1.0 - toneCoef)) * sampleRate);
        toneFilterL.setCutoffFrequency(toneFreq);
        toneFilterR.setCutoffFrequency(toneFreq);
    }

    // Refresh every active voice's ADSR parameters for this block (plain
    // struct assignment + rate maths in JUCE; no allocation or locking).
    // Per-voice velocity->attack scaling (atkScale) is folded in here, and
    // held notes keep tracking sustain/release automation block by block.
    for (auto& v : voiceList)
    {
        if (! v.active)
            continue;
        v.ampA.setParameters({ static_cast<float>(atkA * v.atkScale),
                               static_cast<float>(decA),
                               static_cast<float>(susA),
                               static_cast<float>(relA) });
        v.ampB.setParameters({ static_cast<float>(atkB * v.atkScale),
                               static_cast<float>(decB),
                               static_cast<float>(susB),
                               static_cast<float>(relB) });
        v.fenv.setParameters({ static_cast<float>(feAtk),
                               static_cast<float>(feDec),
                               static_cast<float>(feSus),
                               static_cast<float>(feRel) });
    }

    // Wavetable bank selection for this block (choice params are guaranteed
    // in range; the clamp is belt-and-braces for the table index).
    const float* wtBankA = wavetableBanks[static_cast<size_t>(juce::jlimit(0, wtBankCount - 1, c(oa_wt)))].data();
    const float* wtBankB = wavetableBanks[static_cast<size_t>(juce::jlimit(0, wtBankCount - 1, c(ob_wt)))].data();

    // ---- Sample loop -------------------------------------------------------
    double meterPeak = 0.0;

    for (int n = 0; n < numSamples; ++n)
    {
        // Global LFOs
        modA.phase = wrap01(modA.phase + aRateHz * dt);
        modC.phase = wrap01(modC.phase + cHz * dt);
        const double aOut = aOn ? lfoShape(aWave, modA.phase) : 0.0;
        const double cOut = cOn ? lfoShape(cWave, modC.phase) : 0.0;

        const double pitchMod = aOut * 2.0 * vibratoMax;
        const double shiftMod = aOut * 12.0 * maShiftD;
        const double idxMod = aOut * maIndexD;
        const double tremolo = 1.0 + 0.5 * mcVolD * cOut;

        double sumL = 0.0, sumR = 0.0;
        const bool updateCutoff = (n % kFilterUpdateInterval) == 0;

        for (size_t vi = 0; vi < static_cast<size_t>(maxVoices); ++vi)
        {
            auto& v = voiceList[vi];
            if (!v.active)
                continue;

            // Portamento / base frequency
            if (monoMode && portaTau > 1.0e-4)
                v.freq += (v.targetFreq - v.freq) * glideCoef;
            else
                v.freq = v.targetFreq;
            const double baseFreq = v.freq;

            // Envelopes (juce::ADSR; parameters refreshed above, once per block)
            const double envA = v.ampA.getNextSample();
            const double envB = v.ampB.getNextSample();
            const double envF = v.fenv.getNextSample();

            // Sweep LFOs (per oscillator, per voice)
            v.sweepA = wrap01(v.sweepA + motAHz * dt);
            v.sweepB = wrap01(v.sweepB + motBHz * dt);
            const double posA = juce::jlimit(0.0, 1.0, swA + sweepDepth * 0.5 * std::sin(kTwoPi * v.sweepA));
            const double posB = juce::jlimit(0.0, 1.0, swB + sweepDepth * 0.5 * std::sin(kTwoPi * v.sweepB));

            const double pdA = juce::jlimit(0.0, 1.0, idxA + idxMod * idxModA);
            const double pdB = juce::jlimit(0.0, 1.0, idxB + idxMod * idxModB);

            const double semisA = ocA * 12.0 + (shA + shiftMod) + gsh + fiA + semiVal + bendSemis + pitchMod;
            const double semisB = ocB * 12.0 + (shB + shiftMod) + gsh + fiB + semiVal + bendSemis + pitchMod;
            const double freqA = juce::jlimit(4.0, nyquistGuard, baseFreq * std::exp2(semisA * (1.0 / 12.0)));
            const double freqB = juce::jlimit(4.0, nyquistGuard, baseFreq * std::exp2(semisB * (1.0 / 12.0)));

            const double sA = oscSample(waveA, v.phaseA, freqA, dt, posA, pdA, wtBankA);
            const double sB = oscSample(waveB, v.phaseB, freqB, dt, posB, pdB, wtBankB);

            double velGain = 1.0 - velAmt * (1.0 - v.velocity);
            double oscMix = (sA * envA * volA + sB * envB * volB) * tremolo * velGain;
            oscMix = sanitizeState(oscMix);

            // Filter: sub-block cutoff update, per-sample state.
            if (updateCutoff)
            {
                const double keySemis = ((static_cast<double>(v.note) - 60.0) + ktSh) * ktAmt;
                const double target = juce::jlimit(20.0, nyquistGuard,
                    cutoffBase * std::exp2(envF * feAmtOct + keySemis / 12.0));
                v.smCutoff += (target - v.smCutoff) * 0.25;
                if (!(v.smCutoff >= 20.0 && v.smCutoff <= nyquistGuard))
                    v.smCutoff = cutoffBase;
                filters[vi].setCutoffFrequency(static_cast<double>(v.smCutoff));
            }

            double filtered = filters[vi].processSample(0, oscMix);
            if (! finiteValue(filtered))
            {
                // Never leave a poisoned SVF state in place: reset it so the
                // voice recovers instead of staying silent forever (section 7).
                filters[vi].reset();
                filtered = 0.0;
            }
            const double s = filtered;
            sumL += s * v.panL;
            sumR += s * v.panR;

            // Free fully-released voices.
            if (!v.held && !v.sustained && !v.ampA.isActive() && !v.ampB.isActive() && !v.fenv.isActive())
                v.hardReset();
        }

        // ---- Shaper -------------------------------------------------------
        const double pk = std::max(std::abs(sumL), std::abs(sumR));
        envFollower += (pk - envFollower) * (pk > envFollower ? envAttCoef : envRelCoef);

        double driveG = shDriveG;
        if (shEnvOn) driveG *= 1.0 + shAmt * envFollower * 2.0;
        if (shKbdOn) driveG *= kbdTrack;
        driveG = juce::jlimit(1.0, 40.0, driveG);

        // Explicit shaper effect via juce::dsp::WaveShaper (see shapeSample).
        shapeDrive = driveG;
        shapeCurve = shCurve;
        shapeDrive01 = shDrive01;
        double wetL = sanitizeState(shaper.processSample(sumL));
        double wetR = sanitizeState(shaper.processSample(sumR));

        // Shaper tone: SVF lowpass (cutoff set per block above) blended
        // with the wet signal; tone = 0 darkens, tone = 1 leaves it bright.
        auto applyTone = [](juce::dsp::StateVariableTPTFilter<double>& filt, double wet, double blend)
        {
            double lp = filt.processSample(0, wet);
            if (! finiteValue(lp))
            {
                filt.reset();
                lp = 0.0;
            }
            return lp + (wet - lp) * blend;
        };
        wetL = applyTone(toneFilterL, wetL, shTone);
        wetR = applyTone(toneFilterR, wetR, shTone);

        double outL = sumL + (wetL - sumL) * shMix;
        double outR = sumR + (wetR - sumR) * shMix;

        const double inPeak = std::max(std::abs(outL), std::abs(outR));
        if (inPeak > meterPeak) meterPeak = inPeak;

        // ---- FX slot ------------------------------------------------------
        double wetFxL = 0.0, wetFxR = 0.0;
        if (fxMix > 0.0)
        {
            if (fxMode == 0)
            {
                // Chorus: two modulated taps with soft-clipped regeneration.
                fxPhase = wrap01(fxPhase + 0.45 * dt);
                const double base = (chorusMs * 0.001) * sampleRate;
                const double depth = (0.0008 + fxFb * 0.004) * sampleRate;
                const double dL = juce::jlimit(2.0, static_cast<double>(fxChorusL.getMaximumDelayInSamples()) - 2.0,
                                               base + std::sin(kTwoPi * fxPhase) * depth);
                const double dR = juce::jlimit(2.0, static_cast<double>(fxChorusR.getMaximumDelayInSamples()) - 2.0,
                                               base + std::sin(kTwoPi * fxPhase + 1.5707963267948966) * depth);
                const double rL = sanitizeState(fxChorusL.popSample(0, dL));
                const double rR = sanitizeState(fxChorusR.popSample(0, dR));
                // Soft-clipped regeneration inside the feedback loop (section 7).
                fxChorusL.pushSample(0, sanitizeState(outL + std::tanh(rL) * chorusFb));
                fxChorusR.pushSample(0, sanitizeState(outR + std::tanh(rR) * chorusFb));
                wetFxL = rL;
                wetFxR = rR;
            }
            else if (fxMode == 1)
            {
                // Stereo delay with soft-clipped feedback.
                const double dS = juce::jlimit(2.0, static_cast<double>(fxDelayL.getMaximumDelayInSamples()) - 2.0,
                                               delaySec * sampleRate);
                const double rL = sanitizeState(fxDelayL.popSample(0, dS));
                const double rR = sanitizeState(fxDelayR.popSample(0, dS));
                // Soft-clipped feedback (section 7 feedback-loop protection).
                fxDelayL.pushSample(0, sanitizeState(outL + std::tanh(rL) * delayFb));
                fxDelayR.pushSample(0, sanitizeState(outR + std::tanh(rR) * delayFb));
                wetFxL = rL;
                wetFxR = rR;
            }
            else
            {
                wetFxL = fxReverbL.process(outL);
                wetFxR = fxReverbR.process(outR);
            }

            // Pan (equal power) + stereo width on the wet signal.
            const double ang = (fxPanN + 1.0) * kPi * 0.25;
            const double pl = std::cos(ang), pr = std::sin(ang);
            double wl = wetFxL * pl, wr = wetFxR * pr;
            const double mid = 0.5 * (wl + wr), side = 0.5 * (wl - wr) * fxWidth;
            wl = mid + side;
            wr = mid - side;

            outL += (wl - outL) * fxMix;
            outR += (wr - outR) * fxMix;
        }

        // ---- Always-on REVERB module --------------------------------------
        const double rvL = mainReverbL.process(outL);
        const double rvR = mainReverbR.process(outR);
        outL += rvL * 0.16;
        outR += rvR * 0.16;

        // ---- Master --------------------------------------------------------
        // Smoothed values advance exactly once per sample here (not per
        // channel), including while bypassed, so ramps stay aligned.
        // Master drive (m_drive/m_driveamt) and soft clip (m_softclip) are
        // explicit user controls — when enabled they ARE the requested
        // effect. Neither is applied hidden: with both off this path is a
        // plain gain, preserving full floating-point DAW headroom.
        const double smoothedDrive = smoothDrive.getNextValue();
        const double smoothedVolume = smoothVolume.getNextValue();
        if (!b(m_bypass))
        {
            if (masterDriveOn && smoothedDrive > 1.001)
            {
                outL = std::tanh(outL * smoothedDrive);
                outR = std::tanh(outR * smoothedDrive);
            }
            if (softClipOn)
            {
                outL = softClipShape(outL);
                outR = softClipShape(outR);
            }
            outL *= smoothedVolume;
            outR *= smoothedVolume;
        }

        if (muted)
        {
            outL = 0.0;
            outR = 0.0;
        }

        // Mandatory final per-sample safety clamp at [-2, 2] (+6 dBFS),
        // AGENTS.md section 7. This is the ONLY unconditional output bound,
        // and at +/-2.0 it preserves DAW headroom instead of brickwalling
        // at 0 dBFS like a hidden tanh limiter would. Non-finite samples
        // become silence rather than reaching the master bus.
        if (!finiteValue(outL)) outL = 0.0;
        if (!finiteValue(outR)) outR = 0.0;
        outL = juce::jlimit(-2.0, 2.0, outL);
        outR = juce::jlimit(-2.0, 2.0, outR);

        if (buffer.getNumChannels() == 1)
        {
            buffer.setSample(0, n, static_cast<Sample>(0.5 * (outL + outR)));
        }
        else
        {
            buffer.setSample(0, n, static_cast<Sample>(outL));
            if (buffer.getNumChannels() > 1)
                buffer.setSample(1, n, static_cast<Sample>(outR));
        }
    }

    // ---- Lock-free telemetry ----------------------------------------------
    const double decay = 0.999;
    const float prev = shaperLevel.load(std::memory_order_relaxed);
    shaperLevel.store(static_cast<float>(std::max(meterPeak, prev * decay)), std::memory_order_relaxed);
    modAPhase.store(static_cast<float>(modA.phase), std::memory_order_relaxed);
    modCPhase.store(static_cast<float>(modC.phase), std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    render(buffer, midi);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    render(buffer, midi);
}

// ===========================================================================
// State / editor
// ===========================================================================
void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("skadi");
    for (auto* par : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(par))
            xml.setAttribute(withId->paramID, static_cast<double>(par->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("skadi"))
        return;
    for (auto* par : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(par);
        if (withId == nullptr || !xml->hasAttribute(withId->paramID))
            continue;
        const double value = xml->getDoubleAttribute(withId->paramID);
        if (finiteValue(value))
            par->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new SkadiEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
