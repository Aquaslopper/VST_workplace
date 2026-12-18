#include "PluginProcessor.h"
#include "BasePluginEditor.h"

#include <cmath>
#include <functional>

namespace
{
constexpr float kPi2 = juce::MathConstants<float>::twoPi;

float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }

// Saturating feedback element (required inside every feedback loop, AGENTS 7).
float softClip(float x) noexcept { return x / (1.0f + std::abs(x)); }

// Bitwise-style blowup guard: never trust isnan/isinf under /fp:fast (AGENTS 7).
float sanitize(float v) noexcept { return (v >= -100.0f && v <= 100.0f) ? v : 0.0f; }

float clampFc(float hz, double sr) noexcept
{
    return juce::jlimit(20.0f, static_cast<float>(sr * 0.45), hz);
}

float waveSample(int type, double phase, float pw) noexcept
{
    const float p = static_cast<float>(phase - std::floor(phase));
    switch (type)
    {
        case 0:  return 2.0f * p - 1.0f;                     // saw
        case 1:  return p < pw ? 1.0f : -1.0f;               // square
        default: return std::sin(p * kPi2);                  // sine
    }
}

float lfoWave(int type, float p) noexcept
{
    switch (type)
    {
        case 0: return std::sin(p * kPi2);                                    // sine
        case 1: return 4.0f * std::abs(p - 0.5f) - 1.0f;                      // triangle
        case 2: return 2.0f * p - 1.0f;                                       // saw
        default: return p < 0.5f ? 1.0f : -1.0f;                              // square
    }
}
} // namespace

// ---------------------------------------------------------------- parameters

juce::AudioProcessorParameter* PluginProcessor::param(const char* id) const
{
    auto it = byId.find(id);
    return it != byId.end() ? it->second : nullptr;
}

namespace
{
juce::NormalisableRange<float> hzRange(float lo, float hi, float centre)
{
    juce::NormalisableRange<float> r(lo, hi);
    r.setSkewForCentre(centre);
    return r;
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using juce::StringArray;

    auto track = [this](std::unique_ptr<juce::AudioProcessorParameter> par) -> juce::AudioProcessorParameter&
    {
        auto* raw = par.release(); // AudioProcessor::addParameter takes ownership
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(raw))
            byId[withId->paramID] = raw;
        addParameter(raw);
        return *raw;
    };
    auto addF = [&track](const char* id, const char* name, juce::NormalisableRange<float> range, float def,
                         const juce::String& unit = {},
                         std::function<juce::String(float, int)> fmt = {}) -> juce::AudioProcessorParameter&
    {
        auto attrs = juce::AudioParameterFloatAttributes().withLabel(unit);
        if (fmt != nullptr)
            attrs = attrs.withStringFromValueFunction(std::move(fmt));
        return track(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { id, 1 }, name,
                                                                range, def, attrs));
    };
    auto addB = [&track](const char* id, const char* name, bool def) -> juce::AudioProcessorParameter&
    {
        return track(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { id, 1 }, name, def));
    };
    auto addC = [&track](const char* id, const char* name, const StringArray& choices,
                         int def) -> juce::AudioProcessorParameter&
    {
        return track(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { id, 1 }, name,
                                                                 choices, def));
    };

    // --- Osc 1
    addF("o1_tune", "Tune", { -24.0f, 24.0f }, 0.0f, "st");
    addF("o1_fine", "Fine", { -100.0f, 100.0f }, 0.0f, "ct");
    addF("o1_shape", "Shape", { 0.0f, 100.0f }, 50.0f, "%");
    addC("o1_wave", "Wave", { "SAW", "SQR", "SIN" }, 0);
    addB("o1_nudge", "NUDG", false);
    addB("o1_off", "OFF", false);
    addF("o1_sync", "Sync", { 0.0f, 100.0f }, 0.0f, "%");
    addF("o1_xmod", "XMod", { 0.0f, 100.0f }, 0.0f, "%");

    // --- Osc 2
    addF("o2_tune", "Tune", { -24.0f, 24.0f }, 0.0f, "st");
    addF("o2_fine", "Fine", { -100.0f, 100.0f }, 0.0f, "ct");
    addF("o2_shape", "Shape", { 0.0f, 100.0f }, 50.0f, "%");
    addC("o2_wave", "Wave", { "SAW", "SQR", "SIN" }, 0);
    addB("o2_off", "OFF", false);

    // --- Noise / Sub
    addF("noise_level", "Level", { -60.0f, 6.0f }, 0.0f, "dB");
    addC("sub_oct", "Octave", { "-1", "-2" }, 0);

    // --- Ring mod
    addC("ring_mode", "Mode", { "ANALOG", "DIGITAL" }, 0);
    addF("ring_drive", "Drive", { 0.0f, 24.0f }, 0.0f, "dB");
    addB("ring_osc1", "OSC1", true);
    addB("ring_osc2", "OSC2", true);

    // --- Mixer (fader levels; Feedb defaults silent so no feedback on load)
    addF("mix_o1", "Osc 1", { -60.0f, 6.0f }, 0.0f, "dB");
    addF("mix_o2", "Osc 2", { -60.0f, 6.0f }, 0.0f, "dB");
    addF("mix_sub", "Sub", { -60.0f, 6.0f }, 0.0f, "dB");
    addF("mix_noise", "Noise", { -60.0f, 6.0f }, -60.0f, "dB");
    addF("mix_ring", "Ring", { -60.0f, 6.0f }, 0.0f, "dB");
    addF("mix_fb", "Feedb", { -60.0f, 6.0f }, -60.0f, "dB");

    // --- Filter
    addF("flt_cutoff", "Cutoff", hzRange(20.0f, 20000.0f, 1000.0f), 2500.0f, "Hz");
    addF("flt_reso", "Reso", juce::NormalisableRange<float>(0.71f, 10.0f, 0.0f, 0.6f), 0.71f, "Q");
    addF("flt_hp", "HP", hzRange(20.0f, 2000.0f, 200.0f), 20.0f, "Hz");
    addF("flt_amt", "Amt", { -100.0f, 100.0f }, 0.0f, "%");
    addF("flt_keyf", "KeyF", { 0.0f, 100.0f }, 0.0f, "%");
    addF("flt_fm", "FM", { 0.0f, 100.0f }, 0.0f, "%");
    {
        const auto panFmt = [](float v, int)
        {
            const int r = juce::roundToInt(v);
            if (r == 50) return juce::String("C");
            return r < 50 ? juce::String(50 - r) + "L" : juce::String(r - 50) + "R";
        };
        addF("flt_pan", "Pan", { 0.0f, 100.0f }, 50.0f, "", panFmt);
    }
    addF("flt_amp", "Amp", { -60.0f, 12.0f }, 0.0f, "dB");
    addF("flt_env1", "ENV1", { 0.0f, 100.0f }, 0.0f, "%");
    addF("flt_fmdepth", "OSC2", { 0.0f, 100.0f }, 0.0f, "%");
    addF("flt_env2hp", "ENV2", { 0.0f, 100.0f }, 0.0f, "%");
    addB("box_env1", "ENV1", true);
    addB("box_osc2", "OSC2", false);
    addB("box_env2", "ENV2", true);

    // --- Osc Mod
    addF("om_vibrato", "Vibrato", { 0.0f, 100.0f }, 0.0f, "%");
    addF("om_pwm", "PWM", { 0.0f, 100.0f }, 0.0f, "%");
    addC("om_src", "Source", { "LFO 1", "LFO 2" }, 0);

    // --- LFO 1 / LFO 2
    const StringArray divisions { "1/16", "1/8T", "1/8", "1/4T", "1/4", "1/2", "1/1", "FREE" };
    for (int i = 0; i < 2; ++i)
    {
        const juce::String pre = i == 0 ? "lfo1_" : "lfo2_";
        const char* n = i == 0 ? "LFO 1" : "LFO 2";
        addC((pre + "div").toRawUTF8(), n, divisions, i == 0 ? 7 : 6);
        addF((pre + "rate").toRawUTF8(), "Rate", { 0.0f, 100.0f }, 50.0f, "%");
        addF((pre + "phase").toRawUTF8(), "Phase", { 0.0f, 360.0f }, 0.0f, juce::String::fromUTF8("\xc2\xb0"));
        addF((pre + "delay").toRawUTF8(), "Delay", hzRange(0.0f, 5000.0f, 400.0f), 0.0f, "ms");
        addC((pre + "wave").toRawUTF8(), "Wave", { "SIN", "TRI", "SAW", "SQR" }, 0);
        addF((pre + "ampmod").toRawUTF8(), "Amp Mod", { 0.0f, 100.0f }, 0.0f, "%");
        addF((pre + "mw").toRawUTF8(), "MW", { 0.0f, 100.0f }, 0.0f, "%");
        addB((pre + "mwbox").toRawUTF8(), "MW", false);
    }

    // --- Env 1 / Env 2
    for (int i = 0; i < 2; ++i)
    {
        const juce::String pre = i == 0 ? "env1_" : "env2_";
        addF((pre + "a").toRawUTF8(), "A", hzRange(0.5f, 8000.0f, 50.0f), i == 0 ? 3.0f : 5.0f, "ms");
        addF((pre + "d").toRawUTF8(), "D", hzRange(0.5f, 8000.0f, 50.0f), i == 0 ? 250.0f : 300.0f, "ms");
        addF((pre + "s").toRawUTF8(), "S", { 0.0f, 100.0f }, i == 0 ? 80.0f : 20.0f, "%");
        addF((pre + "fr").toRawUTF8(), "F/R", { 0.0f, 100.0f }, i == 0 ? 40.0f : 60.0f, "%");
        addF((pre + "r").toRawUTF8(), "R", hzRange(0.5f, 8000.0f, 50.0f), i == 0 ? 200.0f : 250.0f, "ms");
        addF((pre + "vel").toRawUTF8(), "Vel", { 0.0f, 100.0f }, 0.0f, "%");
        addF((pre + "time").toRawUTF8(), "Time", { 10.0f, 400.0f }, 100.0f, "%");
        addB((pre + "velon").toRawUTF8(), "VEL", false);
    }
}

