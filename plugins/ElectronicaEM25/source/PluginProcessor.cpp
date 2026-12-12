#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ButtonParameter.h"
#include "FaderParameter.h"
#include "HorizontalFaderParameter.h"
#include <algorithm>
#include <cmath>

namespace
{
// Per voice/register contribution scaling: keeps worst-case peaks (all drawbars
// up, 16 keys) near unity before the ГРОМКОСТЬ control.
constexpr double kSectionScale = 0.08;
constexpr double kFixedLpHz = 3200.0;      // selector output filter
constexpr double kChorusBaseDelay = 0.016; // s
constexpr double kChorusDepth = 0.004;     // s
constexpr double kChorusRate = 0.65;       // Hz (fixed hardware LFO)
constexpr double kChorusDry = 0.75;
constexpr double kChorusWet = 0.60;
constexpr double kMaxPhaseInc = 0.45;      // keep dividers below Nyquist

const char* kStateTag = "ElectronicaEM25";

// polyBLEP residual: band-limits the square edges of the divider outputs.
// t is the normalised phase [0,1), dt the phase increment of THIS square.
inline double polyBlep(double t, double dt)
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

// One band-limited square from a normalised phase.
// A square is +1 over [0,0.5) and -1 over [0.5,1), with a falling edge at 0 and
// a rising edge at 0.5; the BLEP corrections restore the missing high harmonics
// without aliasing.
inline double blepSquare(double phase, double inc)
{
    double sq = phase < 0.5 ? 1.0 : -1.0;
    phase = phase - std::floor(phase);
    // falling edge at phase == 0
    sq += polyBlep(phase, inc);
    // rising edge at phase == 0.5
    double p2 = phase - 0.5;
    if (p2 < 0.0)
        p2 += 1.0;
    sq -= polyBlep(p2, inc);
    return sq;
}

juce::AudioParameterFloatAttributes makePctAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes makeTimeAttributes()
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
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("ms"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue() * 0.001f;
            if (trimmed.endsWithIgnoreCase("s"))
                return trimmed.dropLastCharacters(1).trim().getFloatValue();
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes makeHzAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 1) + " kHz";
            return juce::String(juce::roundToInt(v)) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("kHz"))
                return trimmed.dropLastCharacters(3).trim().getFloatValue() * 1000.0f;
            if (trimmed.endsWithIgnoreCase("Hz"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes makeSemiAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 1) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("st"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            return trimmed.getFloatValue();
        });
}

