#include "PluginProcessor.h"
#include "CrimsonDemonEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

const juce::StringArray kWaveChoices { "Saw", "Square", "Triangle", "Sine", "Noise" };

inline double polyBlep(double t, double dt) noexcept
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

inline double polyBlamp(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5)
        return 0.0;
    if (t < dt)
    {
        const double u = t / dt - 1.0;
        return -dt * (u * u * u) / 3.0;
    }
    if (t > 1.0 - dt)
    {
        const double u = (t - 1.0) / dt + 1.0;
        return dt * (u * u * u) / 3.0;
    }
    return 0.0;
}

inline double midiNoteToHz(int note) noexcept
{
    return 440.0 * std::pow(2.0, (static_cast<double>(note) - 69.0) / 12.0);
}

// Bounded Explosion shaper: odd, unity at small signal, asymptote at 1.4.
// Returns the shaped *mono* bus; the caller still pans, so the per-voice
// contribution is scaled to maxVoices to keep a full chord inside the
// [-1, 1] float headroom before the final clamp [docs/audio-safety.md].
inline double detonateShape(double x, double drive) noexcept
{
    const double ceiling = 1.4;
    const double shaped = ceiling * x / std::sqrt(ceiling * ceiling + x * x);
    return x + drive * (shaped - x);
}

