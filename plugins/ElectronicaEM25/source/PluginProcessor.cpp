#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>

namespace
{
constexpr double kPi      = 3.14159265358979323846;
constexpr double kTwoPi   = 2.0 * kPi;
constexpr double kHalfPi  = 0.5 * kPi;

// Footage levels are mixed with this scale so "all registers up" stays sane.
// (Final output is still limited for safety.)
constexpr double kSectionScale = 0.10;

// Fixed STRINGS/ORGAN output LP (selector block / ShemaD). Gentle.
constexpr double kStringsOrganLpHz = 4500.0;

// Chorus (ShemaG) — fixed hardware effect (no panel control).
constexpr double kChorusRateHz     = 0.65;
constexpr double kChorusDelaySec   = 0.018;
constexpr double kChorusDepthSec   = 0.004;
constexpr double kChorusDry        = 0.75;
constexpr double kChorusWet        = 0.55;

// Master oscillator clamp (keeps divided taps below Nyquist region).
constexpr double kMaxMasterInc = 0.45;

// Master cycle wrap: divisible by all power-of-two divider ratios we use.
constexpr double kMasterCycleWrap = 65536.0;

constexpr const char* kStateTag = "ElectronicaEM25";

inline double polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0)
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

// Band-limited square: +1 for [0,0.5), -1 for [0.5,1), with polyBLEP edges.
inline double blepSquare(double phase, double inc) noexcept
{
    phase -= std::floor(phase);
    double v = (phase < 0.5) ? 1.0 : -1.0;
    v += polyBlep(phase, inc);
    double p2 = phase + 0.5;
    p2 -= std::floor(p2);
    v -= polyBlep(p2, inc);
    return v;
}

juce::AudioParameterFloatAttributes pctAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            auto t = text.trim();
            if (t.endsWithChar('%')) t = t.dropLastCharacters(1).trim();
            return t.getFloatValue() / 100.0f;
        });
}