juce::AudioParameterFloatAttributes makeCentsAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v)) + " ct";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("ct"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            return trimmed.getFloatValue();
        });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto levelRange = juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f);
    const auto envTimeRange = juce::NormalisableRange<float>(0.005f, 5.0f, 0.0f, 0.3f);
    const auto lfoDelayRange = juce::NormalisableRange<float>(0.0f, 2.0f, 0.0f, 0.3f);
    const auto pedalTimeRange = juce::NormalisableRange<float>(0.005f, 2.0f, 0.0f, 0.3f);
    const auto speedRange = juce::NormalisableRange<float>(0.05f, 12.0f, 0.0f, 0.4f);
    const auto cutoffRange = juce::NormalisableRange<float>(80.0f, 12000.0f, 0.0f, 0.3f);
    const auto semiRange = juce::NormalisableRange<float>(-12.0f, 12.0f, 0.0f);
    const auto tuneRange = juce::NormalisableRange<float>(-50.0f, 50.0f, 0.0f);

    const auto pctAttrs = makePctAttributes();
    const auto timeAttrs = makeTimeAttributes();
    const auto hzAttrs = makeHzAttributes();
    const auto semiAttrs = makeSemiAttributes();
    const auto centsAttrs = makeCentsAttributes();

    // ---- TRANSPOSER column (leftmost, as on the hardware panel) ----
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "transposer", "Transposer", "|");
        auto shape = std::make_unique<juce::AudioProcessorParameterGroup>(
            "transposer.shape", "Shape", "|");

        auto tune = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_tune", 1), "Transposer Tune", tuneRange, 0.0f, centsAttrs);
        auto time = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_time", 1), "Transposer Time", pedalTimeRange, 0.15f, timeAttrs);
        auto interval = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_interval", 1), "Transposer Interval", semiRange, 0.0f, semiAttrs);

        pTune = tune.get();
        pTime = time.get();
        pInterval = interval.get();
        shape->addChild(std::move(tune));
        shape->addChild(std::move(time));
        shape->addChild(std::move(interval));
        group->addChild(std::move(shape));

        // ris. 5: horizontal TRANSPOSER slide potentiometer.
        auto pitch = std::make_unique<HorizontalFaderParameter>(
            juce::ParameterID("trn_pitch", 1), "Transposer", semiRange, 0.0f, semiAttrs);
        pPitch = pitch.get();

        // ris. 5: OCTAVE pushbutton with indicator.
        auto octave = std::make_unique<ButtonParameter>(
            juce::ParameterID("trn_octave", 1), "Transposer Octave", false);
        pOctave = octave.get();

        auto volume = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("trn_volume", 1), "Transposer Volume", levelRange, 0.8f, pctAttrs);
        pVolume = volume.get();

        auto mainGrp = std::make_unique<juce::AudioProcessorParameterGroup>(
            "transposer.main", "Main", "|");
        mainGrp->addChild(std::move(volume));
        mainGrp->addChild(std::move(octave));
        group->addChild(std::move(mainGrp));
        group->addChild(std::move(pitch));

        addParameterGroup(std::move(group));
    }

    // ---- STRINGS column (ris. 2: attack/decay faders + tails button + register faders) ----
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "strings", "Strings", "|");
        auto env = std::make_unique<juce::AudioProcessorParameterGroup>(
            "strings.env", "Envelope", "|");
        auto reg = std::make_unique<juce::AudioProcessorParameterGroup>(
            "strings.reg", "Registers", "|");

        const char* strIds[5] = { "str_16l", "str_8l", "str_4l", "str_8r", "str_4r" };
        const char* strNames[5] = {
            "Strings 16' Left", "Strings 8' Left", "Strings 4' Left",
            "Strings 8' Right", "Strings 4' Right"
        };
        const float strDefaults[5] = { 0.0f, 0.9f, 0.5f, 0.7f, 0.35f };
        for (int i = 0; i < 5; ++i)
        {
            auto p = std::make_unique<FaderParameter>(
                juce::ParameterID(strIds[i], 1), strNames[i], levelRange, strDefaults[i], pctAttrs);
            pStrLvl[static_cast<size_t>(i)] = p.get();
            reg->addChild(std::move(p));
        }

        auto attack = std::make_unique<FaderParameter>(
            juce::ParameterID("str_attack", 1), "Strings Attack", envTimeRange, 0.12f, timeAttrs);
        pStrAttack = attack.get();
        env->addChild(std::move(attack));

        auto decay = std::make_unique<FaderParameter>(
            juce::ParameterID("str_decay", 1), "Strings Decay", envTimeRange, 0.8f, timeAttrs);
        pStrDecay = decay.get();
        env->addChild(std::move(decay));

        auto tails = std::make_unique<ButtonParameter>(
            juce::ParameterID("str_tails", 1), "Strings Tails", true);
        pTails = tails.get();
        env->addChild(std::move(tails));

        group->addChild(std::move(env));
        group->addChild(std::move(reg));

        addParameterGroup(std::move(group));
    }

    // ---- ORGAN column ----
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "organ", "Organ", "|");
        auto reg = std::make_unique<juce::AudioProcessorParameterGroup>(
            "organ.reg", "Registers", "|");

        const char* orgIds[7] = {
            "org_16l", "org_8l", "org_4l", "org_2l", "org_8r", "org_4r", "org_2r"
        };
        const char* orgNames[7] = {
            "Organ 16' Left", "Organ 8' Left", "Organ 4' Left", "Organ 2' Left",
            "Organ 8' Right", "Organ 4' Right", "Organ 2' Right"
        };
        const float orgDefaults[7] = { 0.0f, 0.8f, 0.5f, 0.3f, 0.6f, 0.4f, 0.25f };
        for (int i = 0; i < 7; ++i)
        {
            auto p = std::make_unique<FaderParameter>(
                juce::ParameterID(orgIds[i], 1), orgNames[i], levelRange, orgDefaults[i], pctAttrs);
            pOrgLvl[static_cast<size_t>(i)] = p.get();
            reg->addChild(std::move(p));
        }
        group->addChild(std::move(reg));

        addParameterGroup(std::move(group));
    }

    // ---- SELECTOR column (section enable buttons) ----
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "selector", "Selector", "|");
        auto sections = std::make_unique<juce::AudioProcessorParameterGroup>(
            "selector.sections", "Sections", "|");

        // ris. 4: three pushbuttons with section indicators.
        auto selStr = std::make_unique<ButtonParameter>(
            juce::ParameterID("sel_strings", 1), "Strings On", true);
        auto selOrg = std::make_unique<ButtonParameter>(
            juce::ParameterID("sel_organ", 1), "Organ On", false);
        auto selWnd = std::make_unique<ButtonParameter>(
            juce::ParameterID("sel_winds", 1), "Winds On", false);

        pSelStrings = selStr.get();
        pSelOrgan = selOrg.get();
        pSelWinds = selWnd.get();
        sections->addChild(std::move(selStr));
        sections->addChild(std::move(selOrg));
        sections->addChild(std::move(selWnd));
        group->addChild(std::move(sections));

        addParameterGroup(std::move(group));
    }

    // ---- WINDS column (ris. 1 / manual 6.2.3: 16 faders, rows in the manual's
    //      enumeration order — VIBRATO, registers, MODULATOR, ENVELOPE + poly/mono
    //      switch after the 12th fader, then FILTER) ----
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds", "Winds", "|");

        auto vib = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.vib", "Vibrato", "|");
        auto vibrato = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_vibrato", 1), "Winds Vibrato", levelRange, 0.35f, pctAttrs);
        pVibrato = vibrato.get();
        vib->addChild(std::move(vibrato));
        group->addChild(std::move(vib));

        auto reg = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.reg", "Registers", "|");
        const char* wndIds[5] = { "wnd_16l", "wnd_8l", "wnd_4l", "wnd_8r", "wnd_4r" };
        const char* wndNames[5] = {
            "Winds 16' Left", "Winds 8' Left", "Winds 4' Left",
            "Winds 8' Right", "Winds 4' Right"
        };
        const float wndDefaults[5] = { 0.5f, 0.7f, 0.4f, 0.6f, 0.3f };
        for (int i = 0; i < 5; ++i)
        {
            auto p = std::make_unique<FaderParameter>(
                juce::ParameterID(wndIds[i], 1), wndNames[i], levelRange, wndDefaults[i], pctAttrs);
            pWndLvl[static_cast<size_t>(i)] = p.get();
            reg->addChild(std::move(p));
        }
        group->addChild(std::move(reg));

        auto lfo = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.lfo", "Modulator", "|");
        auto speed = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_speed", 1), "Winds Speed", speedRange, 4.5f, hzAttrs);
        auto delay = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_delay", 1), "Winds Delay", lfoDelayRange, 0.25f, timeAttrs);
        pSpeed = speed.get();
        pDelay = delay.get();
        lfo->addChild(std::move(speed));
        lfo->addChild(std::move(delay));
        group->addChild(std::move(lfo));

        auto env = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.env", "Envelope", "|");
        auto attack = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_attack", 1), "Winds Attack", envTimeRange, 0.03f, timeAttrs);
        auto decay = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_decay", 1), "Winds Decay", envTimeRange, 0.4f, timeAttrs);
        auto sustain = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_sustain", 1), "Winds Sustain", levelRange, 0.7f, pctAttrs);
        auto release = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_release", 1), "Winds Release", envTimeRange, 0.5f, timeAttrs);
        pWndAttack = attack.get();
        pWndDecay = decay.get();
        pWndSustain = sustain.get();
        pWndRelease = release.get();
        env->addChild(std::move(attack));
        env->addChild(std::move(decay));
        env->addChild(std::move(sustain));
        env->addChild(std::move(release));

        // ris. 1: the poly/mono trigger switch sits after the 12th fader, at the
        // end of the envelope group (manual 6.2.3, item 4).
        auto mono = std::make_unique<ButtonParameter>(
            juce::ParameterID("wnd_mono", 1), "Winds Mono", false);
        pWndMono = mono.get();
        env->addChild(std::move(mono));
        group->addChild(std::move(env));

        auto filter = std::make_unique<juce::AudioProcessorParameterGroup>(
            "winds.filter", "Filter", "|");
        auto envAmount = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_env", 1), "Winds Env Amount", levelRange, 0.55f, pctAttrs);
        auto modAmount = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_mod", 1), "Winds Modulator", levelRange, 0.3f, pctAttrs);
        auto cutoff = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_cutoff", 1), "Winds Cutoff", cutoffRange, 2400.0f, hzAttrs);
        auto accent = std::make_unique<FaderParameter>(
            juce::ParameterID("wnd_accent", 1), "Winds Accent", levelRange, 0.35f, pctAttrs);
        pEnvAmount = envAmount.get();
        pModAmount = modAmount.get();
        pCutoff = cutoff.get();
        pAccent = accent.get();
        filter->addChild(std::move(envAmount));
        filter->addChild(std::move(modAmount));
        filter->addChild(std::move(cutoff));
        filter->addChild(std::move(accent));
        group->addChild(std::move(filter));

        addParameterGroup(std::move(group));
    }

    resetSynthState();
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    invSampleRate = 1.0 / currentSampleRate;

    // Chorus delay line: power-of-two, allocated here (never on the audio thread).
    int size = 1;
    while (size < static_cast<int>(currentSampleRate * 0.03) + 8)
        size <<= 1;
    chorusBuffer.assign(static_cast<size_t>(size), 0.0);
    chorusMask = size - 1;
    chorusWrite = 0;
    chorusPhaseInc = kChorusRate * invSampleRate;

    // Fixed selector output filter coefficients.
    const double g = std::tan(juce::MathConstants<double>::pi * kFixedLpHz * invSampleRate);
    const double k = 1.0 / 0.7071;
    slpA1 = 1.0 / (1.0 + g * (g + k));
    slpA2 = g * slpA1;
    slpA3 = g * slpA2;

    // Top-octave generator: one oscillator per semitone at the top of the range.
    for (int i = 0; i < 12; ++i)
    {
        const int note = kMasterOctaveBase + i;
        masterInc[static_cast<size_t>(i)] =
            440.0 * std::pow(2.0, static_cast<double>(note - 69) / 12.0) * invSampleRate;
        masterPhase[static_cast<size_t>(i)] = 0.0;
    }

    // Airwindows-style xorshift32 seeds (setup, not the audio thread).
    fpdL = static_cast<uint32_t>(juce::Random::getSystemRandom().nextInt()) | 1u;
    fpdR = static_cast<uint32_t>(juce::Random::getSystemRandom().nextInt()) | 1u;

    resetSynthState();
}