// ---------------------------------------------------------------- envelope

void PluginProcessor::Env::setParams(float aMs, float dMs, float s, float rMs, float fr,
                                     float timeScale, double sr)
{
    const float scale = juce::jmax(0.1f, timeScale) * 0.01f;
    const float a = juce::jmax(0.05f, aMs * scale);
    const float d = juce::jmax(0.05f, dMs * scale);
    const float r = juce::jmax(0.05f, rMs * scale);
    const double dt = 1.0 / juce::jmax(1.0, sr);

    attackRate = static_cast<float>(dt * 1000.0 / a);           // linear per-sample step (ms domain)
    decayRate = static_cast<float>(dt * 1000.0 / d);
    releaseRate = static_cast<float>(dt * 1000.0 / r);
    // Curve blend factors: 0 = linear, 1 = exponential (poles at ~5 time constants).
    attackCoef = static_cast<float>(-std::exp(-5.0 * dt * 1000.0 / a));
    decayCoef = static_cast<float>(-std::exp(-5.0 * dt * 1000.0 / d));
    releaseCoef = static_cast<float>(-std::exp(-5.0 * dt * 1000.0 / r));
    sustain = juce::jlimit(0.0f, 1.0f, s * 0.01f);
    shape = juce::jlimit(0.0f, 1.0f, fr * 0.01f);
}

void PluginProcessor::Env::noteOn()
{
    stage = Stage::Attack;
}

void PluginProcessor::Env::noteOff()
{
    if (stage != Stage::Idle)
        stage = Stage::Release;
}

float PluginProcessor::Env::next()
{
    switch (stage)
    {
        case Stage::Attack:
        {
            const float expStep = (1.0f - level) * (1.0f + attackCoef); // approaches 1
            level += (1.0f - shape) * attackRate + shape * juce::jmax(expStep, attackRate);
            if (level >= 0.999f)
            {
                level = 1.0f;
                stage = Stage::Decay;
            }
            break;
        }
        case Stage::Decay:
        {
            const float target = sustain;
            const float expStep = (level - target) * (1.0f + decayCoef);
            level -= (1.0f - shape) * decayRate + shape * juce::jmax(expStep, decayRate);
            if (level <= target + 1.0e-4f)
            {
                level = target;
                stage = Stage::Sustain;
            }
            break;
        }
        case Stage::Sustain:
            level = sustain;
            break;
        case Stage::Release:
        {
            const float expStep = level * (1.0f + releaseCoef);
            level -= (1.0f - shape) * releaseRate + shape * juce::jmax(expStep, releaseRate);
            if (level <= 1.0e-4f)
            {
                level = 0.0f;
                stage = Stage::Idle;
            }
            break;
        }
        case Stage::Idle:
        default:
            level = 0.0f;
            break;
    }
    return level = sanitize(level);
}