juce::AudioParameterFloatAttributes timeAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v < 1.0f)
                return juce::String(juce::roundToInt(v * 1000.0f)) + " ms";
            return juce::String(v, 2) + " s";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            auto t = text.trim().toLowerCase();
            if (t.endsWith("ms")) return t.dropLastCharacters(2).trim().getFloatValue() * 0.001f;
            if (t.endsWith("s"))  return t.dropLastCharacters(1).trim().getFloatValue();
            return t.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes hzAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            auto t = text.trim().toLowerCase();
            if (t.endsWith("hz")) t = t.dropLastCharacters(2).trim();
            return t.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes semiAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            auto t = text.trim().toLowerCase();
            if (t.endsWith("st")) t = t.dropLastCharacters(2).trim();
            return t.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes centsAttrs()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v)) + " ct";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            auto t = text.trim().toLowerCase();
            if (t.endsWith("ct")) t = t.dropLastCharacters(2).trim();
            return t.getFloatValue();
        });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto pct  = pctAttrs();
    const auto time = timeAttrs();
    const auto hz   = hzAttrs();
    const auto semi = semiAttrs();
    const auto cents = centsAttrs();

    const auto levelRange = juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f);
    const auto envTimeRange = juce::NormalisableRange<float>(0.005f, 5.0f, 0.0f, 0.30f);
    const auto delayRange   = juce::NormalisableRange<float>(0.0f, 2.0f, 0.0f, 0.30f);
    const auto speedRange   = juce::NormalisableRange<float>(0.05f, 12.0f, 0.0f, 0.35f);
    const auto cutoffRange  = juce::NormalisableRange<float>(80.0f, 12000.0f, 0.0f, 0.30f);
    const auto tuneRange    = juce::NormalisableRange<float>(-50.0f, 50.0f, 0.0f);
    const auto semiRange    = juce::NormalisableRange<float>(-12.0f, 12.0f, 0.0f);
    const auto transTimeRange = juce::NormalisableRange<float>(0.005f, 2.0f, 0.0f, 0.30f);

    // ---- POWER ----
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "power", "Power", "|");
        auto on = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("pwr_on", 1), "Power", true);
        pPower = on.get();
        group->addChild(std::move(on));
        addParameterGroup(std::move(group));
    }

    // ---- TRANSPOSER (рис.5)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "transposer", "Transposer", "|");

        auto tune = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_tune", 1), "Tune (Stroj)", tuneRange, 0.0f, cents);
        auto timeP = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_time", 1), "Transposer Time", transTimeRange, 0.15f, time);
        auto interval = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_interval", 1), "Transposer Interval", semiRange, 0.0f, semi);
        auto volume = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_volume", 1), "Volume (Gromkost)", levelRange, 0.80f, pct);
        auto octave = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("trn_octave", 1), "Octave", false);
        auto transpose = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_transposer", 1), "Transposer", semiRange, 0.0f, semi);

        pTune = tune.get();
        pTime = timeP.get();
        pInterval = interval.get();
        pVolume = volume.get();
        pOctave = octave.get();
        pTranspose = transpose.get();

        group->addChild(std::move(tune));
        group->addChild(std::move(timeP));
        group->addChild(std::move(interval));
        group->addChild(std::move(volume));
        group->addChild(std::move(octave));
        group->addChild(std::move(transpose));
        addParameterGroup(std::move(group));
    }

    // ---- STRINGS (рис.2, §6.2.2)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "strings", "Strings", "|");
        auto env = std::make_unique<juce::AudioProcessorParameterGroup>(
            "strings.env", "Envelope", "|");
        auto regs = std::make_unique<juce::AudioProcessorParameterGroup>(
            "strings.reg", "Registers", "|");

        auto attack = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("str_attack", 1), "Strings Attack", envTimeRange, 0.12f, time);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("str_decay", 1), "Strings Decay", envTimeRange, 0.80f, time);
        auto tails = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("str_tails", 1), "Strings Tails (Spad)", true);

        pStrAttack = attack.get();
        pStrDecay = decay.get();
        pStrTails = tails.get();
        env->addChild(std::move(attack));
        env->addChild(std::move(decay));
        env->addChild(std::move(tails));

        const char* ids[5]   = { "str_16l", "str_8l", "str_4l", "str_8r", "str_4r" };
        const char* names[5] = {
            "Strings 16' L (Low half)", "Strings 8' L (Low half)", "Strings 4' L (Low half)",
            "Strings 8' R (High half)", "Strings 4' R (High half)"
        };
        const float defs[5] = { 0.0f, 0.90f, 0.50f, 0.70f, 0.35f };
        for (int i = 0; i < 5; ++i)
        {
            auto p = std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID(ids[i], 1), names[i], levelRange, defs[i], pct);
            pStrReg[static_cast<size_t>(i)] = p.get();
            regs->addChild(std::move(p));
        }

        group->addChild(std::move(env));
        group->addChild(std::move(regs));
        addParameterGroup(std::move(group));
    }

    // ---- ORGAN (рис.3, §6.2.2)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "organ", "Organ", "|");
        auto regs = std::make_unique<juce::AudioProcessorParameterGroup>(
            "organ.reg", "Registers", "|");

        const char* ids[7]   = { "org_16l", "org_8l", "org_4l", "org_2l", "org_8r", "org_4r", "org_2r" };
        const char* names[7] = {
            "Organ 16' L (Low half)", "Organ 8' L (Low half)", "Organ 4' L (Low half)", "Organ 2' L (Low half)",
            "Organ 8' R (High half)", "Organ 4' R (High half)", "Organ 2' R (High half)"
        };
        const float defs[7] = { 0.0f, 0.80f, 0.50f, 0.30f, 0.60f, 0.40f, 0.25f };
        for (int i = 0; i < 7; ++i)
        {
            auto p = std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID(ids[i], 1), names[i], levelRange, defs[i], pct);
            pOrgReg[static_cast<size_t>(i)] = p.get();
            regs->addChild(std::move(p));
        }

        group->addChild(std::move(regs));
        addParameterGroup(std::move(group));
    }

    // ---- SELECTOR (рис.4, §6.2.1)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "selector", "Selector", "|");

        auto sStr = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("sel_strings", 1), "Strings On", true);
        auto sOrg = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("sel_organ", 1), "Organ On", false);
        auto sWnd = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("sel_winds", 1), "Winds On", false);

        pSelStrings = sStr.get();
        pSelOrgan = sOrg.get();
        pSelWinds = sWnd.get();
        group->addChild(std::move(sStr));
        group->addChild(std::move(sOrg));
        group->addChild(std::move(sWnd));
        addParameterGroup(std::move(group));
    }

    // ---- WINDS / ДУХОВЫЕ (рис.1, §6.2.3)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds", "Winds", "|");

        auto vibGroup = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.vib", "Vibrato", "|");
        auto vibrato = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_vibrato", 1), "Vibrato Depth", levelRange, 0.35f, pct);
        pWndVibrato = vibrato.get();
        vibGroup->addChild(std::move(vibrato));
        group->addChild(std::move(vibGroup));

        auto regs = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.reg", "Registers", "|");
        const char* ids[5]   = { "wnd_16l", "wnd_8l", "wnd_4l", "wnd_8r", "wnd_4r" };
        const char* names[5] = {
            "Winds 16' L (Low half)", "Winds 8' L (Low half)", "Winds 4' L (Low half)",
            "Winds 8' R (High half)", "Winds 4' R (High half)"
        };
        const float defs[5] = { 0.50f, 0.70f, 0.40f, 0.60f, 0.30f };
        for (int i = 0; i < 5; ++i)
        {
            auto p = std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID(ids[i], 1), names[i], levelRange, defs[i], pct);
            pWndReg[static_cast<size_t>(i)] = p.get();
            regs->addChild(std::move(p));
        }
        group->addChild(std::move(regs));

        auto mod = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.mod", "Modulator", "|");
        auto speed = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_speed", 1), "Modulator Speed", speedRange, 4.5f, hz);
        auto delay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_delay", 1), "Modulator Delay", delayRange, 0.25f, time);
        pWndSpeed = speed.get();
        pWndDelay = delay.get();
        mod->addChild(std::move(speed));
        mod->addChild(std::move(delay));
        group->addChild(std::move(mod));

        auto env = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.env", "Envelope (A C P Z)", "|");
        auto attack = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_attack", 1), "Winds Attack (A)", envTimeRange, 0.03f, time);
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_decay", 1), "Winds Decay (C)", envTimeRange, 0.40f, time);
        auto sustain = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_sustain", 1), "Winds Sustain (P)", levelRange, 0.70f, pct);
        auto release = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_release", 1), "Winds Release (Z)", envTimeRange, 0.50f, time);
        auto mono = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("wnd_mono", 1), "Winds Mono Trigger", false);

        pWndAttack = attack.get();
        pWndDecay = decay.get();
        pWndSustain = sustain.get();
        pWndRelease = release.get();
        pWndMono = mono.get();
        env->addChild(std::move(attack));
        env->addChild(std::move(decay));
        env->addChild(std::move(sustain));
        env->addChild(std::move(release));
        env->addChild(std::move(mono));
        group->addChild(std::move(env));

        auto filter = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.filter", "Filter", "|");
        auto envAmt = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_env_amount", 1), "Filter Env Amount", levelRange, 0.55f, pct);
        auto modAmt = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_mod_amount", 1), "Filter Mod Amount", levelRange, 0.30f, pct);
        auto cutoff = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_cutoff", 1), "Filter Cutoff (Srez)", cutoffRange, 2400.0f,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int)
                {
                    if (v >= 1000.0f) return juce::String(v / 1000.0f, 2) + " kHz";
                    return juce::String(juce::roundToInt(v)) + " Hz";
                })
                .withValueFromStringFunction([](const juce::String& text)
                {
                    auto t = text.trim().toLowerCase();
                    if (t.endsWith("khz")) return t.dropLastCharacters(3).trim().getFloatValue() * 1000.0f;
                    if (t.endsWith("hz"))  return t.dropLastCharacters(2).trim().getFloatValue();
                    return t.getFloatValue();
                }));
        auto accent = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wnd_accent", 1), "Filter Accent", levelRange, 0.35f, pct);

        pWndEnvAmount = envAmt.get();
        pWndModAmount = modAmt.get();
        pWndCutoff = cutoff.get();
        pWndAccent = accent.get();
        filter->addChild(std::move(envAmt));
        filter->addChild(std::move(modAmt));
        filter->addChild(std::move(cutoff));
        filter->addChild(std::move(accent));
        group->addChild(std::move(filter));

        addParameterGroup(std::move(group));
    }
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    sampleRateHz = (sampleRate > 0.0) ? sampleRate : 44100.0;
    invSampleRate = 1.0 / sampleRateHz;

    // Master generator increments (C6..B6 pitch classes).
    for (int i = 0; i < 12; ++i)
    {
        const int note = kMasterOctaveBase + i;
        masterInc[static_cast<size_t>(i)] =
            440.0 * std::pow(2.0, static_cast<double>(note - 69) / 12.0) * invSampleRate;
    }

    // Fixed STRINGS/ORGAN LP (2-pole TPT) coefficients.
    const double g = std::tan(kPi * kStringsOrganLpHz * invSampleRate);
    const double k = 1.0 / 0.70710678;
    const double a1 = 1.0 / (1.0 + g * (g + k));
    strLpA1 = a1;
    strLpA2 = g * a1;
    strLpA3 = g * strLpA2;

    // Chorus buffer (power of two). Max delay = base + depth.
    const int minSamples = static_cast<int>(std::ceil((kChorusDelaySec + kChorusDepthSec) * sampleRateHz)) + 4;
    int size = 1;
    while (size < minSamples)
        size <<= 1;
    chorusBuf.assign(static_cast<size_t>(size), 0.0);
    chorusMask = size - 1;
    chorusPhaseInc = kChorusRateHz * invSampleRate;

    resetSynthState();
}