void PluginProcessor::releaseResources() {}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;

    const auto& outSet = layouts.getMainOutputChannelSet();
    return outSet == juce::AudioChannelSet::mono() || outSet == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

int PluginProcessor::countHeldKeys() const
{
    int held = 0;
    for (const auto& v : voices)
        if (v.active && v.keyDown)
            ++held;
    return held;
}

void PluginProcessor::startVoice(int note)
{
    // A held key cannot retrigger without being released first.
    for (const auto& candidate : voices)
        if (candidate.active && candidate.keyDown && candidate.note == note)
            return;

    // СПАД lamp on = "без наслоения": the new attack clears the tails that are
    // still decaying, so releasing notes never layer under a held chord.
    if (pTails->get())
        for (auto& candidate : voices)
            if (candidate.active && !candidate.keyDown && candidate.strEnv > 0.0)
            {
                candidate.strEnv = 0.0;
                candidate.strStage = strIdle;
            }

    Voice* v = nullptr;

    // Reuse the same note while its release is still ringing.
    for (auto& candidate : voices)
        if (candidate.active && !candidate.keyDown && candidate.note == note)
        {
            v = &candidate;
            break;
        }

    if (v == nullptr)
        for (auto& candidate : voices)
            if (!candidate.active)
            {
                v = &candidate;
                break;
            }

    if (v == nullptr)
        for (auto& candidate : voices)
            if (v == nullptr || candidate.age < v->age)
                v = &candidate;

    const int previouslyHeld = heldCount;

    v->active = true;
    v->keyDown = true;
    v->ringRelease = false;
    v->note = note;
    v->age = ++ageCounter;

    // STRINGS/ORGAN: polyphonic attack, restarts from the current level.
    v->strStage = strAttack;

    heldCount = countHeldKeys();

    // WINDS: one shared envelope generator. Poly trigger = every key press,
    // mono trigger = only once all keys were released (manual 6.2.3 / ShemaE).
    const bool windsMono = pWndMono->get();
    if (windsMono ? previouslyHeld == 0 : true)
    {
        windsStage = wndAttack;
        lfoLevel = 0.0; // modulator fade-in (ЗАДЕРЖКА) restarts with the envelope
    }
}

