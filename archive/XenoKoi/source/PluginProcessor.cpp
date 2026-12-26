// XENOKOI's Synergy is the DRY signal and the Dysergie is the WET signal
// The Bass Boost is on purpose +20dB, it is seen as an effect of destruction.
// The idea for this effect plugin comes from the game Xenokoi (see reference).
#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <bit>
#include <cmath>
#include <juce_dsp/juce_dsp.h>

namespace
{
bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

float attackReleaseCoefficient(float timeMs, double sampleRate) noexcept
{
    if (!finiteValue(timeMs) || timeMs <= 0.0f || !finiteValue(sampleRate) || sampleRate <= 0.0)
        return 1.0f;

    // Same exponential ballistics convention as JUCE's BallisticsFilter:
    // the parameter is the displayed time in milliseconds.
    const double exponent = -juce::MathConstants<double>::twoPi * 1000.0
                          / (sampleRate * static_cast<double>(timeMs));
    return static_cast<float>(1.0 - std::exp(exponent));
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                     .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                                     .withInput("Sidechain", juce::AudioChannelSet::stereo(), false))
{
    using Group = juce::AudioProcessorParameterGroup;
    auto group = std::make_unique<Group>("bass", "Bass", "|");
    auto add = [&](Param index, const char* id, const char* name, float lo, float hi, float initial,
                   const char* unit, float interval = 0.1f, float skew = 1.0f, float displayScale = 1.0f,
                   float baseHz = 0.0f, bool dbFromLinear = false, bool ratioDisplay = false,
                   bool duckDb = false)
    {
        const auto text = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
            [index, unit, interval, displayScale, baseHz, dbFromLinear, ratioDisplay, duckDb](float value, int)
            {
                if (index == scDetector)
                {
                    static const char* labels[] { "L", "Avg", "Max", "R" };
                    return juce::String(labels[juce::jlimit(0, 3, juce::roundToInt(value))]);
                }
                if (index == threshold)
                    return juce::String(value, 1) + " dBFS";
                if (duckDb)
                    return juce::String(value, 1) + " dB";
                if (ratioDisplay)
                    return juce::String(1.0f + value * 0.02f, 1) + ":1";
                if (dbFromLinear)
                    return juce::String(juce::Decibels::gainToDecibels(value, -100.0f), 1) + " dB";
                if (baseHz > 0.0f)
                    return juce::String(baseHz * std::exp2(value), 0) + " Hz";
                const int digits = interval * displayScale < 0.01f ? 3 : interval * displayScale < 0.1f ? 2 : interval * displayScale < 1 ? 1 : 0;
                return juce::String(value * displayScale, digits) + unit;
            });

        auto range = juce::NormalisableRange<float>(lo, hi, interval, skew);
        float defaultValue = initial;
        if (index == threshold)
        {
            // Express the sidechain threshold in dBFS while preserving the old
            // normalized automation/state mapping from the linear-amplitude range.
            const float minDb = juce::Decibels::gainToDecibels(lo, -100.0f);
            const float maxDb = juce::Decibels::gainToDecibels(hi, -100.0f);
            const auto fromNormalized = [lo, hi, skew](float, float, float normalized)
            {
                const float amplitude = lo + (hi - lo) * std::pow(normalized, 1.0f / skew);
                return juce::Decibels::gainToDecibels(amplitude, -100.0f);
            };
            const auto toNormalized = [lo, hi, skew](float rangeStart, float rangeEnd, float dbfs)
            {
                const float amplitude = juce::Decibels::decibelsToGain(juce::jlimit(rangeStart, rangeEnd, dbfs), -100.0f);
                const float proportion = juce::jlimit(0.0f, 1.0f, (amplitude - lo) / (hi - lo));
                return std::pow(proportion, skew);
            };
            range = juce::NormalisableRange<float>(minDb, maxDb, fromNormalized, toNormalized);
            defaultValue = juce::Decibels::gainToDecibels(initial, -100.0f);
        }
        else if (index == duck)
        {
            // Re-express the legacy 0..20 control as its actual attenuation in
            // dB. The custom mapping preserves its normalized host automation.
            const float legacyMaximum = hi;
            const float maxDb = 20.0f * std::log10(1.0f + legacyMaximum);
            const auto fromNormalized = [legacyMaximum](float, float, float normalized)
            {
                return 20.0f * std::log10(1.0f + legacyMaximum * normalized);
            };
            const auto toNormalized = [legacyMaximum](float rangeStart, float rangeEnd, float db)
            {
                const float gain = juce::Decibels::decibelsToGain(juce::jlimit(rangeStart, rangeEnd, db));
                return (gain - 1.0f) / legacyMaximum;
            };
            range = juce::NormalisableRange<float>(0.0f, maxDb, fromNormalized, toNormalized);
            defaultValue = 20.0f * std::log10(1.0f + initial);
        }

        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), name,
            std::move(range), defaultValue, text);
        params[index] = p.get();
        group->addChild(std::move(p));
    };
    auto toggle = [&](Param index, const char* id, const char* name, bool initial)
    {
        auto attrs = juce::AudioParameterBoolAttributes();
        if (index == external)
            attrs = attrs.withStringFromValueFunction([](bool on, int) { return juce::String(on ? "EXT" : "INT"); })
                         .withValueFromStringFunction([](const juce::String& s) { return s.equalsIgnoreCase("EXT") || s == "1"; });
        if (index == decoupled || index == limiter)
            attrs = attrs.withStringFromValueFunction([](bool on, int) { return juce::String(on ? "ON" : "OFF"); })
                         .withValueFromStringFunction([](const juce::String& s) { return s.equalsIgnoreCase("ON") || s == "1"; });
        auto p = std::make_unique<juce::AudioParameterBool>(juce::ParameterID(id, 1), name, initial, attrs);
        params[index] = p.get();
        group->addChild(std::move(p));
    };
    // Frequency offsets are relative to the actual stored coefficients, not the filter names.
    add(boost, "boost", "Bass Boost", 0, 100, 0, " dB", 0.1f, 1.0f, 0.2f);
    add(bassFreq, "bass_freq", "Shelf Frequency", -1, 2, 0, "", 0.01f, 1.0f, 1.0f, 140.0f);
    add(shelfGain, "shelf_gain", "Shelf Gain Trim", -8, 3, 0, " dB");
    add(bassThreshold, "bass_threshold", "Bass Threshold", 0.05f, 1, 0.5f, "", 0.01f, 1.0f, 1.0f, 0.0f, true);
    add(ratio, "ratio", "Bass Ratio", 0, 200, 100, "", 1, 1.0f, 1.0f, 0.0f, false, true);
    add(bassAttack, "bass_atk", "Bass Attack", 10, 400, 100, " ms", 1, 1.0f, 0.5668f);
    add(bassRelease, "bass_rel", "Bass Release", 10, 400, 100, " ms", 1, 1.0f, 1.4172f);
    add(monoBass, "mono_bass", "Bass Mono", 0, 100, 0, "%", 1);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("room", "Space", "|");
    add(space, "space", "Space", 0, 100, 50, "%");
    add(sizeTrim, "size", "Room Size Scale", 50, 150, 100, "%", 1);
    add(decay, "decay", "Feedback Offset", -30, 25, 0, "%");
    add(damping, "damping", "Damping Offset", -20, 45, 0, "%");
    add(predelay, "predelay", "Pre-delay", 0, 90, 25, " ms");
    add(diffusionTrim, "diffusion", "Diffusion Offset", -25, 60, 0, "%");
    add(early, "early", "Early Reflections", 0, 30, 12, "%");
    add(roomHP, "room_hp", "Room High Pass", -1, 3, 0, "", 0.01f, 1.0f, 1.0f, 200.0f);
    add(roomLP, "room_lp", "Room Low Pass", -2, 1, 0, "", 0.01f, 1.0f, 1.0f, 5000.0f);
    add(lowReturn, "low_return", "Room Low Return Scale", 0, 200, 100, "%", 1);
    add(stereoOffset, "stereo_offset", "Stereo Offset", -24, 24, 0, " samples", 1);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("chorus", "Chorus", "|");
    add(chorusAmount, "chorus_amount", "Chorus Amount", 0, 100, 0, "%");
    add(chorusRate, "rate", "Chorus Rate", 0.05f, 5, 0.6f, " Hz", 0.01f);
    add(chorusDepth, "depth", "Chorus Depth", 0, 150, 100, " ms", 1, 1.0f, 0.05986f);
    add(delayA, "delay_a", "Delay A Offset", -5, 10, 0, " ms");
    add(delayB, "delay_b", "Delay B Offset", -10, 10, 0, " ms");
    add(phaseA, "phase_a", "Phase A", 0, 360, 0, " deg", 1);
    add(phaseB, "phase_b", "Phase B", 0, 360, 90, " deg", 1);
    add(chorusHP, "chorus_hp", "Chorus High Pass", -1, 3, 0, "", 0.01f, 1.0f, 1.0f, 200.0f);
    add(chorusReturn, "return", "Chorus Return Scale", 0, 150, 100, "%", 1);
    toggle(decoupled, "decoupled", "Decoupled", false);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("sidechain", "Sidechain", "|");
    add(threshold, "threshold", "SC Threshold", 0.001f, 1, 0.08f, "", 0.001f, 0.45f, 1.0f, 0.0f, true);
    add(duck, "duck", "SC Amount", 0, 20, 2.2f, "", 0.1f, 1.0f, 1.0f, 0.0f, false, false, true);
    add(attack, "attack", "SC Attack", 10, 500, 100, " ms", 1);
    add(release, "release", "SC Release", 10, 500, 100, " ms", 1);
    toggle(external, "external", "External Sidechain", false);
    add(scDetector, "sc_detector", "SC Detector", 0, 3, 2, "", 1);
    addParameterGroup(std::move(group));

    group = std::make_unique<Group>("master", "Master", "|");
    add(input, "input", "Input", -24, 6, 0, " dB");
    add(synergy, "synergy", "Synergy", 0, 100, 0, "%");
    add(dysergie, "dysergie", "Dysergie", 0, 100, 100, "%", 1);
    add(output, "output", "Output", -60, 0, 0, " dB");
    toggle(active, "active", "Active", true);
    toggle(limiter, "limiter", "Limiter", true);
    addParameterGroup(std::move(group));
}