constexpr double kVoiceHeadroom = 1.0 / static_cast<double>(8); // 8 voices [DESIGN]
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto pctAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("%")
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

    const auto signedPctAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("%")
        .withStringFromValueFunction([](float v, int)
        {
            const int pct = juce::roundToInt(v * 100.0f);
            return (pct > 0 ? "+" : "") + juce::String(pct) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });

    const auto semiAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("st")
        .withStringFromValueFunction([](float v, int)
        {
            const int st = juce::roundToInt(v);
            return (st > 0 ? "+" : "") + juce::String(st) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto centsAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("ct")
        .withStringFromValueFunction([](float v, int)
        {
            const int ct = juce::roundToInt(v);
            return (ct > 0 ? "+" : "") + juce::String(ct) + " ct";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto freqAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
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
            return trimmed.getFloatValue();
        });

    const auto msAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("ms")
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 2) + " s";
            return juce::String(juce::roundToInt(v)) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("ms"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            if (trimmed.endsWithIgnoreCase("s"))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() * 1000.0f;
            return trimmed.getFloatValue();
        });

    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("dB")
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto qAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("Q")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Q";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto lfoHzAttrs = juce::AudioParameterFloatAttributes()
        .withLabel("Hz")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    // Power-skewed range whose knob centre (normalised 0.5) is a chosen raw
    // value. The centre must be strictly interior (JUCE jasserts it); the skew
    // is a power law, not a logarithmic taper [docs/parameter-rules.md §3.1].
    const auto skewed = [](float start, float end, float centre)
    {
        juce::NormalisableRange<float> range(start, end);
        range.setSkewForCentre(centre);
        return range;
    };

    // Megumin — oscillators and Explosion drive.
    auto megumin = std::make_unique<juce::AudioProcessorParameterGroup>("megumin", "Megumin", "|");
    auto osc1Wave = std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("osc1_wave", 1), "Wave", kWaveChoices, 0);
    auto osc1Semi = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("osc1_semi", 1), "Semi",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 1.0f), 0.0f, semiAttrs);
    auto osc1Level = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("osc1_level", 1), "Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.65f, pctAttrs);
    auto osc2Wave = std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("osc2_wave", 1), "Wave", kWaveChoices, 0);
    auto osc2Semi = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("osc2_semi", 1), "Semi",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 1.0f), 0.0f, semiAttrs);
    auto osc2Fine = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("osc2_fine", 1), "Fine",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 1.0f), 0.0f, centsAttrs);
    auto osc2Level = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("osc2_level", 1), "Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.55f, pctAttrs);
    auto detonate = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("detonate", 1), "Detonate",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.15f, pctAttrs);

    osc1WaveParam = osc1Wave.get();
    osc1SemiParam = osc1Semi.get();
    osc1LevelParam = osc1Level.get();
    osc2WaveParam = osc2Wave.get();
    osc2SemiParam = osc2Semi.get();
    osc2FineParam = osc2Fine.get();
    osc2LevelParam = osc2Level.get();
    detonateParam = detonate.get();

    megumin->addChild(std::move(osc1Wave));
    megumin->addChild(std::move(osc1Semi));
    megumin->addChild(std::move(osc1Level));
    megumin->addChild(std::move(osc2Wave));
    megumin->addChild(std::move(osc2Semi));
    megumin->addChild(std::move(osc2Fine));
    megumin->addChild(std::move(osc2Level));
    megumin->addChild(std::move(detonate));
    addParameterGroup(std::move(megumin));

    // Darkness — guard filter.
    auto darkness = std::make_unique<juce::AudioProcessorParameterGroup>("darkness", "Darkness", "|");
    auto cutoff = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("flt_cutoff", 1), "Cutoff",
        skewed(40.0f, 18000.0f, 1200.0f), 1200.0f, freqAttrs);
    auto reso = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("flt_reso", 1), "Reso",
        juce::NormalisableRange<float>(0.71f, 3.0f, 0.0f), 0.71f, qAttrs);
    auto keyTrk = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("flt_keytrk", 1), "Key Trk",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);
    auto fltEnv = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("flt_env", 1), "Env Amt",
        juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.25f, signedPctAttrs);

    cutoffParam = cutoff.get();
    resoParam = reso.get();
    keyTrkParam = keyTrk.get();
    fltEnvParam = fltEnv.get();

    darkness->addChild(std::move(cutoff));
    darkness->addChild(std::move(reso));
    darkness->addChild(std::move(keyTrk));
    darkness->addChild(std::move(fltEnv));
    addParameterGroup(std::move(darkness));

    // Aqua — blessing chorus.
    auto aqua = std::make_unique<juce::AudioProcessorParameterGroup>("aqua", "Aqua", "|");
    auto choRate = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("cho_rate", 1), "Rate",
        skewed(0.05f, 8.0f, 0.8f), 0.8f, lfoHzAttrs);
    auto choDepth = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("cho_depth", 1), "Depth",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.25f, pctAttrs);
    auto choMix = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("cho_mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.30f, pctAttrs);

    choRateParam = choRate.get();
    choDepthParam = choDepth.get();
    choMixParam = choMix.get();

    aqua->addChild(std::move(choRate));
    aqua->addChild(std::move(choDepth));
    aqua->addChild(std::move(choMix));
    addParameterGroup(std::move(aqua));

    // Kazuma — luck envelope and master.
    auto kazuma = std::make_unique<juce::AudioProcessorParameterGroup>("kazuma", "Kazuma", "|");
    auto attack = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("env_att", 1), "Attack",
        skewed(1.0f, 2000.0f, 8.0f), 8.0f, msAttrs);
    auto decay = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("env_dec", 1), "Decay",
        skewed(5.0f, 3000.0f, 160.0f), 160.0f, msAttrs);
    auto sustain = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("env_sus", 1), "Sustain",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.70f, pctAttrs);
    auto release = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("env_rel", 1), "Release",
        skewed(10.0f, 4000.0f, 90.0f), 90.0f, msAttrs);
    auto glide = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("glide", 1), "Glide",
        skewed(0.0f, 400.0f, 45.0f), 0.0f, msAttrs);
    auto volume = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("volume", 1), "Volume",
        juce::NormalisableRange<float>(-24.0f, 6.0f, 0.1f), 0.0f, dbAttrs);

    attackParam = attack.get();
    decayParam = decay.get();
    sustainParam = sustain.get();
    releaseParam = release.get();
    glideParam = glide.get();
    volumeParam = volume.get();

    kazuma->addChild(std::move(attack));
    kazuma->addChild(std::move(decay));
    kazuma->addChild(std::move(sustain));
    kazuma->addChild(std::move(release));
    kazuma->addChild(std::move(glide));
    kazuma->addChild(std::move(volume));
    addParameterGroup(std::move(kazuma));

    resetVoices();
    resetSmoothersFromParams();
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::Voice::reset()
{
    active = false;
    note = 60;
    noteAge = 0;
    velocity = 1.0;
    noteFreq = 261.63;
    freq = 261.63;
    keyFreq = -1.0;
    keyTrk = 0.0;
    keyFactor = 1.0;
    phase1 = 0.0;
    phase2 = 0.0;
    noise1 = 0.0;
    noise2 = 0.0;
    rng1 = 0x1234567u;
    rng2 = 0x7654321u;
    wave1 = 0;
    wave2 = 0;
    wave1Prev = 0;
    wave2Prev = 0;
    wave1Fade = 1.0;
    wave2Fade = 1.0;
    panL = 0.7071;
    panR = 0.7071;
    sustained = false;
    stage = Stage::idle;
    env = 0.0;
    releaseStart = 0.0;
    releaseDb = 0.0;
    filter.reset();
}