void PluginProcessor::releaseVoice(int note)
{
    bool releasedAny = false;

    for (auto& v : voices)
    {
        if (note >= 0 && v.active && v.keyDown && v.note == note)
        {
            v.keyDown = false;
            releasedAny = true;

            // Кнопка-лампа СПАД: the hardware switch selects "спад с наслоением"
            // (lamp off: released notes keep ringing under the next chord) or
            // "без наслоения" (lamp on: a new key press cuts the old tails).
            // The decay itself always runs — the earlier code had the lamp
            // inverted and cut the envelope to zero instead.
            v.strStage = strRelease;

            // Tentative: only the last release (section enters release stage) keeps ringing.
            v.ringRelease = true;
        }
    }

    if (!releasedAny)
        return;

    heldCount = countHeldKeys();

    if (heldCount == 0)
    {
        windsStage = wndRelease;
    }
    else
    {
        for (auto& v : voices)
            v.ringRelease = false;
    }
}

void PluginProcessor::handleMidiMessage(const juce::MidiMessage& message)
{
    if (message.isNoteOn())
        startVoice(message.getNoteNumber());
    else if (message.isNoteOff())
        releaseVoice(message.getNoteNumber());
    else if (message.isController() && message.getControllerNumber() == 64)
        pedalTarget = message.getControllerValue() >= 64 ? 1.0 : 0.0; // pitch-shift "pedal"
}