// ---------------------------------------------------------------- transport

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void PluginProcessor::refreshTargets()
{
    auto denorm = [](juce::AudioProcessorParameter* p, float norm)
    {
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p))
            return ranged->getNormalisableRange().convertFrom0to1(norm);
        return norm;
    };
    auto set = [&](int idx, const char* id)
    {
        if (auto* p = param(id))
            smooth.tgt[static_cast<size_t>(idx)] = denorm(p, p->getValue());
        else
            smooth.tgt[static_cast<size_t>(idx)] = smooth.cur[static_cast<size_t>(idx)];
    };

    set(sCut, "flt_cutoff");
    set(sHP, "flt_hp");
    set(sQ, "flt_reso");
    set(sAmpDb, "flt_amp");
    set(sPan, "flt_pan");
    set(sMix1, "mix_o1");
    set(sMix2, "mix_o2");
    set(sMix3, "mix_sub");
    set(sMix4, "mix_noise");
    set(sMix5, "mix_ring");
    set(sMixFb, "mix_fb");
    smooth.tgt[sFb] = smooth.tgt[sMixFb];
    set(sDriveDb, "ring_drive");
    set(sAmpMod, "lfo1_ampmod");
    set(sVibrato, "om_vibrato");
    set(sPwm, "om_pwm");
    set(sFm, "flt_fm");
    set(sFmDepth, "flt_fmdepth");
    set(sEnv1Depth, "flt_env1");
    set(sEnv2Amt, "flt_amt");
    set(sEnv2Hp, "flt_env2hp");
    set(sKeyF, "flt_keyf");
    set(sLfo1Rate, "lfo1_rate");
    set(sLfo2Rate, "lfo2_rate");
    set(sEnvA, "env1_a");
    set(sEnvD, "env1_d");
    set(sEnvR, "env1_r");
    set(sEnv2A, "env2_a");
    set(sEnv2D, "env2_d");
    set(sEnv2R, "env2_r");
}

void PluginProcessor::prepareToPlay(double sr, int)
{
    sampleRate = sr;
    for (auto& v : voices)
        v = Voice {};
    noiseState = 0x13579BDFu;
    fpdL = 0x23456789u;
    fpdR = 0x68B1C2D3u;
    clockSamples = 0;
    lastNoteSample = -1000000;
    modWheel = 0.0f;
    lfo1Out = lfo2Out = 0.0f;
    lfo1Phase = lfo2Phase = 0.0;
    voiceAgeCounter = 0;

    refreshTargets();
    for (int i = 0; i < sNumSmoothers; ++i)
        smooth.snap(i, smooth.tgt[static_cast<size_t>(i)]);
}

void PluginProcessor::noteOn(int note, float velocity)
{
    Voice* slot = nullptr;
    for (auto& v : voices)
        if (!v.active) { slot = &v; break; }
    if (slot == nullptr)
    {
        // Steal the oldest voice.
        int oldest = 0;
        for (int i = 1; i < kVoices; ++i)
            if (voices[static_cast<size_t>(i)].age < voices[static_cast<size_t>(oldest)].age)
                oldest = i;
        slot = &voices[static_cast<size_t>(oldest)];
    }

    slot->active = true;
    slot->note = note;
    slot->velocity = velocity;
    slot->age = ++voiceAgeCounter;
    slot->p1 = slot->p2free = slot->p2sync = slot->psub = 0.0;
    slot->ic1 = slot->ic2 = slot->hpState = slot->hpXPrev = slot->fbHold = 0.0f;
    slot->amp.noteOn();
    slot->filt.noteOn();
    lastNoteSample = clockSamples;
}

void PluginProcessor::noteOff(int note)
{
    for (auto& v : voices)
        if (v.active && v.note == note)
        {
            v.amp.noteOff();
            v.filt.noteOff();
        }
}

void PluginProcessor::handleMidi(const juce::MidiBuffer& midi)
{
    for (const auto metadata : midi)
    {
        const auto msg = metadata.getMessage();
        if (msg.isNoteOn())
            noteOn(msg.getNoteNumber(), msg.getFloatVelocity());
        else if (msg.isNoteOff())
            noteOff(msg.getNoteNumber());
        else if (msg.isController() && msg.getControllerNumber() == 1)
            modWheel = msg.getFloatVelocity();
    }
}

// ---------------------------------------------------------------- DSP