class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    explicit Editor(PluginProcessor& owner) : BasePluginEditor(owner, CustomPanel{}), fx(owner)
    {
        setSize(960, 656);
        auto knob = [&](Param index, const char* label, int x, int y, int diameter, Knob style = Knob::Standard)
        {
            const int w = juce::jmax(86, diameter + 12);
            placeControl(*fx.params[index], label, { x - w / 2, y, w, diameter + (diameter < 58 ? 26 : 32) }, style);
        };
        knob(boost, "Boost", 112, 76, 104, Knob::FlutedSilver);
        knob(space, "Room", 354, 76, 104, Knob::FlutedSilver);
        knob(chorusAmount, "Amount", 596, 76, 104, Knob::FlutedSilver);
        auto pair = [&](int x, int row, Param a, const char* first, Param b, const char* second)
        {
            knob(a, first, x - 48, 230 + 74 * row, 44);
            knob(b, second, x + 48, 230 + 74 * row, 44);
        };
        pair(112, 0, bassFreq, "Freq", shelfGain, "Gain");
        pair(112, 1, bassThreshold, "Threshold", ratio, "Ratio");
        pair(112, 2, bassAttack, "Attack", bassRelease, "Release");
        knob(monoBass, "Mono", 112, 452, 44);
        const char* labels[] { "Size", "Feedback", "Damping", "Pre-delay", "Diffusion", "Early", "High Pass", "Low Pass", "Low return" };
        for (int i = 0; i < 9; ++i)
            knob(static_cast<Param>(sizeTrim + i), labels[i], 268 + (i % 3) * 86, 230 + (i / 3) * 74, 44);
        placeControl(*fx.params[stereoOffset], "Stereo Offset", { 294, 452, 120, 70 });
        pair(596, 0, chorusRate, "Rate", chorusDepth, "Depth");
        pair(596, 1, delayA, "Delay A", delayB, "Delay B");
        pair(596, 2, chorusHP, "HP", chorusReturn, "Return");
        pair(596, 3, phaseA, "Phase A", phaseB, "Phase B");
        pair(830, 0, threshold, "Threshold", duck, "Amount");
        pair(830, 1, attack, "Attack", release, "Release");
        const SwitchSpec source { "external", Type::Toggle };
        placeControl(*fx.params[external], "Source", { 739, 378, 86, 70 }, Knob::Standard, &source);
        knob(scDetector, "Detector", 830, 452, 44);
        knob(input, "Input", 112, 548, 60);
        knob(synergy, "Synergy", 354, 534, 84, Knob::PointerBrown);
        knob(dysergie, "Dysergie", 475, 534, 84, Knob::PointerBlue);
        knob(output, "Output", 596, 548, 60);
        const SwitchSpec decouple { "decoupled", Type::Toggle };
        placeControl(*fx.params[decoupled], "Decoupled", { 662, 548, 96, 92 }, Knob::Standard, &decouple);
        const SwitchSpec power { "active", Type::Latch, Finish::Ivory };
        placeControl(*fx.params[active], "Active", { 780, 548, 100, 92 }, Knob::Standard, &power);
        const SwitchSpec limit { "limiter", Type::Latch, Finish::Ivory };
        placeControl(*fx.params[limiter], "Limiter", { 882, 548, 62, 92 }, Knob::Standard, &limit);
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);
        auto& theme = hardware();
        for (int x : { 218, 490, 702 }) theme.drawSectionDivider(g, x, 52, 519);
        const auto title = [&](const char* label, int centre, int y)
        {
            g.setColour(juce::Colour(0xFFD9D4C8));
            g.drawText(label, centre - 58, y, 116, 18, juce::Justification::centred);
        };
        g.setFont(theme.makeBoldFont(12));
        title("BASS", 112, 52); title("SPACE", 354, 52); title("CHORUS", 596, 52); title("MASTER", 830, 52);
        for (int y : { 219, 527 })
        {
            g.setColour(juce::Colour(0xFF151412));
            g.drawHorizontalLine(y, 14, 946);
            g.setColour(juce::Colour(0xFF494741));
            g.drawHorizontalLine(y + 1, 14, 946);
        }
        theme.drawVUMeter(g, { 724, 75, 212, 120 }, fx.vu.load(std::memory_order_relaxed));
        g.setFont(theme.makeMediumFont(10));
        title("SIDECHAIN", 830, 198);
        title("SIGNAL", 878, 382);
        theme.drawIndicatorLamp(g, { 870, 405, 16, 16 }, fx.detector.load(std::memory_order_relaxed) > 0);
        theme.drawIndicatorLamp(g, { 914, 200, 12, 12 }, fx.peak.load(std::memory_order_relaxed) > 0,
                                juce::Colour(0xFFE44C35));
    }