double PluginProcessor::waveSample(int wave, double phase, double dt, double& noiseState,
                                   uint32_t& rng, double noiseCoef) noexcept
{
    switch (wave)
    {
        case 0: // Saw
            return 2.0 * phase - 1.0 - polyBlep(phase, dt);

        case 1: // Square
        {
            double s = (phase < 0.5) ? 1.0 : -1.0;
            s += polyBlep(phase, dt);
            double pp = phase + 0.5;
            if (pp >= 1.0)
                pp -= 1.0;
            s -= polyBlep(pp, dt);
            return s;
        }

        case 2: // Triangle
        {
            double s = (phase < 0.5) ? (4.0 * phase - 1.0) : (3.0 - 4.0 * phase);
            s += 8.0 * polyBlamp(phase, dt);
            double pm = phase + 0.5;
            if (pm >= 1.0)
                pm -= 1.0;
            s -= 8.0 * polyBlamp(pm, dt);
            return s;
        }

        case 3: // Sine
            return std::sin(kTwoPi * phase);

        case 4: // Noise
        default:
        {
            uint32_t r = rng;
            r ^= r << 13;
            r ^= r >> 17;
            r ^= r << 5;
            rng = r;
            const double white = (static_cast<double>(r >> 8) * (1.0 / 16777216.0)) * 2.0 - 1.0;
            noiseState += noiseCoef * (white - noiseState);
            return noiseState;
        }
    }
}

void PluginProcessor::resetSmoothersFromParams()
{
    osc1RatioS.reset(std::pow(2.0, static_cast<double>(osc1SemiParam->get()) / 12.0));
    osc2RatioS.reset(std::pow(2.0, (static_cast<double>(osc2SemiParam->get())
                                    + static_cast<double>(osc2FineParam->get()) * 0.01) / 12.0));
    osc1LevelS.reset(static_cast<double>(osc1LevelParam->get()));
    osc2LevelS.reset(static_cast<double>(osc2LevelParam->get()));
    detonateS.reset(static_cast<double>(detonateParam->get()));
    cutoffS.reset(static_cast<double>(cutoffParam->get()));
    resoS.reset(static_cast<double>(resoParam->get()));
    keyTrkS.reset(static_cast<double>(keyTrkParam->get()));
    fltEnvS.reset(static_cast<double>(fltEnvParam->get()));
    choRateS.reset(static_cast<double>(choRateParam->get()));
    choDepthS.reset(static_cast<double>(choDepthParam->get()));
    choMixS.reset(static_cast<double>(choMixParam->get()));
    attackS.reset(static_cast<double>(attackParam->get()));
    decayS.reset(static_cast<double>(decayParam->get()));
    sustainS.reset(static_cast<double>(sustainParam->get()));
    releaseS.reset(static_cast<double>(releaseParam->get()));
    glideS.reset(static_cast<double>(glideParam->get()));
    volumeS.reset(juce::Decibels::decibelsToGain(static_cast<double>(volumeParam->get()), -100.0));
}

void PluginProcessor::resetVoices()
{
    for (auto& v : voices)
        v.reset();

    voiceCounter = 0;
    sustainPedal = false;
    pitchBendSemis = 0.0;
    lastFreq = 0.0;
    chorusPhase = 0.0;
    if (dspPrepared)
    {
        chorusL.reset();
        chorusR.reset();
    }
    for (auto& sample : scopeBuffer)
        sample.store(0.0f, std::memory_order_relaxed);
    scopeHead.store(0, std::memory_order_relaxed);
    activeVoiceMask.store(0, std::memory_order_relaxed);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    const auto blockSize = static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock));
    const juce::dsp::ProcessSpec spec { currentSampleRate, blockSize, 1 };

    for (auto& v : voices)
    {
        v.filter.prepare(spec);
        v.filter.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    }

    const int maxDelay = static_cast<int>(std::ceil(0.05 * currentSampleRate)) + 2;
    chorusL.setMaximumDelayInSamples(maxDelay);
    chorusR.setMaximumDelayInSamples(maxDelay);
    chorusL.prepare(spec);
    chorusR.prepare(spec);

    dspPrepared = true;
    resetVoices();
    resetSmoothersFromParams();
}