template <typename Float>
void PluginProcessor::processBlockInternal(juce::AudioBuffer<Float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    if (getBusCount(false) == 0 || !getBus(false, 0)->isEnabled())
        return;
    if (getBusCount(true) > 0 && !getBus(true, 0)->isEnabled())
        return;

    buffer.clear();
    handleMidi(midi);

    const int n = buffer.getNumSamples();
    const int numCh = buffer.getNumChannels();
    if (n == 0 || numCh == 0)
        return;

    refreshTargets();
    smooth.beginBlock(n);
    const double dt = 1.0 / sampleRate;

    // Host tempo for LFO sync divisions.
    double bpm = 120.0;
    if (auto* head = getPlayHead())
        if (auto pos = head->getPosition())
            if (auto b = pos->getBpm())
                bpm = *b;

    // Per-block discrete parameters.
    const auto choiceOf = [this](const char* id, int fallback) -> int
    {
        if (auto* p = param(id))
        {
            if (auto* c = dynamic_cast<juce::AudioParameterChoice*>(p))
                return juce::jlimit(0, c->choices.size() - 1,
                                    juce::roundToInt(p->getValue() * static_cast<float>(c->choices.size() - 1)));
        }
        return fallback;
    };
    const auto boolOf = [this](const char* id, bool fallback) -> bool
    {
        if (auto* p = param(id))
            return p->getValue() >= 0.5f;
        return fallback;
    };
    const auto denormOf = [this](const char* id, float fallback) -> float
    {
        if (auto* p = param(id))
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p))
                return ranged->getNormalisableRange().convertFrom0to1(p->getValue());
        return fallback;
    };

    const int o1Wave = choiceOf("o1_wave", 0);
    const int o2Wave = choiceOf("o2_wave", 0);
    const int subOct = choiceOf("sub_oct", 0);
    const int ringMode = choiceOf("ring_mode", 0);
    const int omSrc = choiceOf("om_src", 0);
    const int lfo1Div = choiceOf("lfo1_div", 7);
    const int lfo2Div = choiceOf("lfo2_div", 6);
    const int lfo1Wave = choiceOf("lfo1_wave", 0);
    const int lfo2Wave = choiceOf("lfo2_wave", 0);

    const bool o1Off = boolOf("o1_off", false);
    const bool o2Off = boolOf("o2_off", false);
    const bool o1Nudge = boolOf("o1_nudge", false);
    const bool ringOsc1 = boolOf("ring_osc1", true);
    const bool ringOsc2 = boolOf("ring_osc2", true);
    const bool boxEnv1 = boolOf("box_env1", true);
    const bool boxOsc2 = boolOf("box_osc2", false);
    const bool boxEnv2 = boolOf("box_env2", true);
    const bool mwOn1 = boolOf("lfo1_mwbox", false);
    const bool velOn1 = boolOf("env1_velon", false);
    const bool velOn2 = boolOf("env2_velon", false);

    const float o1Tune = denormOf("o1_tune", 0.0f) + (o1Nudge ? 1.0f : 0.0f);
    const float o1Fine = denormOf("o1_fine", 0.0f);
    const float o1Shape = denormOf("o1_shape", 50.0f) * 0.01f;
    const float o2Tune = denormOf("o2_tune", 0.0f);
    const float o2Fine = denormOf("o2_fine", 0.0f);
    const float o2Shape = denormOf("o2_shape", 50.0f) * 0.01f;
    const float syncAmt = denormOf("o1_sync", 0.0f) * 0.01f;
    const float xmodAmt = denormOf("o1_xmod", 0.0f) * 0.01f;
    const float noiseLvl = dbToLin(denormOf("noise_level", -60.0f));
    const float subRatio = subOct == 0 ? 0.5f : 0.25f;

    const float lfo1PhaseOff = denormOf("lfo1_phase", 0.0f) / 360.0f;
    const float lfo2PhaseOff = denormOf("lfo2_phase", 0.0f) / 360.0f;
    const float lfo1DelayMs = denormOf("lfo1_delay", 0.0f);
    const float lfo2DelayMs = denormOf("lfo2_delay", 0.0f);

    const float env1S = denormOf("env1_s", 80.0f);
    const float env1Fr = denormOf("env1_fr", 40.0f);
    const float env1Time = denormOf("env1_time", 100.0f);
    const float env1Vel = denormOf("env1_vel", 0.0f) * 0.01f;
    const float env2S = denormOf("env2_s", 20.0f);
    const float env2Fr = denormOf("env2_fr", 60.0f);
    const float env2Time = denormOf("env2_time", 100.0f);
    const float env2Vel = denormOf("env2_vel", 0.0f) * 0.01f;

    static constexpr float kDivBeats[7] = { 0.25f, 1.0f / 3.0f, 0.5f, 2.0f / 3.0f, 1.0f, 2.0f, 4.0f };
    const auto lfoRateHz = [bpm](int div, float ratePct) -> float
    {
        if (div >= 7)
            return 0.02f * std::pow(2000.0f, ratePct * 0.01f);
        return static_cast<float>(bpm / 60.0) / kDivBeats[div] * (0.25f + ratePct * 0.00375f);
    };
    const float rate1Pct = smooth.next(sLfo1Rate);
    const float rate2Pct = smooth.next(sLfo2Rate);
    const float rate1Hz = lfoRateHz(lfo1Div, rate1Pct);
    const float rate2Hz = lfoRateHz(lfo2Div, rate2Pct);

    // Envelope coefficients are refreshed once per block (values are smoothed A/B).
    const float envCoefA1 = smooth.next(sEnvA);
    const float envCoefD1 = smooth.next(sEnvD);
    const float envCoefR1 = smooth.next(sEnvR);
    const float envCoefA2 = smooth.next(sEnv2A);
    const float envCoefD2 = smooth.next(sEnv2D);
    const float envCoefR2 = smooth.next(sEnv2R);
    for (auto& v : voices)
        if (v.active)
        {
            v.amp.setParams(envCoefA1, envCoefD1, env1S, envCoefR1, env1Fr, env1Time, sampleRate);
            v.filt.setParams(envCoefA2, envCoefD2, env2S, envCoefR2, env2Fr, env2Time, sampleRate);
        }

    const float ageSec = static_cast<float>(clockSamples - lastNoteSample) / static_cast<float>(sampleRate);
    const auto delayGain = [ageSec](float delayMs)
    {
        if (delayMs <= 0.0f)
            return 1.0f;
        return juce::jlimit(0.0f, 1.0f, (ageSec * 1000.0f - delayMs) / 50.0f);
    };
    const float lg1 = delayGain(lfo1DelayMs);
    const float lg2 = delayGain(lfo2DelayMs);

    auto* outL = buffer.getWritePointer(0);
    auto* outR = numCh > 1 ? buffer.getWritePointer(1) : nullptr;

    for (int s = 0; s < n; ++s)
    {
        // --- smoothed globals (A/B interpolation across the block)
        const float cutHz = smooth.next(sCut);
        const float hpHz = smooth.next(sHP);
        const float q = smooth.next(sQ);
        const float ampDb = smooth.next(sAmpDb);
        const float pan = smooth.next(sPan);
        const float mix1 = dbToLin(smooth.next(sMix1));
        const float mix2 = dbToLin(smooth.next(sMix2));
        const float mix3 = dbToLin(smooth.next(sMix3));
        const float mix4 = dbToLin(smooth.next(sMix4));
        const float mix5 = dbToLin(smooth.next(sMix5));
        const float fbLin = dbToLin(smooth.next(sMixFb));
        const float drive = dbToLin(smooth.next(sDriveDb));
        const float ampModPct = smooth.next(sAmpMod);
        const float vibPct = smooth.next(sVibrato);
        const float pwmPct = smooth.next(sPwm);
        const float fmPct = smooth.next(sFm);
        const float fmDepthPct = smooth.next(sFmDepth);
        const float env1DepthPct = smooth.next(sEnv1Depth);
        const float env2AmtPct = smooth.next(sEnv2Amt);
        const float env2HpPct = smooth.next(sEnv2Hp);
        const float keyfPct = smooth.next(sKeyF);

        // --- LFOs
        lfo1Phase += rate1Hz * dt;
        lfo1Phase -= std::floor(lfo1Phase);
        lfo2Phase += rate2Hz * dt;
        lfo2Phase -= std::floor(lfo2Phase);
        float p1 = static_cast<float>(lfo1Phase) + lfo1PhaseOff;
        p1 -= std::floor(p1);
        float p2 = static_cast<float>(lfo2Phase) + lfo2PhaseOff;
        p2 -= std::floor(p2);
        lfo1Out = lfoWave(lfo1Wave, p1) * lg1;
        lfo2Out = lfoWave(lfo2Wave, p2) * lg2;

        const float lfoSel = omSrc == 0 ? lfo1Out : lfo2Out;
        const float mwDepth = mwOn1 ? (denormOf("lfo1_mw", 0.0f) * 0.01f) * modWheel * 2.0f : 0.0f;
        const float vibSemis = lfoSel * (vibPct * 0.02f + mwDepth);
        const float vibRatio = std::pow(2.0f, vibSemis * (1.0f / 12.0f));
        const float pwmOff = lfoSel * (pwmPct * 0.0045f);
        const float shape1 = juce::jlimit(0.02f, 0.98f, o1Shape + pwmOff);
        const float shape2 = juce::jlimit(0.02f, 0.98f, o2Shape + pwmOff);

        // Shared noise (xorshift, never rand() — AGENTS 3)
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        const float noise = static_cast<float>(static_cast<int>(noiseState >> 8)) * (1.0f / 8388608.0f) - 1.0f;

        float mono = 0.0f;

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            // Envelopes (coefficients set per block, advanced per sample)
            const float aEnv = v.amp.next();
            float fEnv = v.filt.next();
            if (v.amp.isIdle() && v.filt.isIdle())
            {
                v.active = false;
                continue;
            }

            if (velOn2 && env2Vel > 0.0f)
                fEnv *= (1.0f - env2Vel) + env2Vel * v.velocity;
            const float aVel = velOn1 ? (1.0f - env1Vel) + env1Vel * v.velocity : 1.0f;

            // Oscillators
            const double f1 = std::pow(2.0, (v.note - 69) / 12.0) * 440.0
                            * std::pow(2.0, (o1Tune + o1Fine * 0.01f) / 12.0) * vibRatio;
            const double f2 = std::pow(2.0, (v.note - 69) / 12.0) * 440.0
                            * std::pow(2.0, (o2Tune + o2Fine * 0.01f) / 12.0) * vibRatio;
            const double fsub = f1 * subRatio;

            const double np1 = v.p1 + f1 * dt;
            const bool wrapped = np1 >= 1.0;
            v.p1 = np1 - std::floor(np1);
            v.p2free += f2 * dt;
            v.p2free -= std::floor(v.p2free);
            if (wrapped)
                v.p2sync = 0.0;
            else
            {
                v.p2sync += f2 * dt;
                v.p2sync -= std::floor(v.p2sync);
            }
            v.psub += fsub * dt;
            v.psub -= std::floor(v.psub);

            const float w2free = waveSample(o2Wave, v.p2free, shape2);
            const float w2sync = waveSample(o2Wave, v.p2sync, shape2);
            const float w2 = (1.0f - syncAmt) * w2free + syncAmt * w2sync;
            const double p1eff = v.p1 + xmodAmt * 0.25 * w2free;
            const float w1 = o1Off ? 0.0f : waveSample(o1Wave, p1eff, shape1);
            const float w2out = o2Off ? 0.0f : w2;
            const float sub = 0.5f * (v.psub < 0.5 ? 1.0f : -1.0f);

            // Ring modulator (soft-clipped in ANALOG mode)
            const float ra = ringOsc1 ? w1 : 0.0f;
            const float rb = ringOsc2 ? w2out : 0.0f;
            float ring = ra * rb * drive;
            if (ringMode == 0)
                ring = std::tanh(ring);
            else
                ring = juce::jlimit(-1.0f, 1.0f, ring);

            float mix = w1 * mix1 + w2out * mix2 + sub * mix3 + noise * noiseLvl * mix4 + ring * mix5;

            // --- TPT SVF with saturating feedback inside the loop (AGENTS 7)
            const float noteOct = (static_cast<float>(v.note) - 60.0f) * (1.0f / 12.0f) * (keyfPct * 0.01f);
            float oct = noteOct;
            if (boxEnv1)
                oct += aEnv * (env1DepthPct * 0.01f) * 4.0f;
            oct += fEnv * (env2AmtPct * 0.01f) * 4.0f;
            if (boxOsc2)
                oct += w2out * (fmPct * 0.01f) * (fmDepthPct * 0.01f) * 6.0f;

            const float fc = clampFc(cutHz * std::pow(2.0f, oct), sampleRate);
            const float hpOct = boxEnv2 ? fEnv * (env2HpPct * 0.01f) * 4.0f : 0.0f;
            const float hpFc = clampFc(hpHz * std::pow(2.0f, hpOct), sampleRate);

            const float in = mix + fbLin * softClip(v.fbHold);
            const float g = std::tan(juce::MathConstants<float>::pi * static_cast<float>(fc / sampleRate));
            const float k = 1.0f / juce::jmax(0.5f, q);
            const float a1 = 1.0f / (1.0f + g * (g + k));
            const float a2 = g * a1;
            const float a3 = g * a2;
            const float v3 = in - v.ic2;
            const float v1 = a1 * v.ic1 + a2 * v3;
            const float v2 = v.ic2 + a2 * v.ic1 + a3 * v3;
            v.ic1 = sanitize(2.0f * v1 - v.ic1);
            v.ic2 = sanitize(2.0f * v2 - v.ic2);
            const float lp = v2;
            v.fbHold = lp;

            // One-pole high-pass stage (Env2 -> HP)
            const float hpCoef = std::exp(-kPi2 * static_cast<float>(hpFc / sampleRate));
            const float lp1 = v.hpState + (1.0f - hpCoef) * (in - v.hpState);
            v.hpState = sanitize(lp1);
            const float hpOut = in - v.hpState;

            const float amp = aEnv * aVel;
            mono += hpOut * amp;
        }

        // Global tremolo (Amp Mod) + master stage
        const float trem = 1.0f - (ampModPct * 0.01f) * 0.5f * (1.0f - lfo1Out);
        mono *= juce::jmax(0.0f, trem) * dbToLin(ampDb);

        // Equal-power pan (0=100L, 50=C, 100=100R)
        const float panPos = juce::jlimit(0.0f, 100.0f, pan) * 0.01f;
        const float angle = panPos * juce::MathConstants<float>::halfPi;
        float l = mono * std::cos(angle);
        float r = mono * std::sin(angle);

        // Mandatory output safety guard (AGENTS 7): NaN/Inf/out-of-range -> 0 / clamp.
        auto guard = [](float y)
        {
            if (!(y >= -2.0f && y <= 2.0f))
                return (y > 2.0f) ? 2.0f : (y < -2.0f) ? -2.0f : 0.0f;
            return y;
        };
        l = guard(l);
        r = guard(r);

        outL[s] = static_cast<Float>(l);
        if (outR != nullptr)
            outR[s] = static_cast<Float>(r);

        // Airwindows-style xorshift dither/denormal walk (AGENTS 4)
        fpdL ^= fpdL << 13;
        fpdL ^= fpdL >> 17;
        fpdL ^= fpdL << 5;
        fpdR ^= fpdR << 13;
        fpdR ^= fpdR >> 17;
        fpdR ^= fpdR << 5;
        outL[s] += static_cast<Float>(1.0e-20 * static_cast<float>(fpdL));
        if (outR != nullptr)
            outR[s] += static_cast<Float>(1.0e-20 * static_cast<float>(fpdR));
    }

    clockSamples += n;
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& m)
{
    processBlockInternal(b, m);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& b, juce::MidiBuffer& m)
{
    processBlockInternal(b, m);
}