private:
    void refreshMeters() override
    {
        repaint(710, 72, 238, 146);
        repaint(856, 397, 44, 32);
    }
    PluginProcessor& fx;
};

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new Editor(*this); }

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto main = layout.getMainOutputChannelSet();
    if (layout.getMainInputChannelSet() != main || (main != juce::AudioChannelSet::stereo()
                                                   && main != juce::AudioChannelSet::mono())) return false;
    const auto key = layout.getChannelSet(true, 1);
    return key.isDisabled() || key == juce::AudioChannelSet::mono() || key == juce::AudioChannelSet::stereo();
}

PluginProcessor::Values PluginProcessor::settings() const noexcept
{
    Values values {};
    for (size_t i = 0; i < count; ++i)
    {
        const auto& param = *params[i];
        if (i == external || i == active || i == decoupled || i == limiter) values[i] = param.getValue() >= 0.5f ? 1.0f : 0.0f;
        else
        {
            const auto& p = static_cast<const juce::AudioParameterFloat&>(param);
            const auto actual = p.get();
            const auto& range = p.getNormalisableRange();
            values[i] = finiteValue(actual) ? juce::jlimit(range.start, range.end, actual) : range.start;
        }
    }
    return values;
}

// Adapted from references/ui_audio.c. Delay storage, filter memories and envelopes
// belong to this instance. The external key never enters the reverberator.
namespace
{
struct NativeFilter
{
    juce::dsp::StateVariableTPTFilter<float> filter;