void PluginProcessor::releaseResources()
{
    resetVoices();
}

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

void PluginProcessor::startVoice(int noteNumber, float velocity)
{
    int idx = -1;

    for (int i = 0; i < maxVoices; ++i)
    {
        if (voices[static_cast<size_t>(i)].active && voices[static_cast<size_t>(i)].note == noteNumber)
        {
            idx = i;
            break;
        }
    }

    if (idx < 0)
    {
        for (int i = 0; i < maxVoices; ++i)
        {
            if (!voices[static_cast<size_t>(i)].active)
            {
                idx = i;
                break;
            }
        }
    }

    if (idx < 0)
    {
        uint64_t oldest = ~0ull;
        for (int i = 0; i < maxVoices; ++i)
        {
            if (voices[static_cast<size_t>(i)].noteAge < oldest)
            {
                oldest = voices[static_cast<size_t>(i)].noteAge;
                idx = i;
            }
        }
    }

    auto& v = voices[static_cast<size_t>(idx)];
    if (!v.active)
        v.reset();

    const double newFreq = midiNoteToHz(noteNumber);
    v.active = true;
    v.note = noteNumber;
    v.noteAge = ++voiceCounter;
    v.velocity = juce::jlimit(0.05, 1.0, static_cast<double>(velocity));
    v.noteFreq = newFreq;
    v.freq = (glideS.cur > 0.5 && lastFreq > 0.0) ? lastFreq : newFreq;
    v.keyFreq = -1.0;
    v.keyTrk = keyTrkS.cur;
    v.keyFactor = std::pow(newFreq / 261.63, keyTrkS.cur);
    v.stage = Voice::Stage::attack;
    v.env = 0.0;
    v.releaseStart = 0.0;
    v.releaseDb = 0.0;
    v.sustained = false;
    v.wave1 = osc1WaveParam->getIndex();
    v.wave2 = osc2WaveParam->getIndex();
    v.wave1Prev = v.wave1;
    v.wave2Prev = v.wave2;
    v.wave1Fade = 1.0;
    v.wave2Fade = 1.0;

    // Spread the first voices of a chord across the stereo field so the party
    // reads as four parts; the 12-tone chromatic pan law below still applies
    // once the voices are all sounding.
    double pan = juce::jlimit(-0.75, 0.75, static_cast<double>(noteNumber - 60) / 36.0);
    if (idx < 4)
        pan = -0.6 + 0.4 * static_cast<double>(idx);
    const double angle = (pan + 1.0) * kPi * 0.25;
    v.panL = std::cos(angle);
    v.panR = std::sin(angle);

    lastFreq = newFreq;
}

void PluginProcessor::releaseVoice(int noteNumber)
{
    for (auto& v : voices)
    {
        if (v.active && v.note == noteNumber && v.stage != Voice::Stage::release)
        {
            if (sustainPedal)
            {
                v.sustained = true;
            }
            else
            {
                v.stage = Voice::Stage::release;
                v.releaseStart = v.env;
                v.releaseDb = 0.0;
            }
        }
    }
}

void PluginProcessor::handleMidi(const juce::MidiMessage& message)
{
    if (message.isNoteOn())
    {
        if (message.getFloatVelocity() <= 0.0f)
            releaseVoice(message.getNoteNumber());
        else
            startVoice(message.getNoteNumber(), message.getFloatVelocity());
    }
    else if (message.isNoteOff())
    {
        releaseVoice(message.getNoteNumber());
    }
    else if (message.isPitchWheel())
    {
        const double norm = (static_cast<double>(message.getPitchWheelValue()) - 8192.0) / 8192.0;
        pitchBendSemis = juce::jlimit(-2.0, 2.0, norm * 2.0);
    }
    else if (message.isController())
    {
        const int cc = message.getControllerNumber();
        if (cc == 64)
        {
            const bool down = message.getControllerValue() >= 64;
            if (!down && sustainPedal)
            {
                for (auto& v : voices)
                {
                    if (v.active && v.sustained)
                    {
                        v.sustained = false;
                        v.stage = Voice::Stage::release;
                        v.releaseStart = v.env;
                        v.releaseDb = 0.0;
                    }
                }
            }
            sustainPedal = down;
        }
        else if (cc == 120 || cc == 123)
        {
            resetVoices();
        }
    }
    else if (message.isAllNotesOff() || message.isAllSoundOff())
    {
        resetVoices();
    }
}