// ---------------------------------------------------------------- state

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("HeroSynth");
    for (auto* p : getParameters())
        if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(id->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        if (!xml->hasTagName("HeroSynth"))
            return;
        for (auto* p : getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                p->setValue(static_cast<float>(xml->getDoubleAttribute(id->paramID,
                                                                       p->getDefaultValue())));
    }
}

// ---------------------------------------------------------------- components

namespace
{
class BoxControl final : public juce::Component, private juce::AudioProcessorParameter::Listener
{
public:
    BoxControl(HardwareLookAndFeel& lnf, juce::AudioProcessorParameter* p, const juce::String& txt,
               bool drop = false, bool en = true)
        : ui(lnf), param(p), label(txt), dropdown(drop), enabled(en)
    {
        setRepaintsOnMouseActivity(true);
        if (param != nullptr)
            param->addListener(this);
    }

    ~BoxControl() override
    {
        if (param != nullptr)
            param->removeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        juce::String text = label;
        bool active = false;

        if (param != nullptr)
        {
            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(param))
            {
                const auto last = static_cast<float>(choice->choices.size() - 1);
                const int idx = juce::jlimit(0, static_cast<int>(last),
                                             juce::roundToInt(param->getValue() * last));
                text = choice->choices[idx];
            }
            else
            {
                active = param->getValue() >= 0.5f;
                if (text.isEmpty())
                    text = param->getName(64);
            }
        }