void PluginProcessor::resetSynthState()
{
    for (auto& v : voices)
        v = Voice {};
    ageCounter = 0;
    heldCount = 0;

    windsEnv = 0.0;
    windsStage = wndSustain;
    lfoPhase = 0.0;
    lfoLevel = 0.0;
    masterPhase.fill(0.0);
    pedalValue = 0.0;
    pedalTarget = 0.0;
    slpIc1 = 0.0;
    slpIc2 = 0.0;
    vcfIc1 = 0.0;
    vcfIc2 = 0.0;
    chorusPhase = 0.0;
    chorusWrite = 0;
    std::fill(chorusBuffer.begin(), chorusBuffer.end(), 0.0);

    // Snap smoothers to the current parameter values (no ramp from zero on load/prepare).
    pitchSm.snap(static_cast<double>(pTune->get()) * 0.01 + static_cast<double>(pPitch->get()));
    volSm.snap(static_cast<double>(pVolume->get()));
    cutSm.snap(static_cast<double>(pCutoff->get()));
    lfoSpeedSm.snap(static_cast<double>(pSpeed->get()));
    envAmtSm.snap(static_cast<double>(pEnvAmount->get()));
    modAmtSm.snap(static_cast<double>(pModAmount->get()));
    for (int i = 0; i < 5; ++i)
    {
        strSm[static_cast<size_t>(i)].snap(static_cast<double>(pStrLvl[static_cast<size_t>(i)]->get()));
        wndSm[static_cast<size_t>(i)].snap(static_cast<double>(pWndLvl[static_cast<size_t>(i)]->get()));
    }
    for (int i = 0; i < 7; ++i)
        orgSm[static_cast<size_t>(i)].snap(static_cast<double>(pOrgLvl[static_cast<size_t>(i)]->get()));
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    // Notes clicked on the editor keyboard enter the same MIDI stream as the host's.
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

    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int numOutChannels = mainOutput.getNumChannels();
    if (numOutChannels <= 0)
        return;

    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numOutChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    const double sr = currentSampleRate;
    const double invSr = invSampleRate;
    const double invN = 1.0 / static_cast<double>(numSamples);

    // ---- parameter targets + per-sample smoothing steps ----
    pitchSm.target(static_cast<double>(pTune->get()) * 0.01 + static_cast<double>(pPitch->get()), invN);
    // ГРОМКОСТЬ is the instrument's level control (the pedal socket in hardware);
    // the smoother ramps it so moves are click-free.
    volSm.target(static_cast<double>(pVolume->get()), invN);
    cutSm.target(static_cast<double>(pCutoff->get()), invN);
    lfoSpeedSm.target(static_cast<double>(pSpeed->get()), invN);
    envAmtSm.target(static_cast<double>(pEnvAmount->get()), invN);
    modAmtSm.target(static_cast<double>(pModAmount->get()), invN);
    for (int i = 0; i < 5; ++i)
    {
        const auto idx = static_cast<size_t>(i);
        strSm[idx].target(static_cast<double>(pStrLvl[idx]->get()), invN);
        wndSm[idx].target(static_cast<double>(pWndLvl[idx]->get()), invN);
    }
    for (int i = 0; i < 7; ++i)
    {
        const auto idx = static_cast<size_t>(i);
        orgSm[idx].target(static_cast<double>(pOrgLvl[idx]->get()), invN);
    }

    // block-constant reads
    const bool octaveUp = pOctave->get();
    const double interval = static_cast<double>(pInterval->get());
    // ВИБРАТО acts on the ONE master generator, so it reaches every section
    // (manual: "формирование всех тонов от одного генератора").
    const double vibratoSemis = static_cast<double>(pVibrato->get()) * 1.2;
    const double gateStrings = pSelStrings->get() ? kSectionScale : 0.0;
    const double gateOrgan = pSelOrgan->get() ? kSectionScale : 0.0;
    const double gateWinds = pSelWinds->get() ? kSectionScale : 0.0;
    const double wndSustainLevel = static_cast<double>(pWndSustain->get());

    const double strAtkInc = 1.0 / (std::max(0.005, static_cast<double>(pStrAttack->get())) * sr);
    const double strRelInc = 1.0 / (std::max(0.005, static_cast<double>(pStrDecay->get())) * sr);
    const double wndAtkInc = 1.0 / (std::max(0.005, static_cast<double>(pWndAttack->get())) * sr);
    const double wndDecInc = 1.0 / (std::max(0.005, static_cast<double>(pWndDecay->get())) * sr);
    const double wndRelInc = 1.0 / (std::max(0.005, static_cast<double>(pWndRelease->get())) * sr);

    const double lfoRamp = invSr / std::max(0.005, static_cast<double>(pDelay->get()));
    const double pedalRamp = invSr / std::max(0.005, static_cast<double>(pTime->get()));
    // The modulator feeds the master generator: it always runs, its depth is ВИБРАТО.
    const double lfoTarget = 1.0;

    const double vcfK = 1.0 / (0.7071 + 6.0 * static_cast<double>(pAccent->get()));

    const double chBaseS = kChorusBaseDelay * sr;
    const double chDepthS = kChorusDepth * sr;
    const double twoPi = juce::MathConstants<double>::twoPi;

    auto midiIt = midiMessages.begin();
    const auto midiEnd = midiMessages.end();

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        // ---- modulator (LFO): speed, fade-in (ЗАДЕРЖКА), gated by the WINDS section ----
        lfoPhase += lfoSpeedSm.tick() * invSr;
        lfoPhase -= std::floor(lfoPhase);
        const double lfoSin = std::sin(lfoPhase * twoPi);
        lfoLevel += juce::jlimit(-lfoRamp, lfoRamp, lfoTarget - lfoLevel);
        const double lfoOut = lfoSin * lfoLevel;

        // ---- accent pedal ramp (ВРЕМЯ / ИНТЕРВАЛ, driven by CC64) ----
        pedalValue += juce::jlimit(-pedalRamp, pedalRamp, pedalTarget - pedalValue);

        // ---- global pitch: СТРОЙ + ТРАНСПОЗЕР + ОКТАВА + pedal + ВИБРАТО ----
        pitchSm.tick();
        for (auto& s : strSm) s.tick();
        for (auto& s : orgSm) s.tick();
        for (auto& s : wndSm) s.tick();
        const double semis = pitchSm.cur
            + (octaveUp ? 12.0 : 0.0)
            + pedalValue * interval
            + lfoOut * vibratoSemis;
        const double pitchRatio = std::exp2(semis * (1.0 / 12.0));

        // ---- top-octave generator: ONE oscillator bank, everything else divides it.
        // The generator itself is what СТРОЙ / ТРАНСПОЗЕР / ОКТАВА / ВИБРАТО tune,
        // so a transposition moves every register together and the octaves stay
        // locked (manual: "формирование всех тонов от одного генератора").
        for (int i = 0; i < 12; ++i)
        {
            const auto idx = static_cast<size_t>(i);
            const double inc = std::min(masterInc[idx] * pitchRatio, kMaxPhaseInc);
            masterPhase[idx] += inc;
            if (masterPhase[idx] >= 1.0)
            {
                masterPhase[idx] -= std::floor(masterPhase[idx]);
                masterCycles[idx] += 1.0;
            }
        }

        // ---- shared WINDS envelope (single generator, both trigger modes) ----
        if (windsStage == wndAttack)
        {
            windsEnv += wndAtkInc;
            if (windsEnv >= 1.0)
            {
                windsEnv = 1.0;
                windsStage = wndDecay;
            }
        }
        else if (windsStage == wndDecay)
        {
            windsEnv -= wndDecInc;
            if (windsEnv <= wndSustainLevel)
            {
                windsEnv = wndSustainLevel;
                windsStage = wndSustain;
            }
        }
        else if (windsStage == wndRelease)
        {
            windsEnv -= wndRelInc;
            if (windsEnv <= 0.0)
            {
                windsEnv = 0.0;
                windsStage = wndSustain;
            }
        }

        // ---- voices: dividers, envelopes, section mixes ----
        double strSum = 0.0;
        double orgSum = 0.0;
        double wndSum = 0.0;
        const bool windsReleasing = (windsStage == wndRelease) && (windsEnv > 0.0);

        // 16' is the one monophonic register (рис. 3): across the left half only the
        // LEFTmost held key drives the 16' divider — like a single bass generator
        // tracking the lowest note. Every other key still sounds its own 8'/4'
        // dividers, so chords stay polyphonic; only the 16' term is gated.
        // Keys already in release keep the bass line going until they die out.
        int bassOwner = -1;
        for (const auto& v : voices)
            if (v.active && v.note < splitNote && (v.keyDown || v.ringRelease))
                if (bassOwner < 0 || v.note < bassOwner)
                    bassOwner = v.note;

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            // per-voice STRINGS/ORGAN envelope (attack -> sustain -> decay-on-release)
            if (v.strStage == strAttack)
            {
                v.strEnv += strAtkInc;
                if (v.strEnv >= 1.0)
                {
                    v.strEnv = 1.0;
                    v.strStage = strSustain;
                }
            }
            else if (v.strStage == strRelease)
            {
                v.strEnv -= strRelInc;
                if (v.strEnv <= 0.0)
                    v.strEnv = 0.0;
            }

            // Divider taps off the ONE top-octave generator bank (C6..B6). A key
            // further down the board is the same oscillator after extra flip-flop
            // divisions, so every register is an integer division of the master:
            // 8' at the key, 16' one division down, 4' and 2' one and two up.
            // Integer divisions only, so the footages are exact octaves and stay
            // locked to the generator whatever is transposed.
            const int pc = v.note % 12;
            const int keyOctave = v.note / 12;
            const int masterOctave = kMasterOctaveBase / 12;
            const double masterPh = masterPhase[static_cast<size_t>(pc)];
            const double masterCyc = masterCycles[static_cast<size_t>(pc)];
            const double masterFreqInc = std::min(masterInc[static_cast<size_t>(pc)] * pitchRatio, kMaxPhaseInc);

            // one square at "octavesBelowMaster" octaves under the master oscillator
            const auto dividedSquare = [&](int octavesBelowMaster) -> double
            {
                if (octavesBelowMaster < 0)
                    return 0.0; // above the generator bank: not a tap this synth has
                // A divide-by-2^n tap is the count of full master cycles at that
                // division: take the unwrapped cycle count, not the wrapped phase
                // (multiplying a wrapped phase aliases into a ~Nyquist buzz).
                const double div = static_cast<double>(1 << octavesBelowMaster);
                const double inc = std::min(masterFreqInc / div, kMaxPhaseInc);
                const double cycles = masterCyc + masterPh;
                const double dividedPhase = std::fmod(cycles / div, 1.0);
                return blepSquare(dividedPhase, inc);
            };

            // 8' is the key's own pitch; 16' is a further octave down, 4' one
            // octave up, 2' two octaves up. (16' one octave under 8' — not two —
            // otherwise the 16' fader would sound a fourth too low.)
            const int keyDown = masterOctave - keyOctave; // divisions from master to the key
            const double f8  = dividedSquare(keyDown);
            const double f16 = dividedSquare(keyDown + 1);
            const double f4  = dividedSquare(keyDown - 1);
            const double f2  = dividedSquare(keyDown - 2);

            const bool left = v.note < splitNote;

            if (v.strEnv > 0.0)
            {
                if (left)
                {
                    // 16' exists on the LEFT half only — the right half of the panel
                    // has 8'/4' for STRINGS and 8'/4'/2' for ORGAN.
                    const double s16 = (v.note == bassOwner) ? f16 : 0.0;
                    strSum += v.strEnv * (s16 * strSm[0].cur + f8 * strSm[1].cur
                                        + f4 * strSm[2].cur);
                    orgSum += v.strEnv * (s16 * orgSm[0].cur + f8 * orgSm[1].cur
                                        + f4 * orgSm[2].cur + f2 * orgSm[3].cur);
                }
                else
                {
                    strSum += v.strEnv * (f8 * strSm[3].cur + f4 * strSm[4].cur);
                    orgSum += v.strEnv * (f8 * orgSm[4].cur + f4 * orgSm[5].cur
                                        + f2 * orgSm[6].cur);
                }
            }

            // WINDS: sound while the key is down, or while riding the shared release tail
            const bool wndGate = v.keyDown || (v.ringRelease && windsReleasing);
            if (wndGate)
            {
                if (left)
                {
                    const double w16 = (v.note == bassOwner) ? f16 : 0.0;
                    wndSum += w16 * wndSm[0].cur + f8 * wndSm[1].cur
                            + f4 * wndSm[2].cur;
                }
                else
                    wndSum += f8 * wndSm[3].cur + f4 * wndSm[4].cur;
            }

            if (!v.keyDown && v.strEnv <= 0.0 && !(v.ringRelease && windsReleasing))
                v.active = false;
        }

        strSum *= gateStrings;
        orgSum *= gateOrgan;
        wndSum *= gateWinds;

        // СЕТЬ lamp: still lit while any voice is alive or a tail is ringing.
        {
            bool alive = windsEnv > 0.0;
            for (const auto& v : voices)
                if (v.active)
                    alive = true;
            sounding.store(alive, std::memory_order_relaxed);
        }

        // ---- fixed selector output filter (STRINGS + ORGAN) ----
        const double scIn = strSum + orgSum;
        const double slpV3 = scIn - slpIc2;
        const double slpV1 = slpA1 * slpIc1 + slpA2 * slpV3;
        const double slpV2 = slpIc2 + slpA2 * slpIc1 + slpA3 * slpV3;
        slpIc1 = 2.0 * slpV1 - slpIc1;
        slpIc2 = 2.0 * slpV2 - slpIc2;
        const double scOut = slpV2; // lowpass output of the 2-pole TPT SVF

        // ---- WINDS resonant lowpass: СРЕЗ + ОГИБАЮЩАЯ + МОДУЛЯТОР ----
        const double fcBase = cutSm.tick();
        const double envAmt = envAmtSm.tick();
        const double modAmt = modAmtSm.tick();
        double fc = fcBase * std::exp2(windsEnv * 4.0 * envAmt + lfoOut * 2.0 * modAmt);
        fc = juce::jlimit(30.0, sr * 0.45, fc);
        const double g = std::tan(juce::MathConstants<double>::pi * fc * invSr);
        const double a1 = 1.0 / (1.0 + g * (g + vcfK));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double wv3 = wndSum - vcfIc2;
        const double wv1 = a1 * vcfIc1 + a2 * wv3;
        const double wv2 = vcfIc2 + a2 * vcfIc1 + a3 * wv3;
        vcfIc1 = 2.0 * wv1 - vcfIc1;
        vcfIc2 = 2.0 * wv2 - vcfIc2;

        const double mixIn = scOut + wv2;

        // ---- chorus (fixed hardware block, schematic ShemaG) ----
        chorusBuffer[static_cast<size_t>(chorusWrite)] = mixIn;
        chorusPhase += chorusPhaseInc;
        chorusPhase -= std::floor(chorusPhase);
        const double chAngle = chorusPhase * twoPi;

        double dL = chBaseS + chDepthS * std::sin(chAngle);
        double dR = chBaseS + chDepthS * std::sin(chAngle + juce::MathConstants<double>::halfPi);

        double readL = static_cast<double>(chorusWrite) - dL;
        if (readL < 0.0)
            readL += static_cast<double>(chorusMask + 1);
        double readR = static_cast<double>(chorusWrite) - dR;
        if (readR < 0.0)
            readR += static_cast<double>(chorusMask + 1);

        const int idxL0 = static_cast<int>(readL) & chorusMask;
        const int idxR0 = static_cast<int>(readR) & chorusMask;
        const double fracL = readL - std::floor(readL);
        const double fracR = readR - std::floor(readR);
        const double wetL = chorusBuffer[static_cast<size_t>(idxL0)]
            + fracL * (chorusBuffer[static_cast<size_t>((idxL0 + 1) & chorusMask)]
                       - chorusBuffer[static_cast<size_t>(idxL0)]);
        const double wetR = chorusBuffer[static_cast<size_t>(idxR0)]
            + fracR * (chorusBuffer[static_cast<size_t>((idxR0 + 1) & chorusMask)]
                       - chorusBuffer[static_cast<size_t>(idxR0)]);

        chorusWrite = (chorusWrite + 1) & chorusMask;

        const double vol = volSm.tick();
        double finalL = (mixIn * kChorusDry + wetL * kChorusWet) * vol;
        double finalR = (mixIn * kChorusDry + wetR * kChorusWet) * vol;

        // Airwindows-style anti-denormal dither
        if (std::abs(finalL) < 1.18e-23)
            finalL = static_cast<double>(fpdL) * 1.18e-17;
        if (std::abs(finalR) < 1.18e-23)
            finalR = static_cast<double>(fpdR) * 1.18e-17;

        if (outR != nullptr)
        {
            outL[i] = static_cast<SampleType>(finalL);
            outR[i] = static_cast<SampleType>(finalR);
        }
        else
        {
            outL[i] = static_cast<SampleType>(0.5 * (finalL + finalR));
        }

        fpdL ^= fpdL << 13;
        fpdL ^= fpdL >> 17;
        fpdL ^= fpdL << 5;
        fpdR ^= fpdR << 13;
        fpdR ^= fpdR >> 17;
        fpdR ^= fpdR << 5;
    }

    // Drain any trailing MIDI events beyond numSamples-1
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    // EM-25 panel: controls above, 49-key playable keyboard + TRANSPOSER block below.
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
    return true;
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
    return 5.0; // envelope release range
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
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName(kStateTag))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    param->setValueNotifyingHost(std::clamp(val, 0.0f, 1.0f));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