    void prepare(double sampleRate, juce::dsp::StateVariableTPTFilterType type)
    {
        filter.setType(type);
        filter.setResonance(0.70710678f);
        filter.prepare({ sampleRate, 1, 1 });
        filter.reset();
    }

    void reset() noexcept { filter.reset(); }

    float run(float input, float cutoff) noexcept
    {
        if (!finiteValue(input) || !(input >= -100.0f && input <= 100.0f))
        {
            filter.reset();
            return 0.0f;
        }

        filter.setCutoffFrequency(cutoff);
        const float output = filter.processSample(0, input);
        if (!finiteValue(output) || !(output >= -100.0f && output <= 100.0f))
        {
            filter.reset();
            return 0.0f;
        }
        return output;
    }
};

struct Delay
{
    using Line = juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear>;
    Line line;
    int maximumDelay = 2;

    void prepare(int samples, double sampleRate)
    {
        maximumDelay = juce::jmax(2, samples);
        line.setMaximumDelayInSamples(maximumDelay);
        line.prepare({ sampleRate, 1, 1 });
        line.reset();
    }

    void clear() noexcept { line.reset(); }

    float tap(float delay, bool updateReadPointer = true) noexcept
    {
        const auto safeDelay = juce::jlimit(1.0f, static_cast<float>(maximumDelay - 1), delay);
        const float sample = line.popSample(0, safeDelay, updateReadPointer);
        return finiteValue(sample) && sample >= -100.0f && sample <= 100.0f ? sample : 0.0f;
    }

    void push(float x) noexcept
    {
        line.pushSample(0, finiteValue(x) && x >= -100.0f && x <= 100.0f ? x : 0.0f);
    }
};

struct Channel
{
    Delay pre, history, comb[8], ap[4];
    float lpMemory[8] {};
    NativeFilter bass, high, low;

    void prepare(float scale, double sampleRate)
    {
        pre.prepare(int(4096 * scale) + 4, sampleRate);
        history.prepare(int(2048 * scale) + 4, sampleRate);
        for (auto& d : comb) d.prepare(int(6144 * scale) + 4, sampleRate);
        for (auto& d : ap) d.prepare(int(2120 * scale) + 4, sampleRate);
        bass.prepare(sampleRate, juce::dsp::StateVariableTPTFilterType::lowpass);
        high.prepare(sampleRate, juce::dsp::StateVariableTPTFilterType::highpass);
        low.prepare(sampleRate, juce::dsp::StateVariableTPTFilterType::lowpass);
    }

    void clear() noexcept
    {
        pre.clear(); history.clear();
        for (auto& d : comb) d.clear();
        for (auto& d : ap) d.clear();
        for (auto& x : lpMemory) x = 0;
        bass.reset(); high.reset(); low.reset();
    }

    float roomReturn(int ch, float feed, float size, float feedback, float damp, float diffusion, float offsetSamples) noexcept
    {
        static constexpr int lengths[2][8] { {1123,1201,1289,1367,1433,1499,1571,1627},
                                             {1126,1204,1292,1370,1436,1502,1574,1631} };
        static constexpr int allpass[2][4] { {557,443,337,227}, {561,446,341,231} };
        const float offset = ch == 1 ? offsetSamples : 0.0f;
        float acc = 0;
        for (int i = 0; i < 8; ++i)
        {
            const float out = comb[i].tap((float(lengths[ch][i]) + offset) * size);
            lpMemory[i] = out * (1.0f - damp) + lpMemory[i] * damp;
            if (!finiteValue(lpMemory[i]) || !(lpMemory[i] >= -100.0f && lpMemory[i] <= 100.0f))
                lpMemory[i] = 0.0f;
            // Saturation is deliberately confined to this feedback loop for stability.
            comb[i].push(std::tanh(feed + lpMemory[i] * feedback));
            acc += lpMemory[i];
        }
        acc *= 7.0f;
        for (int i = 0; i < 4; ++i)
        {
            const float buf = ap[i].tap((float(allpass[ch][i]) + offset) * size);
            const float in = acc;
            acc = buf - diffusion * in;
            ap[i].push(std::tanh(in + diffusion * acc));
        }
        return finiteValue(acc) && acc >= -100.0f && acc <= 100.0f ? acc : 0.0f;
    }
};

// Kept only for the existing, user-facing Limiter control; the mandatory final
// safety guard is separate and allows peaks through to +/-2.0.
static float soft_knee_limit(float x, float knee, float max_val) noexcept
{
    const float magnitude = std::abs(x);
    if (magnitude <= knee) return x;
    const float span = max_val - knee;
    const float u = (magnitude - knee) / (span + magnitude - knee);
    const float limited = knee + span * u;
    return x < 0.0f ? -limited : limited;
}

float follow(float& env, float x, float rise, float fall) noexcept
{
    env += (x - env) * (x > env ? rise : fall);
    return env;
}

template<typename T>
T dither(float sample, uint32_t& seed) noexcept
{
    if (!finiteValue(sample) || std::abs(sample) < 1.0e-24f) return T{};
    int exponent = 0;
    std::frexp(sample, &exponent);
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    const double noise = (static_cast<double>(seed) - 2147483648.0) * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    return static_cast<T>(sample + std::ldexp(noise, exponent + 62));
}
}