        ui.drawBoxButton(g, getLocalBounds().toFloat(), text, active,
                         isMouseOverOrDragging(), enabled, dropdown);
    }

    void mouseDown(const juce::MouseEvent&) override
    {
        if (param == nullptr || !enabled)
            return;
        param->beginChangeGesture();
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(param))
        {
            const int count = choice->choices.size();
            const int cur = juce::jlimit(0, count - 1,
                                         juce::roundToInt(param->getValue() * static_cast<float>(count - 1)));
            param->setValueNotifyingHost(static_cast<float>((cur + 1) % count) / static_cast<float>(count - 1));
        }
        else
        {
            param->setValueNotifyingHost(param->getValue() >= 0.5f ? 0.0f : 1.0f);
        }
        param->endChangeGesture();
        repaint();
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            repaint();
    }

private:
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    HardwareLookAndFeel& ui;
    juce::AudioProcessorParameter* param;
    juce::String label;
    bool dropdown = false;
    bool enabled = true;
    std::atomic<bool> dirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BoxControl)
};

// Three-lamp waveform radio (OSC modules).
class WaveRadio final : public juce::Component, private juce::AudioProcessorParameter::Listener
{
public:
    WaveRadio(HardwareLookAndFeel& lnf, juce::AudioProcessorParameter& p) : ui(lnf), param(p)
    {
        setRepaintsOnMouseActivity(true);
        param.addListener(this);
    }

    ~WaveRadio() override { param.removeListener(this); }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin(16.0f, b.getHeight() - 2.0f);
        const float gap = (b.getWidth() - d * 3.0f) / 2.0f;
        const int sel = selectedIndex();
        for (int i = 0; i < 3; ++i)
        {
            const juce::Rectangle<float> cell(b.getX() + static_cast<float>(i) * (d + gap),
                                              b.getCentreY() - d * 0.5f, d, d);
            ui.drawIndicatorLamp(g, cell, sel == i,
                                 sel == i ? juce::Colour(0xFFE44C35) : juce::Colour(0xFFD9953B));
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin(16.0f, b.getHeight() - 2.0f);
        const float gap = (b.getWidth() - d * 3.0f) / 2.0f;
        for (int i = 0; i < 3; ++i)
        {
            const juce::Rectangle<float> cell(b.getX() + static_cast<float>(i) * (d + gap),
                                              b.getCentreY() - d * 0.5f, d, d);
            if (cell.contains(e.position))
            {
                param.beginChangeGesture();
                param.setValueNotifyingHost(static_cast<float>(i) / 2.0f);
                param.endChangeGesture();
                repaint();
                return;
            }
        }
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            repaint();
    }

private:
    int selectedIndex() const
    {
        return juce::jlimit(0, 2, juce::roundToInt(param.getValue() * 2.0f));
    }
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    HardwareLookAndFeel& ui;
    juce::AudioProcessorParameter& param;
    std::atomic<bool> dirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WaveRadio)
};

// Four-glyph waveform radio (LFO modules).
class GlyphRadio final : public juce::Component, private juce::AudioProcessorParameter::Listener
{
public:
    GlyphRadio(HardwareLookAndFeel& lnf, juce::AudioProcessorParameter& p) : ui(lnf), param(p)
    {
        setRepaintsOnMouseActivity(true);
        param.addListener(this);
    }

    ~GlyphRadio() override { param.removeListener(this); }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float cw = b.getWidth() / 4.0f;
        const int sel = selectedIndex();
        for (int i = 0; i < 4; ++i)
        {
            const juce::Rectangle<float> cell(b.getX() + static_cast<float>(i) * cw, b.getY(),
                                              cw - 2.0f, b.getHeight());
            const bool hot = cell.contains(mousePos) && isMouseOver();
            ui.drawBoxButton(g, cell, {}, sel == i, hot, true, false);
            ui.drawGlyph(g, cell.reduced(6.0f, 5.0f), static_cast<HardwareLookAndFeel::Glyph>(i),
                         sel == i || hot);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { mousePos = e.position; repaint(); }
    void mouseExit(const juce::MouseEvent&) override { mousePos = {}; repaint(); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const float cw = getLocalBounds().getWidth() / 4.0f;
        const int idx = juce::jlimit(0, 3, static_cast<int>(e.position.x / cw));
        param.beginChangeGesture();
        param.setValueNotifyingHost(static_cast<float>(idx) / 3.0f);
        param.endChangeGesture();
        repaint();
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            repaint();
    }

private:
    int selectedIndex() const
    {
        return juce::jlimit(0, 3, juce::roundToInt(param.getValue() * 3.0f));
    }
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    HardwareLookAndFeel& ui;
    juce::AudioProcessorParameter& param;
    juce::Point<float> mousePos;
    std::atomic<bool> dirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GlyphRadio)
};
} // namespace

// ---------------------------------------------------------------- editor