void PluginProcessor::releaseResources() {}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;

    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

double PluginProcessor::sanitize(double v) noexcept
{
    // Bit-level finite check (safe under /fp:fast, unlike std::isfinite).
    const auto bits = std::bit_cast<std::uint64_t>(v);
    const bool finite = (bits & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL;
    if (!finite)
        return 0.0;

    // Denormal/ultra-small noise guard (keeps CPU stable).
    if (std::abs(v) < 1.0e-30)
        return 0.0;
    return v;
}

double PluginProcessor::softLimit(double x) noexcept
{
    // Smooth symmetric saturation; linear near 0, bounded for large peaks.
    const double ax = std::abs(x);
    if (ax <= 1.0)
        return x;
    const double y = 1.0 + (ax - 1.0) * 0.25;
    // y in (1, inf) -> compress into (1, 2)
    const double compressed = 2.0 - (1.0 / y);
    return (x < 0.0) ? -compressed : compressed;
}

int PluginProcessor::countHeldKeys() const noexcept
{
    int n = 0;
    for (const auto& v : voices)
        if (v.active && v.keyDown)
            ++n;
    return n;
}

void PluginProcessor::startVoice(int note)
{
    if (note < kLowestNote || note > kHighestNote)
        return;

    const size_t idx = static_cast<size_t>(note - kLowestNote);

    // Ignore retrigger of an already-held key (no stuck duplicate).
    if (voices[idx].active && voices[idx].keyDown)
        return;

    const bool tailsOff = pStrTails->get(); // indicator lit => without layering
    if (tailsOff)
    {
        for (auto& v : voices)
        {
            if (v.active && !v.keyDown)
            {
                v.active = false;
                v.strEnv = 0.0;
                v.strStage = StrStage::idle;
            }
        }
    }

    const int previouslyHeld = countHeldKeys();

    auto& v = voices[idx];
    v.active = true;
    v.keyDown = true;
    v.wndRing = false;
    v.note = note;
    v.age = ++ageCounter;
    // Polyphonic per-voice string/organ envelope; restart attack from current level.
    v.strStage = StrStage::attack;

    heldCount = countHeldKeys();

    // WINDS envelope trigger (only when WINDS section is enabled):
    // mono => only when no keys were held before this press.
    // multi => on every key press.
    const bool windsEnabled = (pSelWinds != nullptr && pSelWinds->get());
    const bool monoTrigger = (pWndMono != nullptr && pWndMono->get());
    if (windsEnabled && ((!monoTrigger) || previouslyHeld == 0))
    {
        windsStage = WndStage::attack;
        lfoLevel = 0.0; // ЗАДЕРЖКА (LFO fade-in) restarts on trigger
    }
}

void PluginProcessor::releaseVoice(int note)
{
    if (note < 0)
    {
        // All notes off (negative sentinel).
        allNotesOff();
        return;
    }

    if (note < kLowestNote || note > kHighestNote)
        return;

    const size_t idx = static_cast<size_t>(note - kLowestNote);
    auto& v = voices[idx];
    if (!(v.active && v.keyDown))
        return;

    v.keyDown = false;
    v.wndRing = true;
    v.strStage = StrStage::release;

    heldCount = countHeldKeys();
    if (heldCount == 0)
    {
        // Last key released: winds envelope moves to release.
        if (windsStage != WndStage::release)
            windsStage = WndStage::release;
        pedalTarget = 0.0;
    }
    else
    {
        // Other keys are still held: only the final release should ring the winds tail.
        for (auto& ov : voices)
            ov.wndRing = false;
    }
}

void PluginProcessor::allNotesOff()
{
    for (auto& v : voices)
    {
        if (v.active && v.keyDown)
        {
            v.keyDown = false;
            v.wndRing = true;
            v.strStage = StrStage::release;
        }
    }
    heldCount = 0;
    if (windsStage != WndStage::release)
        windsStage = WndStage::release;
    pedalTarget = 0.0;
}

void PluginProcessor::handleMidiMessage(const juce::MidiMessage& message)
{
    if (message.isNoteOn())
        startVoice(message.getNoteNumber());
    else if (message.isNoteOff())
        releaseVoice(message.getNoteNumber());
    else if (message.isAllNotesOff() || message.isAllSoundOff())
        allNotesOff();
    else if (message.isController())
    {
        const int cc = message.getControllerNumber();
        if (cc == 64)
        {
            // Sustain pedal on real hardware is volume+transposer; in VST we map it
            // to transposer engagement only (ГРОМКОСТЬ is an on-panel control).
            pedalTarget = (message.getControllerValue() >= 64) ? 1.0 : 0.0;
        }
        else if (cc == 123 || cc == 120)
        {
            allNotesOff();
        }
    }
}

void PluginProcessor::resetSynthState()
{
    for (auto& v : voices)
        v = Voice {};

    ageCounter = 0;
    heldCount = 0;

    masterPhase.fill(0.0);
    masterCycles.fill(0.0);

    windsEnv = 0.0;
    windsStage = WndStage::sustain;

    lfoPhase = 0.0;
    lfoLevel = 0.0;

    pedalPos = 0.0;
    pedalTarget = 0.0;

    strLpIc1 = strLpIc2 = 0.0;
    vcfIc1 = vcfIc2 = 0.0;

    std::fill(chorusBuf.begin(), chorusBuf.end(), 0.0);
    chorusWrite = 0;
    chorusPhase = 0.0;

    // Snap smoothers to current parameter values.
    const double tune = static_cast<double>(pTune->get()) * 0.01; // cents -> semitones
    const double transpose = static_cast<double>(pTranspose->get());
    tuneSm.snap(tune);
    transposeSm.snap(transpose);
    volumeSm.snap(static_cast<double>(pVolume->get()));
    cutoffSm.snap(static_cast<double>(pWndCutoff->get()));
    speedSm.snap(static_cast<double>(pWndSpeed->get()));
    envAmtSm.snap(static_cast<double>(pWndEnvAmount->get()));
    modAmtSm.snap(static_cast<double>(pWndModAmount->get()));
    vibratoSm.snap(static_cast<double>(pWndVibrato->get()));

    for (int i = 0; i < 5; ++i)
    {
        strSm[static_cast<size_t>(i)].snap(static_cast<double>(pStrReg[static_cast<size_t>(i)]->get()));
        wndSm[static_cast<size_t>(i)].snap(static_cast<double>(pWndReg[static_cast<size_t>(i)]->get()));
    }
    for (int i = 0; i < 7; ++i)
        orgSm[static_cast<size_t>(i)].snap(static_cast<double>(pOrgReg[static_cast<size_t>(i)]->get()));
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    keyboardState.processNextMidiBuffer(midiMessages, 0, buffer.getNumSamples(), true);
    processAudio(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    keyboardState.processNextMidiBuffer(midiMessages, 0, buffer.getNumSamples(), true);
    processAudio(buffer, midiMessages);
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    buffer.clear();
    if (numSamples <= 0)
        return;

    auto* outBus = getBus(false, 0);
    if (outBus == nullptr || !outBus->isEnabled())
        return;

    auto mainOut = getBusBuffer(buffer, false, 0);
    const int numOutCh = mainOut.getNumChannels();
    if (numOutCh <= 0)
        return;

    SampleType* outL = mainOut.getWritePointer(0);
    SampleType* outR = (numOutCh > 1) ? mainOut.getWritePointer(1) : nullptr;

    const double sr = sampleRateHz;
    const double invSr = invSampleRate;
    const double invN = 1.0 / static_cast<double>(numSamples);

    // ---- Block targets (smoothed per-sample to avoid zipper noise).
    const double tuneTarget = static_cast<double>(pTune->get()) * 0.01; // cents -> semitones
    const double transposeTarget = static_cast<double>(pTranspose->get());
    tuneSm.target(tuneTarget, invN);
    transposeSm.target(transposeTarget, invN);
    volumeSm.target(static_cast<double>(pVolume->get()), invN);
    cutoffSm.target(static_cast<double>(pWndCutoff->get()), invN);
    speedSm.target(static_cast<double>(pWndSpeed->get()), invN);
    envAmtSm.target(static_cast<double>(pWndEnvAmount->get()), invN);
    modAmtSm.target(static_cast<double>(pWndModAmount->get()), invN);
    vibratoSm.target(static_cast<double>(pWndVibrato->get()), invN);

    for (int i = 0; i < 5; ++i)
    {
        const auto idx = static_cast<size_t>(i);
        strSm[idx].target(static_cast<double>(pStrReg[idx]->get()), invN);
        wndSm[idx].target(static_cast<double>(pWndReg[idx]->get()), invN);
    }
    for (int i = 0; i < 7; ++i)
    {
        const auto idx = static_cast<size_t>(i);
        orgSm[idx].target(static_cast<double>(pOrgReg[idx]->get()), invN);
    }

    const bool octaveUp = pOctave->get();
    const double intervalSemis = static_cast<double>(pInterval->get());
    const double transposerTimeSec = std::max(0.005, static_cast<double>(pTime->get()));
    const double pedalRamp = invSr / transposerTimeSec;

    const double strAtk = std::max(0.005, static_cast<double>(pStrAttack->get()));
    const double strDec = std::max(0.005, static_cast<double>(pStrDecay->get()));
    const double strAtkInc = invSr / strAtk;
    const double strRelInc = invSr / strDec;

    const double wndAtk = std::max(0.005, static_cast<double>(pWndAttack->get()));
    const double wndDec = std::max(0.005, static_cast<double>(pWndDecay->get()));
    const double wndRel = std::max(0.005, static_cast<double>(pWndRelease->get()));
    const double wndAtkInc = invSr / wndAtk;
    const double wndDecInc = invSr / wndDec;
    const double wndRelInc = invSr / wndRel;
    const double wndSustainLevel = juce::jlimit(0.0, 1.0, static_cast<double>(pWndSustain->get()));

    const double lfoDelaySec = std::max(0.005, static_cast<double>(pWndDelay->get()));
    const double lfoRamp = invSr / lfoDelaySec;

    const double gateStrings = pSelStrings->get() ? kSectionScale : 0.0;
    const double gateOrgan   = pSelOrgan->get()   ? kSectionScale : 0.0;
    const double gateWinds   = pSelWinds->get()   ? kSectionScale : 0.0;

    const double accent = juce::jlimit(0.0, 1.0, static_cast<double>(pWndAccent->get()));
    const double vcfK = 1.0 / (0.70710678 + 6.0 * accent);

    const bool chorusReady = (chorusBuf.size() > 0 && chorusMask > 0);
    const double chBaseS  = kChorusDelaySec * sr;
    const double chDepthS = kChorusDepthSec * sr;

    auto midiIt = midiMessages.begin();
    const auto midiEnd = midiMessages.end();

    for (int sample = 0; sample < numSamples; ++sample)
    {
        while (midiIt != midiEnd && static_cast<int>((*midiIt).samplePosition) <= sample)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        // ---- Smooth per-sample controls (tick once).
        tuneSm.tick();
        transposeSm.tick();
        volumeSm.tick();
        cutoffSm.tick();
        speedSm.tick();
        envAmtSm.tick();
        modAmtSm.tick();
        vibratoSm.tick();
        for (auto& s : strSm) s.tick();
        for (auto& s : orgSm) s.tick();
        for (auto& s : wndSm) s.tick();

        // ---- LFO / modulator (one generator; depth to pitch = ВИБРАТО, to filter = МОДУЛЯТОР amount).
        lfoPhase += speedSm.cur * invSr;
        lfoPhase -= std::floor(lfoPhase);
        const double lfoSin = std::sin(lfoPhase * kTwoPi);
        const bool windsOn = (pSelWinds != nullptr && pSelWinds->get());
        const double lfoTarget = (windsOn && (heldCount > 0 || windsEnv > 0.0001)) ? 1.0 : 0.0;
        lfoLevel += juce::jlimit(-lfoRamp, lfoRamp, lfoTarget - lfoLevel);
        lfoLevel = sanitize(lfoLevel);
        const double lfoOut = lfoSin * lfoLevel;

        // ---- Transposer glide (pedal/CC64 moves pedalPos toward target; interval sets range).
        pedalPos += juce::jlimit(-pedalRamp, pedalRamp, pedalTarget - pedalPos);
        pedalPos = sanitize(pedalPos);

        const double vibratoSemis = vibratoSm.cur * 1.2; // modest max depth
        const double globalSemis = tuneSm.cur
                                 + transposeSm.cur
                                 + (octaveUp ? 12.0 : 0.0)
                                 + pedalPos * intervalSemis
                                 + lfoOut * vibratoSemis;
        const double pitchRatio = std::exp2(globalSemis / 12.0);

        // ---- Advance master generator (ShemaH) for all 12 pitch classes.
        for (int pc = 0; pc < 12; ++pc)
        {
            const auto p = static_cast<size_t>(pc);
            double inc = masterInc[p] * pitchRatio;
            if (inc < 0.0) inc = 0.0;
            if (inc > kMaxMasterInc) inc = kMaxMasterInc;

            masterPhase[p] += inc;
            if (masterPhase[p] >= 1.0)
            {
                const double wrapped = std::floor(masterPhase[p]);
                masterPhase[p] -= wrapped;
                masterCycles[p] += wrapped;
                if (masterCycles[p] >= kMasterCycleWrap)
                    masterCycles[p] = std::fmod(masterCycles[p], kMasterCycleWrap);
            }
        }

        // ---- Shared WINDS envelope (ShemaE).
        if (windsStage == WndStage::attack)
        {
            windsEnv += wndAtkInc;
            if (windsEnv >= 1.0)
            {
                windsEnv = 1.0;
                windsStage = WndStage::decay;
            }
        }
        else if (windsStage == WndStage::decay)
        {
            windsEnv -= wndDecInc;
            if (windsEnv <= wndSustainLevel)
            {
                windsEnv = wndSustainLevel;
                windsStage = WndStage::sustain;
            }
        }
        else if (windsStage == WndStage::release)
        {
            windsEnv -= wndRelInc;
            if (windsEnv <= 0.0)
            {
                windsEnv = 0.0;
                // Stay released/idle at zero; next trigger will move to attack.
            }
        }
        else // sustain
        {
            // Hold at sustain level (or 0 if never triggered).
            if (windsEnv > wndSustainLevel)
            {
                windsEnv -= wndDecInc;
                if (windsEnv < wndSustainLevel) windsEnv = wndSustainLevel;
            }
            // If envelope was at 0 (idle), keep it there.
        }

        windsEnv = juce::jlimit(0.0, 1.0, sanitize(windsEnv));

        // ---- Sum voices.
        double strSum = 0.0;
        double orgSum = 0.0;
        double wndSum = 0.0;

        const bool windsReleasing = (windsStage == WndStage::release);

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            // STRINGS/ORGAN per-voice envelope (polyphonic, §6.2.2).
            if (v.strStage == StrStage::attack)
            {
                v.strEnv += strAtkInc;
                if (v.strEnv >= 1.0)
                {
                    v.strEnv = 1.0;
                    v.strStage = StrStage::sustain;
                }
            }
            else if (v.strStage == StrStage::release)
            {
                v.strEnv -= strRelInc;
                if (v.strEnv <= 0.0)
                {
                    v.strEnv = 0.0;
                    v.strStage = StrStage::idle;
                }
            }

            // Divider taps from the master generator (ShemaA/B).
            // keyDown = number of octaves the key sits below the master top octave.
            const int pc = ((v.note % 12) + 12) % 12;
            const int keyOctave    = v.note / 12;
            const int masterOctave = kMasterOctaveBase / 12;
            const int keyDown      = masterOctave - keyOctave;

            const auto pIdx = static_cast<size_t>(pc);
            const double masterPh  = masterPhase[pIdx];
            const double masterCyc = masterCycles[pIdx];
            double masterFreqInc = masterInc[pIdx] * pitchRatio;
            if (masterFreqInc < 0.0) masterFreqInc = 0.0;
            if (masterFreqInc > kMaxMasterInc) masterFreqInc = kMaxMasterInc;

            auto dividedSquare = [&](int octavesBelowMaster) -> double
            {
                // Guard: above master or absurd division.
                if (octavesBelowMaster < 0 || octavesBelowMaster > 10)
                    return 0.0;

                const int divInt = 1 << octavesBelowMaster; // power of two
                const double div = static_cast<double>(divInt);
                double inc = masterFreqInc / div;
                if (inc < 1.0e-9) inc = 1.0e-9;
                if (inc > kMaxMasterInc) inc = kMaxMasterInc;

                // Phase within the divided cycle. masterCyc is wrapped at 65536
                // (multiple of all used dividers) so this stays exact.
                const double cycles = masterCyc + masterPh;
                const double phase  = std::fmod(cycles / div, 1.0);
                return blepSquare(phase, inc);
            };

            // 8' is the key pitch; 16' one octave lower; 4' one higher; 2' two higher.
            const double f8  = dividedSquare(keyDown);
            const double f16 = dividedSquare(keyDown + 1);
            const double f4  = dividedSquare(keyDown - 1);
            const double f2  = dividedSquare(keyDown - 2);

            const bool isLeftHalf = (v.note < kSplitNote);

            // STRINGS + ORGAN (share envelope, §6.2.2). Footage levels depend on keyboard half.
            if (v.strEnv > 0.0)
            {
                if (isLeftHalf)
                {
                    // STRINGS left: 16', 8', 4'
                    strSum += v.strEnv * (f16 * strSm[0].cur
                                        + f8  * strSm[1].cur
                                        + f4  * strSm[2].cur);
                    // ORGAN left: 16', 8', 4', 2'
                    orgSum += v.strEnv * (f16 * orgSm[0].cur
                                        + f8  * orgSm[1].cur
                                        + f4  * orgSm[2].cur
                                        + f2  * orgSm[3].cur);
                }
                else
                {
                    // STRINGS right: 8', 4'
                    strSum += v.strEnv * (f8 * strSm[3].cur
                                        + f4 * strSm[4].cur);
                    // ORGAN right: 8', 4', 2'
                    orgSum += v.strEnv * (f8 * orgSm[4].cur
                                        + f4 * orgSm[5].cur
                                        + f2 * orgSm[6].cur);
                }
            }

            // WINDS: oscillator present while key is down, or during the shared release tail.
            const bool wndActive = v.keyDown || (v.wndRing && windsReleasing && windsEnv > 0.0);
            if (wndActive)
            {
                if (isLeftHalf)
                {
                    wndSum += f16 * wndSm[0].cur
                            + f8  * wndSm[1].cur
                            + f4  * wndSm[2].cur;
                }
                else
                {
                    wndSum += f8 * wndSm[3].cur
                            + f4 * wndSm[4].cur;
                }
            }

            // Deactivate voice when fully idle.
            if (!v.keyDown && v.strStage == StrStage::idle && v.strEnv <= 0.0
                && !(v.wndRing && windsReleasing && windsEnv > 0.0))
            {
                v.active = false;
                v.wndRing = false;
            }
        }

        // Apply section gates (SELECTOR).
        strSum *= gateStrings;
        orgSum *= gateOrgan;
        wndSum *= gateWinds;

        // Apply shared WINDS amplitude envelope (ADSR).
        wndSum *= windsEnv;

        // ---- STRINGS/ORGAN fixed lowpass (selector block).
        const double soIn = strSum + orgSum;
        const double slV3 = soIn - strLpIc2;
        const double slV1 = strLpA1 * strLpIc1 + strLpA2 * slV3;
        const double slV2 = strLpIc2 + strLpA2 * strLpIc1 + strLpA3 * slV3;
        strLpIc1 = 2.0 * slV1 - strLpIc1;
        strLpIc2 = 2.0 * slV2 - strLpIc2;
        double stringsOrganOut = slV2;

        // ---- WINDS filter (TPT SVF lowpass), modulated by envelope + LFO.
        const double cutoffHz = juce::jlimit(80.0, std::min(18000.0, sr * 0.45), cutoffSm.cur);
        const double envMod = windsEnv * 4.0 * juce::jlimit(0.0, 1.0, envAmtSm.cur);
        const double lfoMod = lfoOut * 2.0 * juce::jlimit(0.0, 1.0, modAmtSm.cur);
        const double modulatedHz = juce::jlimit(30.0, sr * 0.45, cutoffHz * std::exp2(envMod + lfoMod));
        const double wg = std::tan(kPi * modulatedHz * invSr);
        const double wa1 = 1.0 / (1.0 + wg * (wg + vcfK));
        const double wa2 = wg * wa1;
        const double wa3 = wg * wa2;
        const double wv3 = wndSum - vcfIc2;
        const double wv1 = wa1 * vcfIc1 + wa2 * wv3;
        const double wv2 = vcfIc2 + wa2 * vcfIc1 + wa3 * wv3;
        vcfIc1 = 2.0 * wv1 - vcfIc1;
        vcfIc2 = 2.0 * wv2 - vcfIc2;
        double windsOut = wv2;

        // Sanitize filter states (safety).
        strLpIc1 = sanitize(strLpIc1); strLpIc2 = sanitize(strLpIc2);
        vcfIc1 = sanitize(vcfIc1);     vcfIc2 = sanitize(vcfIc2);
        stringsOrganOut = sanitize(stringsOrganOut);
        windsOut = sanitize(windsOut);

        const double dryMix = stringsOrganOut + windsOut;

        // ---- Chorus (ShemaG) fixed effect.
        double wetL = dryMix;
        double wetR = dryMix;
        if (chorusReady)
        {
            const size_t wIdx = static_cast<size_t>(chorusWrite) & static_cast<size_t>(chorusMask);
            chorusBuf[wIdx] = dryMix;

            chorusPhase += chorusPhaseInc;
            chorusPhase -= std::floor(chorusPhase);
            const double lfo = std::sin(chorusPhase * kTwoPi);
            const double lfoR = std::sin(chorusPhase * kTwoPi + kHalfPi);

            auto readDelay = [&](double delaySamples) -> double
            {
                double readPos = static_cast<double>(chorusWrite) - delaySamples;
                const double bufSize = static_cast<double>(chorusMask + 1);
                readPos -= std::floor(readPos / bufSize) * bufSize; // wrap into [0, bufSize)
                const int i0 = static_cast<int>(readPos) & chorusMask;
                const int i1 = (i0 + 1) & chorusMask;
                const double frac = readPos - std::floor(readPos);
                return chorusBuf[static_cast<size_t>(i0)]
                     + frac * (chorusBuf[static_cast<size_t>(i1)] - chorusBuf[static_cast<size_t>(i0)]);
            };

            const double dL = juce::jlimit(1.0, static_cast<double>(chorusMask - 2), chBaseS + chDepthS * lfo);
            const double dR = juce::jlimit(1.0, static_cast<double>(chorusMask - 2), chBaseS + chDepthS * lfoR);
            wetL = readDelay(dL);
            wetR = readDelay(dR);

            chorusWrite = (chorusWrite + 1) & chorusMask;
        }

        double outSampleL = dryMix * kChorusDry + wetL * kChorusWet;
        double outSampleR = dryMix * kChorusDry + wetR * kChorusWet;

        // ---- Master volume (ГРОМКОСТЬ) and power (СЕТЬ).
        const double power = (pPower != nullptr && pPower->get()) ? 1.0 : 0.0;
        const double vol = juce::jlimit(0.0, 1.0, volumeSm.cur) * power;
        outSampleL *= vol;
        outSampleR *= vol;

        outSampleL = softLimit(sanitize(outSampleL));
        outSampleR = softLimit(sanitize(outSampleR));

        // Final hard safety bound (prevents extreme host spikes).
        outSampleL = juce::jlimit(-2.0, 2.0, outSampleL);
        outSampleR = juce::jlimit(-2.0, 2.0, outSampleR);

        outL[sample] = static_cast<SampleType>(outSampleL);
        if (outR != nullptr)
            outR[sample] = static_cast<SampleType>(outSampleR);
    }

    // Drain any MIDI events after the block end.
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new PluginEditor(*this);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::producesMidi() const
{
    return false;
}

bool PluginProcessor::isMidiEffect() const
{
    return false;
}

double PluginProcessor::getTailLengthSeconds() const
{
    // Winds release can be long; chorus adds a small tail.
    return 6.0;
}

int PluginProcessor::getNumPrograms()
{
    return 1;
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram(int index)
{
    juce::ignoreUnused(index);
}

const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>(kStateTag);
    for (auto* param : getParameters())
    {
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(p->paramID, static_cast<double>(p->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(kStateTag))
        return;

    for (auto* param : getParameters())
    {
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
        {
            if (xml->hasAttribute(p->paramID))
            {
                const float v = static_cast<float>(xml->getDoubleAttribute(p->paramID));
                p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
            }
        }
    }

    // Keep DSP state consistent with restored parameters.
    resetSynthState();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