struct PluginProcessor::Engine
{
    Channel left, right;
    NativeFilter chorusFilter;
    juce::dsp::Oscillator<float> lfoSine, lfoCosine;
    float scale = 1, sampleRate = 44100.0f, bassEnv = 0;
    float wetMix = 0, bass = 0, room = 0.5f, chorus = 0;
    float rise = 0, fall = 0, effectSpeed = 0, fadeStep = 0, meterSpeed = 0;
    float wet = 1, level = 0, signalHold = 0, peakHold = 0;
    float sidechainGain = 1;
    uint32_t fpdL = 0x783ad71bu, fpdR = 0xb67026d3u;
    Values previous {};
    struct Filters
    {
        float bass = 140.0f, high = 200.0f, low = 5000.0f, side = 200.0f;

        Filters towards(const Filters& other, float t) const noexcept
        {
            return { bass + t * (other.bass - bass), high + t * (other.high - high),
                     low + t * (other.low - low), side + t * (other.side - side) };
        }
    } filters {};

    float timed(float original, float percent = 100) const noexcept
    {
        if (scale == 1 && percent == 100) return original;
        return -std::expm1(std::log1p(-original) * (100.0f / percent) / scale);
    }
    Filters coefficients(const Values& v) const noexcept
    {
        const float maximum = sampleRate * 0.45f;
        const auto cutoff = [maximum](float base, float octaves)
        {
            return juce::jlimit(10.0f, maximum, base * std::exp2(octaves));
        };
        return { cutoff(140.0f, v[bassFreq]), cutoff(200.0f, v[roomHP]),
                 cutoff(5000.0f, v[roomLP]), cutoff(200.0f, v[chorusHP]) };
    }
    Values mapped(Values v) const noexcept
    {
        v[bassAttack] = timed(0.0004f, v[bassAttack]);
        v[bassRelease] = timed(0.00016f, v[bassRelease]);
        const double sampleRate = 44100.0 * static_cast<double>(scale);
        v[attack] = attackReleaseCoefficient(v[attack], sampleRate);
        v[release] = attackReleaseCoefficient(v[release], sampleRate);
        v[threshold] = juce::Decibels::decibelsToGain(v[threshold], -100.0f);
        v[duck] = juce::Decibels::decibelsToGain(-v[duck], -100.0f);
        v[phaseA] *= 0.01745329252f; // degrees to radians
        v[phaseB] *= 0.01745329252f;
        v[input] = juce::Decibels::decibelsToGain(v[input]);
        v[output] = juce::Decibels::decibelsToGain(v[output]);
        // Trim the added shelf component only; unity leaves its original mix intact.
        v[shelfGain] = v[shelfGain] == 0.0f ? 1.0f
            : (std::pow(10.0f, (10.0f + v[shelfGain]) / 20.0f) - 1.0f) / 2.16227766f;
        for (auto i : { ratio, sizeTrim, decay, damping, diffusionTrim, early, lowReturn, chorusDepth, chorusReturn, dysergie, monoBass })
            v[i] /= 100.0f;
        // Match the three packed game sliders and the separate action target.
        for (auto i : { boost, space, chorusAmount }) v[i] = std::round(v[i] * 10.0f) / 1000.0f;
        v[synergy] = std::floor(v[synergy] / 100.0f * 1000000.0f) / 1000000.0f;
        return v;
    }