class PluginProcessor::Editor final : public BasePluginEditor
{
public:
    explicit Editor(PluginProcessor& owner)
        : BasePluginEditor(owner, CustomPanel {}), proc(owner)
    {
        auto get = [&owner](const char* id) -> juce::AudioProcessorParameter&
        {
            if (auto* p = owner.param(id))
                return *p;
            jassertfalse;
            static juce::AudioParameterFloat dummy { juce::ParameterID { "dummy", 1 }, "dummy",
                                                    juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f };
            return dummy;
        };
        auto place = [&](const char* id, const char* label, juce::Rectangle<int> r,
                         Knob style = Knob::Standard, bool fader = false)
        {
            placeControl(get(id), label, r, style, nullptr, fader);
        };
        auto box = [this, &get](const char* id, juce::Rectangle<int> r, bool dropdown = false,
                                const juce::String& placeholder = {})
        {
            auto* c = new BoxControl(hardware(), id != nullptr ? &get(id) : nullptr,
                                     placeholder.isNotEmpty() ? placeholder
                                         : (id != nullptr ? juce::String() : juce::String("-")),
                                     dropdown, id != nullptr);
            addAndMakeVisible(c);
            c->setBounds(r);
            boxes.push_back(c);
        };

        // ================= TOP ROW =================

        // --- OSC 1
        place("o1_tune", "Tune", { 22, 82, 54, 70 }, Knob::PointerIvory);
        box(nullptr, { 24, 157, 30, 17 }, false, "-");
        place("o1_fine", "Fine", { 22, 179, 54, 70 }, Knob::PointerIvory);
        place("o1_shape", "", { 94, 80, 76, 104 }, Knob::PointerIvory);
        box("o1_nudge", { 96, 189, 46, 17 });
        place("o1_sync", "Sync", { 176, 82, 54, 70 }, Knob::PointerBrown);
        {
            auto* radio = new WaveRadio(hardware(), get("o1_wave"));
            addAndMakeVisible(radio);
            radio->setBounds(232, 92, 58, 34);
            waveRadios.push_back(radio);
        }
        box("o1_off", { 176, 157, 40, 17 });
        place("o1_xmod", "XMod", { 176, 179, 54, 70 }, Knob::PointerBrown);

        // --- OSC 2
        place("o2_tune", "Tune", { 314, 82, 54, 70 }, Knob::PointerIvory);
        box(nullptr, { 316, 157, 30, 17 }, false, "-");
        place("o2_fine", "Fine", { 314, 179, 54, 70 }, Knob::PointerIvory);
        place("o2_shape", "", { 378, 80, 72, 104 }, Knob::PointerIvory);
        box("o2_off", { 382, 189, 44, 17 });
        {
            auto* radio = new WaveRadio(hardware(), get("o2_wave"));
            addAndMakeVisible(radio);
            radio->setBounds(456, 92, 40, 34);
            waveRadios.push_back(radio);
        }

        // --- NOISE / OSC 1 SUB
        place("noise_level", "", { 524, 82, 76, 80 }, Knob::SilverRed);
        box("sub_oct", { 524, 204, 44, 36 });

        // --- RING MOD
        box("ring_mode", { 630, 98, 56, 20 }, true);
        place("ring_drive", "Drive", { 690, 82, 56, 70 }, Knob::PointerBrown);
        box("ring_osc1", { 632, 226, 40, 17 });
        box("ring_osc2", { 688, 226, 40, 17 });

        // --- MIXER
        {
            const char* ids[6] { "mix_o1", "mix_o2", "mix_sub", "mix_noise", "mix_ring", "mix_fb" };
            const char* labels[6] { "Osc 1", "Osc 2", "Sub", "Noise", "Ring", "Feedb" };
            for (int i = 0; i < 6; ++i)
                place(ids[i], labels[i], { 768 + i * 40, 84, 36, 156 }, Knob::Standard, true);
        }

        // --- FILTER
        place("flt_cutoff", "Cutoff", { 1034, 80, 80, 96 }, Knob::PointerIvory);
        place("flt_amp", "Amp", { 1034, 182, 42, 58 }, Knob::FlutedSilver);
        place("flt_env1", "", { 1082, 182, 36, 58 }, Knob::PointerBlack);
        box("box_env1", { 1082, 246, 40, 17 });
        place("flt_reso", "Reso", { 1120, 84, 52, 68 }, Knob::PointerIvory);
        place("flt_fm", "FM", { 1120, 158, 52, 68 }, Knob::PointerBlue);
        box("box_osc2", { 1150, 252, 44, 17 });
        place("flt_fmdepth", "", { 1178, 198, 34, 50 }, Knob::PointerBlack);
        place("flt_hp", "HP", { 1178, 84, 34, 110 }, Knob::Standard, true);
        place("flt_amt", "Amt", { 1216, 84, 34, 110 }, Knob::Standard, true);
        place("flt_env2hp", "", { 1216, 198, 34, 50 }, Knob::PointerBlack);
        box("box_env2", { 1216, 252, 40, 17 });
        place("flt_keyf", "KeyF", { 1254, 84, 44, 68 }, Knob::PointerBlack);
        place("flt_pan", "Pan", { 1254, 158, 44, 68 }, Knob::PointerBlack);

        // ================= BOTTOM ROW =================

        // --- OSC MOD
        place("om_vibrato", "Vibrato", { 26, 308, 38, 124 }, Knob::Standard, true);
        place("om_pwm", "PWM", { 70, 308, 38, 124 }, Knob::Standard, true);
        box("om_src", { 26, 448, 64, 17 });

        // --- LFO 1
        box("lfo1_div", { 268, 306, 56, 20 }, true);
        place("lfo1_rate", "Rate", { 346, 306, 38, 124 }, Knob::Standard, true);
        place("lfo1_phase", "Phase", { 390, 306, 38, 124 }, Knob::Standard, true);
        place("lfo1_delay", "Delay", { 434, 306, 38, 124 }, Knob::Standard, true);
        {
            auto* radio = new GlyphRadio(hardware(), get("lfo1_wave"));
            addAndMakeVisible(radio);
            radio->setBounds(268, 332, 74, 28);
            glyphRadios.push_back(radio);
        }
        place("lfo1_ampmod", "Amp Mod", { 268, 414, 56, 58 }, Knob::PointerBrown);
        place("lfo1_mw", "", { 330, 414, 48, 58 }, Knob::PointerBlack);
        box("lfo1_mwbox", { 386, 448, 44, 17 });
        box(nullptr, { 436, 448, 30, 17 }, false, "-");

        // --- LFO 2
        box("lfo2_div", { 530, 306, 56, 20 }, true);
        place("lfo2_rate", "Rate", { 608, 306, 38, 124 }, Knob::Standard, true);
        place("lfo2_phase", "Phase", { 652, 306, 38, 124 }, Knob::Standard, true);
        place("lfo2_delay", "Delay", { 696, 306, 38, 124 }, Knob::Standard, true);
        {
            auto* radio = new GlyphRadio(hardware(), get("lfo2_wave"));
            addAndMakeVisible(radio);
            radio->setBounds(530, 332, 74, 28);
            glyphRadios.push_back(radio);
        }
        place("lfo2_ampmod", "Amp Mod", { 534, 414, 56, 58 }, Knob::PointerBrown);
        place("lfo2_mw", "", { 596, 414, 48, 58 }, Knob::PointerBlack);
        box("lfo2_mwbox", { 648, 448, 44, 17 });
        box(nullptr, { 698, 448, 30, 17 }, false, "-");

        // --- ENV 1
        place("env1_a", "A", { 782, 306, 36, 124 }, Knob::Standard, true);
        place("env1_d", "D", { 822, 306, 36, 124 }, Knob::Standard, true);
        place("env1_s", "S", { 862, 306, 36, 124 }, Knob::Standard, true);
        place("env1_fr", "F/R", { 902, 306, 36, 124 }, Knob::Standard, true);
        place("env1_r", "R", { 942, 306, 36, 124 }, Knob::Standard, true);
        place("env1_vel", "Vel", { 986, 306, 44, 64 }, Knob::PointerIvory);
        place("env1_time", "Time", { 986, 378, 44, 64 }, Knob::PointerIvory);
        box("env1_velon", { 986, 448, 44, 17 });

        // --- ENV 2
        place("env2_a", "A", { 1036, 306, 36, 124 }, Knob::Standard, true);
        place("env2_d", "D", { 1076, 306, 36, 124 }, Knob::Standard, true);
        place("env2_s", "S", { 1116, 306, 36, 124 }, Knob::Standard, true);
        place("env2_fr", "F/R", { 1156, 306, 36, 124 }, Knob::Standard, true);
        place("env2_r", "R", { 1196, 306, 36, 124 }, Knob::Standard, true);
        place("env2_vel", "Vel", { 1244, 306, 44, 64 }, Knob::PointerIvory);
        place("env2_time", "Time", { 1244, 378, 44, 64 }, Knob::PointerIvory);
        box("env2_velon", { 1244, 448, 44, 17 });

        setSize(1316, 486);
    }