void PluginProcessor::drainMidi(const juce::MidiBuffer& midiMessages)
{
    for (auto it = midiMessages.cbegin(); it != midiMessages.cend(); ++it)
        handleMidi((*it).getMessage());
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processAudio(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    processAudio(buffer, midiMessages);
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    buffer.clear();

    auto* outBus = getBus(false, 0);
    if (numSamples <= 0 || outBus == nullptr || !outBus->isEnabled())
    {
        drainMidi(midiMessages);
        return;
    }

    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int numOutChannels = mainOutput.getNumChannels();
    if (numOutChannels <= 0)
    {
        drainMidi(midiMessages);
        return;
    }

    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numOutChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    const double sr = currentSampleRate;
    const double smoothCoef = 1.0 - std::exp(-1.0 / (kSmoothTime * sr));
    const double waveFadeInc = 1.0 / (kWaveFadeTime * sr);
    const double noiseCoef = 1.0 - std::exp(-kTwoPi * 6000.0 / sr);
    const double pitchRatio = std::pow(2.0, pitchBendSemis / 12.0);

    const int wave1Target = osc1WaveParam->getIndex();
    const int wave2Target = osc2WaveParam->getIndex();
    const double osc1RatioTarget = std::pow(2.0, static_cast<double>(osc1SemiParam->get()) / 12.0);
    const double osc2RatioTarget = std::pow(2.0, (static_cast<double>(osc2SemiParam->get())
                                                + static_cast<double>(osc2FineParam->get()) * 0.01) / 12.0);
    const double osc1LevelTarget = static_cast<double>(osc1LevelParam->get());
    const double osc2LevelTarget = static_cast<double>(osc2LevelParam->get());
    const double detonateTarget = static_cast<double>(detonateParam->get());
    const double cutoffTarget = static_cast<double>(cutoffParam->get());
    const double resoTarget = static_cast<double>(resoParam->get());
    const double keyTrkTarget = static_cast<double>(keyTrkParam->get());
    const double fltEnvTarget = static_cast<double>(fltEnvParam->get());
    const double choRateTarget = static_cast<double>(choRateParam->get());
    const double choDepthTarget = static_cast<double>(choDepthParam->get());
    const double choMixTarget = static_cast<double>(choMixParam->get());
    const double attackTarget = static_cast<double>(attackParam->get());
    const double decayTarget = static_cast<double>(decayParam->get());
    const double sustainTarget = static_cast<double>(sustainParam->get());
    const double releaseTarget = static_cast<double>(releaseParam->get());
    const double glideTarget = static_cast<double>(glideParam->get());
    const double volumeTarget = juce::Decibels::decibelsToGain(static_cast<double>(volumeParam->get()), -100.0);

    for (auto& v : voices)
    {
        if (v.wave1 != wave1Target)
        {
            v.wave1Prev = v.wave1;
            v.wave1 = wave1Target;
            v.wave1Fade = 0.0;
        }
        if (v.wave2 != wave2Target)
        {
            v.wave2Prev = v.wave2;
            v.wave2 = wave2Target;
            v.wave2Fade = 0.0;
        }
    }

    auto midiIt = midiMessages.cbegin();
    const auto midiEnd = midiMessages.cend();

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidi((*midiIt).getMessage());
            ++midiIt;
        }

        const double osc1Ratio = osc1RatioS.next(osc1RatioTarget, smoothCoef);
        const double osc2Ratio = osc2RatioS.next(osc2RatioTarget, smoothCoef);
        const double osc1Level = osc1LevelS.next(osc1LevelTarget, smoothCoef);
        const double osc2Level = osc2LevelS.next(osc2LevelTarget, smoothCoef);
        const double detonate = detonateS.next(detonateTarget, smoothCoef);
        const double cutoff = cutoffS.next(cutoffTarget, smoothCoef);
        const double reso = resoS.next(resoTarget, smoothCoef);
        const double keyTrk = keyTrkS.next(keyTrkTarget, smoothCoef);
        const double fltEnv = fltEnvS.next(fltEnvTarget, smoothCoef);
        const double choRate = choRateS.next(choRateTarget, smoothCoef);
        const double choDepth = choDepthS.next(choDepthTarget, smoothCoef);
        const double choMix = choMixS.next(choMixTarget, smoothCoef);
        const double attackMs = attackS.next(attackTarget, smoothCoef);
        const double decayMs = decayS.next(decayTarget, smoothCoef);
        const double sustainLevel = sustainS.next(sustainTarget, smoothCoef);
        const double releaseMs = releaseS.next(releaseTarget, smoothCoef);
        const double glideMs = glideS.next(glideTarget, smoothCoef);
        const double volumeGain = volumeS.next(volumeTarget, smoothCoef);

        const double attackInc = 1.0 / (std::max(0.001, attackMs * 0.001) * sr);
        const double decayCoef = 1.0 - std::exp(-4.5 / (std::max(0.005, decayMs * 0.001) * sr));
        // A -54 dB decay in exactly the knob's own time, in the decibel domain:
        // the release level falls linearly at 54 dB per `release_ms`. A
        // linear-exponential decay reaches -54 dB *early* for fast releases,
        // because a bipolar waveform's zero crossings fall faster than its
        // envelope; the dB ramp keeps the reported time honest. The rate is
        // derived from the already-smoothed `releaseMs`, so moving the knob
        // mid-release glides instead of snapping.
        const double releaseDbPerMs = -54.0 / std::max(0.010, releaseMs);
        const double releaseDbPerSample = releaseDbPerMs * 1000.0 / sr;
        const double glideCoef = (glideMs > 0.5)
            ? (1.0 - std::exp(-4.6 / (glideMs * 0.001 * sr)))
            : 1.0;

        double sumL = 0.0;
        double sumR = 0.0;

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            switch (v.stage)
            {
                case Voice::Stage::attack:
                    v.env += attackInc;
                    if (v.env >= 1.0)
                    {
                        v.env = 1.0;
                        v.stage = Voice::Stage::decay;
                    }
                    break;

                case Voice::Stage::decay:
                    v.env += decayCoef * (sustainLevel - v.env);
                    // Arrive at sustain when the step is negligible *or* the
                    // envelope has effectively stopped moving. An absolute
                    // threshold alone would stall a decay that starts below the
                    // threshold (fast release after a short note), and a
                    // velocity-scaled threshold would still stall for low
                    // velocities. The floor is 1e-5 = -100 dB, below which the
                    // sustain hold contributes nothing audible.
                    if (std::abs(v.env - sustainLevel) < 1.0e-5)
                        v.stage = Voice::Stage::sustain;
                    break;

                case Voice::Stage::sustain:
                    v.env = sustainLevel;
                    break;

                case Voice::Stage::release:
                    // dB-domain ramp: -54 dB in `release_ms`; the voice is freed
                    // at the -60 dB floor (1.11x the reported time).
                    v.releaseDb += releaseDbPerSample;
                    if (v.releaseDb <= -60.0)
                    {
                        v.reset();
                        continue;
                    }
                    v.env = v.releaseStart * juce::Decibels::decibelsToGain(v.releaseDb, -120.0);
                    break;

                case Voice::Stage::idle:
                default:
                    continue;
            }

            if (glideCoef < 1.0)
                v.freq += glideCoef * (v.noteFreq - v.freq);
            else
                v.freq = v.noteFreq;

            const double f1 = std::clamp(v.freq * osc1Ratio * pitchRatio, 1.0, 0.45 * sr);
            const double f2 = std::clamp(v.freq * osc2Ratio * pitchRatio, 1.0, 0.45 * sr);
            const double dt1 = f1 / sr;
            const double dt2 = f2 / sr;

            v.phase1 += dt1;
            if (v.phase1 >= 1.0)
                v.phase1 -= 1.0;
            v.phase2 += dt2;
            if (v.phase2 >= 1.0)
                v.phase2 -= 1.0;

            if (v.wave1Fade < 1.0)
                v.wave1Fade = std::min(1.0, v.wave1Fade + waveFadeInc);
            if (v.wave2Fade < 1.0)
                v.wave2Fade = std::min(1.0, v.wave2Fade + waveFadeInc);

            double s1 = waveSample(v.wave1, v.phase1, dt1, v.noise1, v.rng1, noiseCoef);
            double s2 = waveSample(v.wave2, v.phase2, dt2, v.noise2, v.rng2, noiseCoef);
            if (v.wave1Fade < 1.0)
                s1 = s1 * v.wave1Fade
                   + waveSample(v.wave1Prev, v.phase1, dt1, v.noise1, v.rng1, noiseCoef) * (1.0 - v.wave1Fade);
            if (v.wave2Fade < 1.0)
                s2 = s2 * v.wave2Fade
                   + waveSample(v.wave2Prev, v.phase2, dt2, v.noise2, v.rng2, noiseCoef) * (1.0 - v.wave2Fade);

            // Per-voice headroom is applied *before* the resonant filter: the
            // TPT state is bounded by Q times its input (max 3.0 x 0.25 = 0.75,
            // inside the DSP_RULES.md §4 ceiling of 2.0), and because the filter
            // is linear this is sonically identical to scaling after it.
            const double mix = (s1 * osc1Level + s2 * osc2Level) * kVoiceHeadroom;

            if (v.keyFreq != v.noteFreq || std::abs(v.keyTrk - keyTrk) > 1.0e-9)
            {
                v.keyFreq = v.noteFreq;
                v.keyTrk = keyTrk;
                v.keyFactor = std::pow(v.noteFreq / 261.63, keyTrk);
            }

            const double envToCut = std::pow(2.0, v.env * fltEnv * 4.0);
            const double cutoffHz = std::clamp(cutoff * v.keyFactor * envToCut, 20.0, 0.44 * sr);
            v.filter.setCutoffFrequency(cutoffHz);
            v.filter.setResonance(std::max(0.1, reso));
            const double filtered = v.filter.processSample(0, mix);

            const double amp = v.env * v.velocity;
            sumL += filtered * amp * v.panL;
            sumR += filtered * amp * v.panR;
        }

        sumL = detonateShape(sumL, detonate);
        sumR = detonateShape(sumR, detonate);

        chorusPhase += choRate / sr;
        if (chorusPhase >= 1.0)
            chorusPhase -= 1.0;

        // Bias the modulated delay to half the modulation depth so the delayed
        // copy is never the dry signal (which would smear the direct sound).
        // The full 0...12 ms span [DESIGN] is preserved; only its centre moves.
        const double depthSamples = 0.012 * sr * choDepth;
        const double centre = 0.5 * depthSamples;
        chorusL.setDelay(juce::jmax(1.0, centre + depthSamples * (0.5 * std::sin(kTwoPi * chorusPhase))));
        chorusR.setDelay(juce::jmax(1.0, centre + depthSamples * (0.5 * std::sin(kTwoPi * chorusPhase + kPi * 0.5))));
        chorusL.pushSample(0, sumL);
        chorusR.pushSample(0, sumR);
        const double wetL = chorusL.popSample(0);
        const double wetR = chorusR.popSample(0);

        double finalL = sumL + choMix * (wetL - sumL);
        double finalR = sumR + choMix * (wetR - sumR);

        finalL *= volumeGain;
        finalR *= volumeGain;

        if (!(finalL >= -100.0 && finalL <= 100.0))
            finalL = 0.0;
        if (!(finalR >= -100.0 && finalR <= 100.0))
            finalR = 0.0;

        finalL = juce::jlimit(-2.0, 2.0, finalL);
        finalR = juce::jlimit(-2.0, 2.0, finalR);

        if (outR != nullptr)
        {
            outL[i] = static_cast<SampleType>(finalL);
            outR[i] = static_cast<SampleType>(finalR);
        }
        else
        {
            outL[i] = static_cast<SampleType>(0.5 * (finalL + finalR));
        }

        const int head = scopeHead.fetch_add(1, std::memory_order_relaxed) & (scopeCapacity - 1);
        scopeBuffer[static_cast<size_t>(head)].store(static_cast<float>(finalL), std::memory_order_relaxed);
    }

    while (midiIt != midiEnd)
    {
        handleMidi((*midiIt).getMessage());
        ++midiIt;
    }

    uint32_t mask = 0;
    for (int i = 0; i < maxVoices; ++i)
        if (voices[static_cast<size_t>(i)].active)
            mask |= (1u << static_cast<uint32_t>(i));
    activeVoiceMask.store(mask, std::memory_order_relaxed);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new CrimsonDemonEditor(*this);
}

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
#if defined(CRIMSONDEMON_WANTS_MIDI_INPUT)
    return true;
#else
    return CRIMSONDEMON_IS_MIDI_INSTRUMENT;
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
    // Steinberg's VST3 validator fails plugins whose single default program has no name.
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("crimsondemon");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("crimsondemon"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float value = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    param->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
                }
            }
        }
        resetVoices();
        resetSmoothersFromParams();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