    void process(float& dry_l, float& dry_r, float keyL, float keyR, const Values& v, const Filters& c) noexcept
    {
        const float dryInputL = dry_l;
        const float dryInputR = dry_r;
        const float target = v[synergy];
        follow(wetMix, target, rise, fall);
        if (std::abs(target - wetMix) < 0.0001f) wetMix = target;
        const auto smooth = [this](float& x, float to)
        {
            x += (to - x) * effectSpeed;
            if (std::abs(to - x) < 0.0001f) x = to;
        };
        smooth(bass, v[boost]); smooth(room, v[space]); smooth(chorus, v[chorusAmount]);
        const float bass_amount = bass;
        const float shelf_mix = (powf(10, bass_amount) - 1) / 2.16227766f * v[shelfGain];
        const float added_l = left.bass.run(dry_l, c.bass) * 2.16227766f * shelf_mix;
        const float added_r = right.bass.run(dry_r, c.bass) * 2.16227766f * shelf_mix;
        // Mono blend: the shelf is linear, so its mono added component is
        // exactly the average of the two channel components.
        const float added_m = 0.5f * (added_l + added_r);
        const float blend_l = added_l + (added_m - added_l) * v[monoBass];
        const float blend_r = added_r + (added_m - added_r) * v[monoBass];
        const float bass_peak = fmaxf(fabsf(blend_l), fabsf(blend_r));
        follow(bassEnv, bass_peak, v[bassAttack], v[bassRelease]);
        // Official ratio law: R is the slope above the threshold exactly as displayed.
        const float bass_gain = bassEnv > v[bassThreshold]
            ? powf(bassEnv / v[bassThreshold], (1 / (1 + 2*v[ratio])) - 1) : 1;
        if (bass_amount > 0.00001f)
        {
            dry_l += blend_l * bass_gain;
            dry_r += blend_r * bass_gain;
        }
        // Separate the generated bass return from the original dry input.
        const float bassWetL = dry_l - dryInputL;
        const float bassWetR = dry_r - dryInputR;

        // Use one selected peak detector for the whole processed output. In INT
        // mode it follows the post-bass signal; in EXT mode it follows the
        // optional sidechain input. The Detector knob (scDetector) picks the
        // channel combination: 0 = L, 1 = Avg, 2 = Max (original), 3 = R.
        // The gain stage is applied after all effects.
        const float detL = v[external] >= 0.5f ? std::abs(keyL) : std::abs(dry_l);
        const float detR = v[external] >= 0.5f ? std::abs(keyR) : std::abs(dry_r);
        float detectorLevel = juce::jmax(detL, detR);
        if (v[scDetector] < 0.5f) detectorLevel = detL;
        else if (v[scDetector] < 1.5f) detectorLevel = 0.5f * (detL + detR);
        else if (v[scDetector] > 2.5f) detectorLevel = detR;
        if (!finiteValue(detectorLevel)) detectorLevel = 0.0f;
        const bool aboveThreshold = detectorLevel > v[threshold];
        if (aboveThreshold) signalHold = 0.10f;
        const float targetSidechainGain = aboveThreshold ? v[duck] : 1.0f;
        sidechainGain += (targetSidechainGain - sidechainGain)
                       * (targetSidechainGain < sidechainGain ? v[attack] : v[release]);
        if (std::abs(targetSidechainGain - sidechainGain) < 1.0e-7f)
            sidechainGain = targetSidechainGain;

        const float size = (0.65f + 1.85f*room) * v[sizeTrim] * scale;
        const float diffusion = juce::jlimit(0.0f, 0.9f, 0.25f + 0.10f*room + v[diffusionTrim]);
        const float pre_delay = v[predelay] * 44.1f * scale;
        const float early_l = left.pre.tap(pre_delay), early_r = right.pre.tap(pre_delay);
        left.pre.push(dry_l); right.pre.push(dry_r);
        const float tail_releasing = target + 0.02f < wetMix ? 1.0f : 0.0f;
        constexpr float kFeedGain = 0.020f;
        const float feed_l = early_l * kFeedGain;
        const float feed_r = early_r * kFeedGain;
        const float feedback = juce::jlimit(0.0f, 0.98f, (0.55f + 0.38f*room) - 0.08f*tail_releasing + v[decay]);
        const float damp = juce::jlimit(0.0f, 0.85f, 0.40f - 0.20f*room + v[damping]);
        const float wet_l = left.roomReturn(0, feed_l, size, feedback, damp, diffusion, v[stereoOffset]) + early_l * v[early];
        const float wet_r = right.roomReturn(1, feed_r, size, feedback, damp, diffusion, v[stereoOffset]) + early_r * v[early];
        const float wet_mono = 0.5f * (wet_l + wet_r);
        const float wet_stereo = 0.5f * (wet_l - wet_r);
        float bass_late = juce::jlimit(0.0f, 0.3f, room * 2.5f);
        bass_late *= bass_late * (3 - 2*bass_late);
        const float mid_hp = left.high.run(wet_mono, c.high);
        float room_mid = mid_hp + (wet_mono - mid_hp) * bass_late * v[lowReturn];
        float room_side = right.high.run(wet_stereo, c.high);
        const float mid_lp = left.low.run(room_mid, c.low);
        const float side_lp = right.low.run(room_side, c.low);
        // LP always full (owner decision; deviates from the reference
        // room-macro blend, which bypassed the LP at Space = 100 %).
        room_mid = mid_lp;
        room_side = side_lp;
        const float wet_gain = room * 2.20f * (1 - 0.10f * tail_releasing);
        const bool roomOn = room > 0.00001f;
        const float spaceWetL = roomOn ? (room_mid + room_side)*wet_gain : 0.0f;
        const float spaceWetR = roomOn ? (room_mid - room_side)*wet_gain : 0.0f;
        // Coupled chorus follows the Dysergie-scaled direct signal; decoupled
        // chorus uses its full level. Both wet returns remain independent.
        const float chorusDryScale = v[dysergie] + (1.0f - v[dysergie]) * v[decoupled];
        const float tapL = dry_l * chorusDryScale + spaceWetL;
        const float tapR = dry_r * chorusDryScale + spaceWetR;
        float wetSignalL = bassWetL + spaceWetL;
        float wetSignalR = bassWetR + spaceWetR;

        left.history.push(tapL);
        right.history.push(tapR);
        const float lfoSineSample = lfoSine.processSample(0.0f);
        const float lfoCosineSample = lfoCosine.processSample(0.0f);
        const float amount = chorus;
        if (amount > 0.00001f)
        {
            const float depth = 264*chorus * v[chorusDepth];
            // Phase A/B offset each voice's LFO. Defaults 0/90 deg reproduce
            // the original fixed sin(phase)/cos(phase) quadrature.
            const float d1 = (662 + v[delayA]*44.1f
                               + depth * (lfoSineSample * std::cos(v[phaseA])
                                        + lfoCosineSample * std::sin(v[phaseA]))) * scale;
            const float d2 = (1014 + v[delayB]*44.1f
                               + depth * (lfoSineSample * std::cos(v[phaseB])
                                        + lfoCosineSample * std::sin(v[phaseB]))) * scale;
            const float readA = left.history.tap(d1 + 1.0f, false);
            const float readAR = right.history.tap(d1 + 1.0f, false);
            const float readB = left.history.tap(d2 + 1.0f, false);
            const float readBR = right.history.tap(d2 + 1.0f, false);
            // Advance each shared read head once after both chorus taps.
            (void) left.history.tap(d1 + 1.0f);
            (void) right.history.tap(d1 + 1.0f);
            const float va = 0.5f * (readA + readAR);
            const float vb = 0.5f * (readB + readBR);
            const float voice_side = 2.0f * chorusFilter.run(0.5f*(va - vb), c.side) * v[chorusReturn];
            wetSignalL += amount*voice_side;
            wetSignalR -= amount*voice_side;
        }
        else
        {
            (void) left.history.tap(1.0f);
            (void) right.history.tap(1.0f);
        }
        // Synergy is the master wet gain for every effect return; Dysergie
        // independently scales the unprocessed input path.
        float out_l = dryInputL * v[dysergie] + wetSignalL * wetMix;
        float out_r = dryInputR * v[dysergie] + wetSignalR * wetMix;
        const float maximum = fmaxf(fabsf(out_l), fabsf(out_r));
        if (wetMix > 0.00001f && chorus + bass + room > 0.00001f && maximum > 0.88f)
        {
            // Limiter toggle blends the gain reduction out over one block
            // (v[limiter] is block-interpolated), so switching never clicks.
            const float gain = soft_knee_limit(maximum, 0.95f, 1.06f) / maximum;
            const float applied = 1.0f + (gain - 1.0f) * v[limiter];
            out_l *= applied; out_r *= applied;
        }
        const float trim = v[output] * sidechainGain;
        dry_l = out_l * trim;
        dry_r = out_r * trim;
    }
};

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const auto safeSampleRate = sampleRate > 0 && finiteValue(sampleRate) ? sampleRate : 44100.0;
    const auto overallscale = safeSampleRate / 44100.0;
    engine = std::make_unique<Engine>();
    auto& e = *engine;
    e.scale = static_cast<float>(overallscale);
    e.sampleRate = static_cast<float>(safeSampleRate);
    e.lfoSine.initialise([](float phase) { return -std::sin(phase); });
    e.lfoCosine.initialise([](float phase) { return -std::cos(phase); });
    e.lfoSine.prepare({ safeSampleRate, 1, 1 });
    e.lfoCosine.prepare({ safeSampleRate, 1, 1 });
    e.left.prepare(e.scale, safeSampleRate);
    e.right.prepare(e.scale, safeSampleRate);
    e.chorusFilter.prepare(safeSampleRate, juce::dsp::StateVariableTPTFilterType::highpass);
    e.rise = e.timed(0.0004f);
    e.fall = e.timed(0.0008f);
    e.effectSpeed = e.timed(0.001f);
    e.fadeStep = 1.0f / (220.5f * e.scale);
    e.meterSpeed = -std::expm1(-4.60517f / (13230.0f * e.scale));
    reset();
}