    void paint(juce::Graphics& g) override
    {
        BasePluginEditor::paint(g);
        auto& ui = hardware();

        using F = HardwareLookAndFeel::Finish;

        // --- Module header bars ("hero lines") in muted earth tones
        ui.drawModuleHeader(g, { 14.0f, 60.0f, 284.0f, 17.0f }, "OSC 1", F::Brick);
        ui.drawModuleHeader(g, { 306.0f, 60.0f, 194.0f, 17.0f }, "OSC 2", F::Brick);
        ui.drawModuleHeader(g, { 510.0f, 60.0f, 104.0f, 17.0f }, "NOISE", F::Ochre);
        ui.drawModuleHeader(g, { 510.0f, 180.0f, 104.0f, 16.0f }, "OSC 1 SUB", F::Ochre);
        ui.drawModuleHeader(g, { 624.0f, 60.0f, 128.0f, 17.0f }, "RING MOD", F::Ochre);
        ui.drawModuleHeader(g, { 762.0f, 60.0f, 254.0f, 17.0f }, "MIXER", F::Graphite);

        const auto keyf = proc.param("flt_keyf");
        const auto trv = keyf != nullptr ? juce::roundToInt(keyf->getValue() * 12.0f) : 0;
        ui.drawModuleHeader(g, { 1026.0f, 60.0f, 276.0f, 17.0f }, "FILTER", F::Slate,
                            "TRV", juce::String(trv));

        ui.drawModuleHeader(g, { 14.0f, 284.0f, 236.0f, 17.0f }, "OSC MOD", F::Sage);
        ui.drawModuleHeader(g, { 260.0f, 284.0f, 252.0f, 17.0f }, "LFO 1", F::Sage, "GATE");
        ui.drawModuleHeader(g, { 522.0f, 284.0f, 242.0f, 17.0f }, "LFO 2", F::Sage, "GATE");
        ui.drawModuleHeader(g, { 774.0f, 284.0f, 244.0f, 17.0f }, "ENV 1", F::Ivory, "GATE");
        ui.drawModuleHeader(g, { 1028.0f, 284.0f, 274.0f, 17.0f }, "ENV 2", F::Ivory, "GATE");

        // --- Static silkscreen labels
        g.setColour(juce::Colour(0xFF9F9A8E));
        g.setFont(ui.makeMediumFont(10.0f));
        g.drawText("Mode", 630, 82, 60, 14, juce::Justification::centredLeft);
        g.drawText("Octave", 510, 246, 104, 14, juce::Justification::centred);

        // --- Ring mod: diode-bridge schematic
        {
            const juce::Point<float> top(688.0f, 156.0f), right(734.0f, 186.0f),
                                      bottom(688.0f, 216.0f), left(642.0f, 186.0f);
            juce::Path bridge;
            bridge.startNewSubPath(top);
            bridge.lineTo(right);
            bridge.lineTo(bottom);
            bridge.lineTo(left);
            bridge.closeSubPath();
            g.setColour(juce::Colour(0xFF9F9A8E));
            g.strokePath(bridge, juce::PathStrokeType(1.4f));
            // Two diode marks on the upper-left and lower-right edges.
            auto diode = [&](juce::Point<float> a, juce::Point<float> b)
            {
                const auto delta = b - a;
                const float len = juce::jmax(1.0e-6f, delta.getDistanceFromOrigin());
                const juce::Point<float> dir(delta.x / len, delta.y / len);
                const auto perp = juce::Point<float>(-dir.y, dir.x);
                const auto mid = a + delta * 0.5f;
                juce::Path tri;
                tri.startNewSubPath(mid + dir * 4.0f);
                tri.lineTo(mid - dir * 3.0f + perp * 4.0f);
                tri.lineTo(mid - dir * 3.0f - perp * 4.0f);
                tri.closeSubPath();
                g.fillPath(tri);
                g.drawLine({ mid - dir * 3.0f - perp * 4.0f, mid - dir * 3.0f + perp * 4.0f }, 1.4f);
            };
            diode(top, left);
            diode(right, bottom);
        }

        // --- Mixer: red dashed unity (0 dB) reference line across the faders
        {
            const float y = 114.0f;
            const float dashes[] { 6.0f, 5.0f };
            g.setColour(juce::Colour(0xFFE44C35).withAlpha(0.85f));
            g.drawDashedLine({ 766.0f, y, 1012.0f, y }, dashes, 2);
        }

        // --- Connector lines (label/control relations)
        ui.drawConnector(g, { 58.0f, 448.0f }, { 45.0f, 434.0f });                 // Osc Mod: SRC -> Vibrato
        ui.drawConnector(g, { 326.0f, 316.0f }, { 346.0f, 316.0f });               // LFO 1: division -> Rate
        ui.drawConnector(g, { 590.0f, 316.0f }, { 608.0f, 316.0f });               // LFO 2: division -> Rate
        ui.drawConnector(g, { 652.0f, 226.0f }, { 666.0f, 212.0f });               // Ring: OSC1 -> bridge
        ui.drawConnector(g, { 708.0f, 226.0f }, { 710.0f, 212.0f });               // Ring: OSC2 -> bridge
        ui.drawConnector(g, { 1102.0f, 246.0f }, { 1100.0f, 240.0f });             // Filter: ENV1 box -> knob
        ui.drawConnector(g, { 1236.0f, 252.0f }, { 1233.0f, 248.0f });             // Filter: ENV2 box -> knob
        ui.drawConnector(g, { 1146.0f, 226.0f }, { 1172.0f, 244.0f });             // Filter: FM -> OSC2 box
        g.setColour(juce::Colour(0xFF9F9A8E));
        g.setFont(ui.makeMediumFont(10.0f));
        // Wave glyph beside the FM routing box
        ui.drawGlyph(g, { 1124.0f, 252.0f, 18.0f, 12.0f }, HardwareLookAndFeel::Glyph::Saw, false);

        ui.drawConnector(g, { 920.0f, 434.0f }, { 986.0f, 456.0f },
                         HardwareLookAndFeel::Glyph::Sine);                          // ENV 1: F/R -> VEL
        ui.drawConnector(g, { 1174.0f, 434.0f }, { 1244.0f, 456.0f },
                         HardwareLookAndFeel::Glyph::Sine);                          // ENV 2: F/R -> VEL
    }

    void refreshMeters() override
    {
        for (auto* b : boxes)
            b->syncIfDirty();
        for (auto* r : waveRadios)
            r->syncIfDirty();
        for (auto* r : glyphRadios)
            r->syncIfDirty();
    }

private:
    PluginProcessor& proc;
    std::vector<BoxControl*> boxes;
    std::vector<WaveRadio*> waveRadios;
    std::vector<GlyphRadio*> glyphRadios;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