void PluginProcessor::reset()
{
    if (!engine) return;
    auto& e = *engine;
    e.left.clear(); e.right.clear();
    e.chorusFilter.reset();
    e.lfoSine.reset(); e.lfoCosine.reset();
    e.bassEnv = 0;
    e.wetMix = e.bass = e.chorus = 0;
    e.room = 0.5f;
    e.level = e.signalHold = e.peakHold = 0;
    e.sidechainGain = 1.0f;
    e.previous = e.mapped(settings());
    e.filters = e.coefficients(e.previous);
    e.wet = e.previous[active];
    vu.store(0); detector.store(0); peak.store(0);
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& audio)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* in = getBus(true, 0);
    const auto* out = getBus(false, 0);
    // A host that hands over fewer channels than the main buses imply would
    // make getBusBuffer() read past the buffer's channel pointers; only then
    // is there nothing to render. A missing sidechain allocation is handled
    // below by leaving the key silent instead of muting the whole plugin.
    const bool shortMain = audio.getNumChannels()
                         < juce::jmax(getChannelCountOfBus(true, 0), getChannelCountOfBus(false, 0));
    if (!in || !out || !in->isEnabled() || !out->isEnabled() || !engine || shortMain)
    {
        audio.clear();
        return;
    }
    const int frames = audio.getNumSamples();
    if (frames == 0) return;
    auto main = getBusBuffer(audio, false, 0);
    auto* l = main.getWritePointer(0);
    auto* r = main.getNumChannels() > 1 ? main.getWritePointer(1) : nullptr;
    const T* keyL = nullptr;
    const T* keyR = nullptr;
    if (const auto* aux = getBus(true, 1); aux && aux->isEnabled()
        && audio.getNumChannels() >= getTotalNumInputChannels())
    {
        const auto key = getBusBuffer(audio, true, 1);
        keyL = key.getReadPointer(0);
        keyR = key.getReadPointer(key.getNumChannels() - 1);
    }
    auto& e = *engine;
    const auto next = e.mapped(settings());
    const auto end = e.coefficients(next);
    e.lfoSine.setFrequency(next[chorusRate]);
    e.lfoCosine.setFrequency(next[chorusRate]);
    const float inv = 1.0f / static_cast<float>(frames);
    const float dt = 1.0f / (44100.0f * e.scale);
    const auto advance = [&](float value, float target)
    {
        return value + juce::jlimit(-e.fadeStep, e.fadeStep, target - value);
    };
    for (int n = 0; n < frames; ++n)
    {
        const float t = static_cast<float>(n + 1) * inv;
        Values v = next;
        // The four game macros already have their own sample-wise smoothing.
        for (size_t i = 0; i < count; ++i)
            if (i != boost && i != space && i != chorusAmount && i != synergy && i != external && i != scDetector && i != active)
                v[i] = e.previous[i] + t * (next[i] - e.previous[i]);
        const Engine::Filters filters = [&]
        {
            const auto f = e.filters.towards(end, t);
            return Engine::Filters { f.bass, f.high, f.low, f.side };
        }();
        e.wet = advance(e.wet, next[active]);
        e.signalHold = juce::jmax(0.0f, e.signalHold - dt);
        e.peakHold = juce::jmax(0.0f, e.peakHold - dt);
        const T dryL = finiteValue(l[n]) ? l[n] : T{};
        const T dryR = r && finiteValue(r[n]) ? r[n] : dryL;
        float a = static_cast<float>(dryL) * v[input];
        float b = static_cast<float>(dryR) * v[input];
        float keySampleL = keyL ? static_cast<float>(keyL[n]) : 0.0f;
        float keySampleR = keyR ? static_cast<float>(keyR[n]) : 0.0f;
        if (!finiteValue(keySampleL)) keySampleL = 0.0f;
        if (!finiteValue(keySampleR)) keySampleR = 0.0f;
        if (!finiteValue(a)) a = 0;
        if (!finiteValue(b)) b = 0;
        e.process(a, b, keySampleL, keySampleR, v, filters);
        if (!r) a = b = 0.5f * (a + b);
        const bool transparent = e.wetMix == 0 && v[input] == 1 && v[output] == 1 && v[dysergie] == 1
                               && e.sidechainGain >= 1.0f - 1.0e-7f;
        const auto compare = [&](T original, float result, uint32_t& seed)
        {
            if (e.wet == 0.0f || transparent) return original;
            const auto processed = dither<T>(result, seed);
            if (e.wet == 1.0f) return processed;
            return static_cast<T>((1.0f - e.wet) * original + e.wet * processed);
        };
        const auto safetyGuard = [](T sample) noexcept
        {
            if (sample > T(2)) return T(2);
            if (sample < T(-2)) return T(-2);
            return sample >= T(-2) && sample <= T(2) ? sample : T{};
        };
        l[n] = safetyGuard(compare(dryL, a, e.fpdL));
        if (r) r[n] = safetyGuard(compare(dryR, b, e.fpdR));
        const float absL = std::abs(static_cast<float>(l[n]));
        const float absR = r ? std::abs(static_cast<float>(r[n])) : absL;
        if (juce::jmax(absL, absR) >= 1.0f) e.peakHold = 0.7f;
        e.level += (0.5f * (absL + absR) - e.level) * e.meterSpeed;
    }
    e.previous = next;
    e.filters = end;
    // Rectified stereo average, RMS-calibrated: a sine's RMS is pi/(2*sqrt(2))
    // times its rectified average, so 6.24604 puts a -18 dBFS RMS sine at
    // 0 VU (needle position 10^(-3/20)). Above 0 VU an exponential soft knee
    // replaces the hard clamp at +3 VU, so the needle approaches the end
    // stop asymptotically instead of freezing there (desaturation).
    const float scaled = e.level * 6.24604f;
    constexpr float zeroVu = 0.7079458f; // 10^(-3/20)
    const float needle = scaled <= zeroVu ? scaled
                                          : zeroVu + (1.0f - zeroVu) * (1.0f - std::exp(-(scaled - zeroVu) / (1.0f - zeroVu)));
    vu.store(juce::jlimit(0.0f, 1.0f, needle), std::memory_order_relaxed);
    detector.store(e.signalHold, std::memory_order_relaxed);
    peak.store(e.peakHold, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&) { render(audio); }
void PluginProcessor::processBlock(juce::AudioBuffer<double>& audio, juce::MidiBuffer&) { render(audio); }

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("xenokoieffect");
    for (auto* p : params) xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int bytes)
{
    if (data == nullptr || bytes <= 0) return;
    const auto xml = getXmlFromBinary(data, bytes);
    if (!xml || !xml->hasTagName("xenokoieffect")) return;
    for (auto* p : params)
    {
        if (p == nullptr || !xml->hasAttribute(p->paramID)) continue;
        const double value = xml->getDoubleAttribute(p->paramID);
        if (finiteValue(value)) p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
