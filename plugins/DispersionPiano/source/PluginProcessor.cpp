#include "PluginProcessor.h"
#include "DispersionPianoEditor.h"
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>

namespace
{
double parseNumericText(const juce::String& text, double minVal, double maxVal)
{
    auto trimmed = text.trim();
    // Strip common units cleanly so user-typed values like "4.5 s", "-6 dB", "75%" parse accurately
    const double val = trimmed.getDoubleValue();
    if (!dispersion::isFiniteDouble(val))
        return minVal;
    return std::clamp(val, minVal, maxVal);
}

juce::NormalisableRange<float> makeSkewedRange(float start, float end, float interval, float centre)
{
    juce::NormalisableRange<float> r(start, end, interval);
    r.setSkewForCentre(centre);
    return r;
}

juce::AudioParameterFloat* makePercentParam(const char* id, const char* name, float defaultPct,
                                            float minPct = 0.0f, float maxPct = 100.0f,
                                            float skewCentre = -1.0f)
{
    juce::NormalisableRange<float> range(minPct, maxPct, 0.1f);
    if (skewCentre > minPct && skewCentre < maxPct)
        range.setSkewForCentre(skewCentre);
    return new juce::AudioParameterFloat(
        juce::ParameterID(id, 1),
        name,
        range,
        defaultPct,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " %"; })
            .withValueFromStringFunction([minPct, maxPct](const juce::String& s)
            {
                return static_cast<float>(parseNumericText(s, minPct, maxPct));
            }));
}

struct PresetData
{
    const char* name;
    float hardness, mass, scrape, pulsePhase, strikePos;
    float stiffness;
    int stages;
    float decay, damping, keytrackDamp;
    float drive, asymmetry, curve, velDrive;
    float wear, pitchDrift, dampDrift, chaosRate, chaosSpread;
    float velHardness, unisonDetune;
    int transpose;
    float gainDb;
};

constexpr std::array<PresetData, PluginProcessor::kNumPresets> kPresets {{
    {
        "Default Piano",
        50.0f, 50.0f, 12.0f, 30.0f, 0.22f,
        0.14f, 4, 4.50f, 30.0f, 25.0f,
        0.0f, 0.0f, 25.0f, 0.0f,
        8.0f, 25.0f, 25.0f, 0.45f, 65.0f,
        65.0f, 0.6f, 0, 0.0f
    },
    {
        "Concert Felt",
        24.0f, 68.0f, 10.0f, 18.0f, 0.24f,
        0.08f, 2, 5.20f, 52.0f, 35.0f,
        0.0f, 0.0f, 20.0f, 0.0f,
        12.0f, 22.0f, 28.0f, 0.28f, 75.0f,
        55.0f, 1.4f, 0, 1.5f
    },
    {
        "Stiff Bass Growl",
        72.0f, 82.0f, 22.0f, 58.0f, 0.12f,
        0.80f, 8, 9.50f, 24.0f, 25.0f,
        74.0f, 45.0f, 78.0f, 85.0f,
        28.0f, 42.0f, 48.0f, 0.65f, 80.0f,
        75.0f, 6.5f, -12, -2.0f
    },
    {
        "Weathered Drone",
        38.0f, 76.0f, 32.0f, 40.0f, 0.31f,
        0.54f, 6, 42.00f, 32.0f, 20.0f,
        42.0f, -24.0f, 35.0f, 50.0f,
        72.0f, 58.0f, 65.0f, 0.22f, 95.0f,
        45.0f, 9.5f, -12, -1.5f
    },
    {
        "Glass Bridge",
        92.0f, 18.0f, 26.0f, 72.0f, 0.05f,
        0.60f, 6, 6.80f, 14.0f, 15.0f,
        12.0f, 10.0f, 55.0f, 30.0f,
        14.0f, 25.0f, 20.0f, 0.85f, 50.0f,
        80.0f, 3.2f, 0, -1.0f
    },
    {
        "Iron Cathedral",
        68.0f, 64.0f, 24.0f, 50.0f, 0.16f,
        0.90f, 8, 28.00f, 18.0f, 10.0f,
        58.0f, -35.0f, 62.0f, 70.0f,
        48.0f, 36.0f, 52.0f, 0.34f, 100.0f,
        70.0f, 12.0f, -12, -3.0f
    }
}};

void setParamRawNotifying(juce::RangedAudioParameter* param, float rawVal)
{
    if (param == nullptr)
        return;
    param->beginChangeGesture();
    param->setValueNotifyingHost(param->convertTo0to1(rawVal));
    param->endChangeGesture();
}
} // namespace

//==============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      engine(std::make_unique<dispersion::DispersionEngine>())
{
    // 1. Exciter ("The Hammer")
    auto exciterGroup = std::make_unique<juce::AudioProcessorParameterGroup>("exciter", "I. The Hammer", "|");
    hardnessParam   = makePercentParam(DispersionParamIDs::hardness, "Hardness", dispersion::Defaults::hardnessPct);
    massParam       = makePercentParam(DispersionParamIDs::mass, "Mass", dispersion::Defaults::massPct);
    scrapeParam     = makePercentParam(DispersionParamIDs::scrape, "Noise / Scrape", dispersion::Defaults::scrapePct, 0.0f, 100.0f, 25.0f);
    pulsePhaseParam = makePercentParam(DispersionParamIDs::pulsePhase, "Pulse Phase", dispersion::Defaults::pulsePhasePct);
    strikePosParam  = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::strikePos, 1),
        "Strike Position",
        makeSkewedRange(0.0f, 1.0f, 0.001f, 0.25f),
        dispersion::Defaults::strikePos,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int)
            {
                if (v < 0.08f) return juce::String(v, 2) + " (Bridge)";
                if (v > 0.85f) return juce::String(v, 2) + " (Center)";
                return juce::String(v, 3);
            })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return static_cast<float>(parseNumericText(s, 0.0, 1.0));
            }));
    exciterGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(hardnessParam));
    exciterGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(massParam));
    exciterGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(scrapeParam));
    exciterGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(pulsePhaseParam));
    exciterGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(strikePosParam));
    addParameterGroup(std::move(exciterGroup));

    // 2. Resonator ("The Stiff Wire")
    auto resonatorGroup = std::make_unique<juce::AudioProcessorParameterGroup>("resonator", "II. Stiff Wire", "|");
    stiffnessParam = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::stiffness, 1),
        "Stiffness (B)",
        makeSkewedRange(0.0f, 1.0f, 0.001f, 0.35f),
        dispersion::Defaults::stiffness,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 3); })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return static_cast<float>(parseNumericText(s, 0.0, 1.0));
            }));
    dispersionOrderParam = new juce::AudioParameterInt(
        juce::ParameterID(DispersionParamIDs::dispersionOrder, 1),
        "Stages",
        1, 8, dispersion::Defaults::dispersionStages,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) { return juce::String(v); })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return std::clamp(s.trim().getIntValue(), 1, 8);
            }));
    decayParam = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::decay, 1),
        "Decay",
        makeSkewedRange(0.1f, 60.0f, 0.01f, 4.0f),
        dispersion::Defaults::decaySec,
        juce::AudioParameterFloatAttributes()
            .withLabel("s")
            .withStringFromValueFunction([](float v, int)
            {
                return (v >= 10.0f) ? juce::String(v, 1) + " s" : juce::String(v, 2) + " s";
            })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return static_cast<float>(parseNumericText(s, 0.1, 60.0));
            }));
    dampingParam      = makePercentParam(DispersionParamIDs::damping, "Damping", dispersion::Defaults::dampingPct);
    keytrackDampParam = makePercentParam(DispersionParamIDs::keytrackDamp, "Keytrack Damping",
                                         dispersion::Defaults::keytrackDampPct, -100.0f, 100.0f);
    resonatorGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(stiffnessParam));
    resonatorGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dispersionOrderParam));
    resonatorGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(decayParam));
    resonatorGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dampingParam));
    resonatorGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(keytrackDampParam));
    addParameterGroup(std::move(resonatorGroup));

    // 3. Non-Linear Feedback Saturation
    auto satGroup = std::make_unique<juce::AudioProcessorParameterGroup>("saturation", "III. Saturation", "|");
    driveParam     = makePercentParam(DispersionParamIDs::drive, "Drive", dispersion::Defaults::drivePct, 0.0f, 100.0f, 30.0f);
    asymmetryParam = makePercentParam(DispersionParamIDs::asymmetry, "Asymmetry",
                                      dispersion::Defaults::asymmetryPct, -100.0f, 100.0f);
    curveParam = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::curve, 1),
        "Curve",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f),
        dispersion::Defaults::curvePct,
        juce::AudioParameterFloatAttributes()
            .withLabel("%")
            .withStringFromValueFunction([](float v, int)
            {
                if (v < 25.0f) return "Soft " + juce::String(v, 0) + "%";
                if (v < 75.0f) return "Cubic " + juce::String(v, 0) + "%";
                return "Hard " + juce::String(v, 0) + "%";
            })
            .withValueFromStringFunction([](const juce::String& s)
            {
                auto trimmed = s.trim();
                // Extract numeric substring if present so round-trips like "Cubic 25%" stay at 25%
                juce::String numericPart = trimmed.retainCharacters("0123456789.+-");
                if (numericPart.containsAnyOf("0123456789"))
                    return static_cast<float>(parseNumericText(numericPart, 0.0, 100.0));

                auto lower = trimmed.toLowerCase();
                if (lower.contains("soft")) return 0.0f;
                if (lower.contains("cubic")) return 50.0f;
                if (lower.contains("hard")) return 100.0f;
                return static_cast<float>(parseNumericText(trimmed, 0.0, 100.0));
            }));
    velDriveParam = makePercentParam(DispersionParamIDs::velDrive, "Velocity -> Drive", dispersion::Defaults::velDrivePct);
    satGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(driveParam));
    satGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(asymmetryParam));
    satGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(curveParam));
    satGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(velDriveParam));
    addParameterGroup(std::move(satGroup));

    // 4. Micro-Modulation ("The Wear")
    auto wearGroup = std::make_unique<juce::AudioProcessorParameterGroup>("wearGroup", "IV. The Wear", "|");
    wearParam       = makePercentParam(DispersionParamIDs::wear, "Wear / Drift", dispersion::Defaults::wearPct, 0.0f, 100.0f, 30.0f);
    pitchDriftParam = makePercentParam(DispersionParamIDs::pitchDrift, "Pitch Drift", dispersion::Defaults::pitchDriftPct);
    dampDriftParam  = makePercentParam(DispersionParamIDs::dampDrift, "Damp Drift", dispersion::Defaults::dampDriftPct);
    chaosRateParam  = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::chaosRate, 1),
        "Chaos Rate",
        makeSkewedRange(0.01f, 5.0f, 0.01f, 0.50f),
        dispersion::Defaults::chaosRateHz,
        juce::AudioParameterFloatAttributes()
            .withLabel("Hz")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " Hz"; })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return static_cast<float>(parseNumericText(s, 0.01, 5.0));
            }));
    chaosSpreadParam = makePercentParam(DispersionParamIDs::chaosSpread, "Chaos Spread", dispersion::Defaults::chaosSpreadPct);
    wearGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(wearParam));
    wearGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(pitchDriftParam));
    wearGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(dampDriftParam));
    wearGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(chaosRateParam));
    wearGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(chaosSpreadParam));
    addParameterGroup(std::move(wearGroup));

    // 5. Global & Performance
    auto globalGroup = std::make_unique<juce::AudioProcessorParameterGroup>("global", "V. Global", "|");
    velHardnessParam = makePercentParam(DispersionParamIDs::velHardness, "Velocity -> Hardness", dispersion::Defaults::velHardnessPct);
    unisonDetuneParam = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::unisonDetune, 1),
        "Unison / Detune",
        makeSkewedRange(0.0f, 50.0f, 0.1f, 6.0f),
        dispersion::Defaults::unisonDetuneCt,
        juce::AudioParameterFloatAttributes()
            .withLabel("cents")
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " ct"; })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return static_cast<float>(parseNumericText(s, 0.0, 50.0));
            }));
    transposeParam = new juce::AudioParameterInt(
        juce::ParameterID(DispersionParamIDs::transpose, 1),
        "Transpose",
        -12, 12, dispersion::Defaults::transposeSemi,
        juce::AudioParameterIntAttributes()
            .withLabel("st")
            .withStringFromValueFunction([](int v, int)
            {
                return (v > 0 ? "+" : "") + juce::String(v) + " st";
            })
            .withValueFromStringFunction([](const juce::String& s)
            {
                return std::clamp(s.trim().getIntValue(), -12, 12);
            }));
    gainParam = new juce::AudioParameterFloat(
        juce::ParameterID(DispersionParamIDs::gain, 1),
        "Gain",
        makeSkewedRange(-60.0f, 12.0f, 0.1f, -6.0f),
        dispersion::Defaults::gainDb,
        juce::AudioParameterFloatAttributes()
            .withLabel("dB")
            .withStringFromValueFunction([](float v, int)
            {
                if (v <= -60.0f) return juce::String("-inf dB");
                return (v > 0.0f ? "+" : "") + juce::String(v, 1) + " dB";
            })
            .withValueFromStringFunction([](const juce::String& s)
            {
                if (s.toLowerCase().contains("inf")) return -60.0f;
                return static_cast<float>(parseNumericText(s, -60.0, 12.0));
            }));
    globalGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(velHardnessParam));
    globalGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(unisonDetuneParam));
    globalGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(transposeParam));
    globalGroup->addChild(std::unique_ptr<juce::RangedAudioParameter>(gainParam));
    addParameterGroup(std::move(globalGroup));

    // Populate O(1) lookup table once after all parameter groups are registered
    for (auto* p : getParameters())
    {
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*>(p))
            paramMap.emplace(r->paramID.toStdString(), r);
    }

    engine->prepare(48000.0);
    engine->snapParameters(readParamsSnapshot());

    startTimerHz(10);
    rebuildThread = std::thread([this] { rebuildWorkerLoop(); });
}

PluginProcessor::~PluginProcessor()
{
    stopTimer();
    {
        std::lock_guard<std::mutex> lock(rebuildMutex);
        rebuildQuit = true;
    }
    rebuildCv.notify_all();
    if (rebuildThread.joinable())
        rebuildThread.join();
}

void PluginProcessor::timerCallback()
{
    if (stiffnessParam == nullptr)
        return;
    const float v = stiffnessParam->get();
    if (std::abs(v - lastSentStiffness) > 0.005f)
    {
        lastSentStiffness = v;
        requestStiffnessRebuild(v);
    }
}

void PluginProcessor::requestStiffnessRebuild(float stiffness)
{
    {
        std::lock_guard<std::mutex> lock(rebuildMutex);
        pendingStiffness = stiffness;
        rebuildPending = true;
    }
    rebuildCv.notify_one();
}

void PluginProcessor::rebuildWorkerLoop()
{
    for (;;)
    {
        float target = 0.0f;
        {
            std::unique_lock<std::mutex> lock(rebuildMutex);
            rebuildCv.wait(lock, [this] { return rebuildQuit || rebuildPending; });
            if (rebuildQuit)
                return;
            // Debounce: coalesce rapid knob/automation moves so a drag
            // gesture triggers one redesign with the settled value.
            rebuildCv.wait_for(lock, std::chrono::milliseconds(150),
                               [this] { return rebuildQuit; });
            if (rebuildQuit)
                return;
            target = pendingStiffness;
            rebuildPending = false;
        }
        engine->rebuildStiffness(target);
    }
}

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }
bool PluginProcessor::acceptsMidi() const { return true; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }
double PluginProcessor::getTailLengthSeconds() const { return 60.0; } // covers max Decay (60 s): no truncated host bounces

int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default";
}
void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const double safeSr = std::clamp(dispersion::isFiniteDouble(sampleRate) ? sampleRate : 48000.0,
                                     dispersion::kMinSampleRate, dispersion::kMaxSampleRate);
    engine->prepare(safeSr, std::max(1, samplesPerBlock));
    // prepare() rebuilt the calibrated-grand default stiffness; if the
    // Stiffness parameter sits elsewhere, redesign it on the worker thread
    // (rebuildStiffness early-outs when already at the built value).
    if (stiffnessParam != nullptr)
    {
        const float v = stiffnessParam->get();
        lastSentStiffness = v;
        requestStiffnessRebuild(v);
    }
    engine->snapParameters(readParamsSnapshot());
    uiMidiQueue.requestClear();
    scopeBuffer.requestClear();
    scopeDecimCounter = 0;
    scopeDecimFactor = std::max(1, static_cast<int>(std::round(safeSr / 6000.0)));
    outputPeakAtomic.store(0.0f, std::memory_order_relaxed);
    snapNextBlock.store(true, std::memory_order_relaxed);
}

void PluginProcessor::releaseResources()
{
    engine->allSoundOff();
    uiMidiQueue.requestClear();
    scopeBuffer.requestClear();
    outputPeakAtomic.store(0.0f, std::memory_order_relaxed);
}

void PluginProcessor::reset()
{
    engine->reset();
    uiMidiQueue.requestClear();
    scopeBuffer.requestClear();
    outputPeakAtomic.store(0.0f, std::memory_order_relaxed);
    snapNextBlock.store(true, std::memory_order_relaxed);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    return true;
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

dispersion::Params PluginProcessor::readParamsSnapshot() const noexcept
{
    dispersion::Params p;
    p.hardness     = hardnessParam->get() * 0.01f;
    p.mass         = massParam->get() * 0.01f;
    p.scrape       = scrapeParam->get() * 0.01f;
    p.pulsePhase   = pulsePhaseParam->get() * 0.01f;
    p.strikePos    = strikePosParam->get();

    p.stiffness    = stiffnessParam->get();
    p.stages       = dispersionOrderParam->get();
    p.decaySec     = decayParam->get();
    p.damping      = dampingParam->get() * 0.01f;
    p.keytrackDamp = keytrackDampParam->get() * 0.01f;

    p.drive        = driveParam->get() * 0.01f;
    p.asymmetry    = asymmetryParam->get() * 0.01f;
    p.curve        = curveParam->get() * 0.01f;
    p.velDrive     = velDriveParam->get() * 0.01f;

    p.wear         = wearParam->get() * 0.01f;
    p.pitchDrift   = pitchDriftParam->get() * 0.01f;
    p.dampDrift    = dampDriftParam->get() * 0.01f;
    p.chaosRateHz  = chaosRateParam->get();
    p.chaosSpread  = chaosSpreadParam->get() * 0.01f;

    p.velHardness  = velHardnessParam->get() * 0.01f;
    p.unisonCents  = unisonDetuneParam->get();
    p.transpose    = transposeParam->get();
    p.gainDb       = gainParam->get();
    return p;
}

void PluginProcessor::handleMidiMessage(const juce::MidiMessage& msg, const dispersion::Params& p) noexcept
{
    if (msg.isNoteOn())
    {
        engine->noteOn(msg.getNoteNumber(), static_cast<double>(msg.getFloatVelocity()), p);
    }
    else if (msg.isNoteOff())
    {
        engine->noteOff(msg.getNoteNumber());
    }
    else if (msg.isSustainPedalOn())
    {
        engine->setSustainPedal(true);
    }
    else if (msg.isSustainPedalOff())
    {
        engine->setSustainPedal(false);
    }
    else if (msg.isPitchWheel())
    {
        const double bend = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0;
        engine->setPitchBend(bend);
    }
    else if (msg.isResetAllControllers())
    {
        engine->resetAllControllers();
    }
    else if (msg.isAllNotesOff())
    {
        engine->allNotesOff();
    }
    else if (msg.isAllSoundOff())
    {
        engine->allSoundOff();
    }
}

void PluginProcessor::drainUiMidiQueue(const dispersion::Params& p) noexcept
{
    dispersion::MidiEvent ev;
    while (uiMidiQueue.pop(ev))
    {
        switch (ev.type)
        {
            case dispersion::MidiEvent::NoteOn:
                engine->noteOn(static_cast<int>(ev.data1),
                               static_cast<double>(ev.data2) * (1.0 / 127.0), p);
                break;
            case dispersion::MidiEvent::NoteOff:
                engine->noteOff(static_cast<int>(ev.data1));
                break;
            case dispersion::MidiEvent::Sustain:
                engine->setSustainPedal(ev.data1 != 0);
                break;
            case dispersion::MidiEvent::AllNotesOff:
                engine->allNotesOff();
                break;
            default:
                break;
        }
    }
}

template <typename Sample>
void PluginProcessor::processAudio(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
    {
        // Hosts may preroll/offline-render with empty blocks while still
        // delivering MIDI: dispatch it now (engine events flush with the
        // next rendered chunk) instead of silently swallowing notes.
        const dispersion::Params p = readParamsSnapshot();
        for (auto it = midiMessages.cbegin(); it != midiMessages.cend(); ++it)
            handleMidiMessage((*it).getMessage(), p);
        return;
    }

    auto* outBus = getBus(false, 0);
    if (outBus == nullptr || !outBus->isEnabled())
    {
        buffer.clear();
        return;
    }

    auto outBuf = getBusBuffer(buffer, false, 0);
    const int numChannels = outBuf.getNumChannels();
    if (numChannels <= 0)
        return;

    const dispersion::Params p = readParamsSnapshot();
    const bool snapped = snapNextBlock.exchange(false, std::memory_order_relaxed);
    if (snapped)
    {
        engine->snapParameters(p);
        uiMidiQueue.drainStale();
    }
    else
    {
        engine->setBlockTargets(p);
    }
    drainUiMidiQueue(p);

    Sample* outL = outBuf.getWritePointer(0);
    Sample* outR = (numChannels > 1) ? outBuf.getWritePointer(1) : nullptr;

    double blockPeak = 0.0;
    auto midiIt = midiMessages.cbegin();
    const auto midiEnd = midiMessages.cend();

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage(), p);
            ++midiIt;
        }

        double l = 0.0;
        double r = 0.0;
        engine->processSample(p, l, r);

        // Mandatory final safety guard at [-2.0, 2.0] (+6 dBFS) — no hidden limiter/tanh
        l = dispersion::sanitizeClamp(l, dispersion::kMaxOutputClamp);
        r = dispersion::sanitizeClamp(r, dispersion::kMaxOutputClamp);

        if (outR != nullptr)
        {
            outL[i] = static_cast<Sample>(l);
            outR[i] = static_cast<Sample>(r);
            blockPeak = std::max(blockPeak, std::max(std::abs(l), std::abs(r)));
        }
        else
        {
            const double mono = dispersion::sanitizeClamp(0.5 * (l + r), dispersion::kMaxOutputClamp);
            outL[i] = static_cast<Sample>(mono);
            blockPeak = std::max(blockPeak, std::abs(mono));
        }

        if (++scopeDecimCounter >= scopeDecimFactor)
        {
            scopeDecimCounter = 0;
            scopeBuffer.push(static_cast<float>(0.5 * (l + r)));
        }
    }

    // Drain any MIDI events timestamped past end of buffer
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage(), p);
        ++midiIt;
    }

    for (int ch = 2; ch < numChannels; ++ch)
        outBuf.clear(ch, 0, numSamples);

    const double sr = std::max(1.0, getSampleRate());
    const double peakDecay = std::exp(-static_cast<double>(numSamples) / (sr * 0.15));
    const float prevPeak = outputPeakAtomic.load(std::memory_order_relaxed);
    const float nextPeak = static_cast<float>(std::max(blockPeak, static_cast<double>(prevPeak) * peakDecay));
    outputPeakAtomic.store(nextPeak, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processAudio(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    processAudio(buffer, midiMessages);
}

bool PluginProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new DispersionPianoEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("dispersionpiano");
    xml->setAttribute("version", 1);
    xml->setAttribute("presetIndex", std::clamp(lastPresetIndex, 0, kNumPresets - 1));

    for (auto* p : getParameters())
    {
        if (p == nullptr)
            continue;
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml->setAttribute(withId->paramID, static_cast<double>(withId->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("dispersionpiano"))
        return;

    for (auto* p : getParameters())
    {
        if (p == nullptr)
            continue;
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (xmlState->hasAttribute(withId->paramID))
            {
                const double raw = xmlState->getDoubleAttribute(withId->paramID,
                    static_cast<double>(withId->getDefaultValue()));
                const float safeNorm = std::clamp(
                    dispersion::isFiniteDouble(raw) ? static_cast<float>(raw) : withId->getDefaultValue(),
                    0.0f, 1.0f);
                withId->setValueNotifyingHost(safeNorm);
            }
        }
    }
    if (xmlState->hasAttribute("presetIndex"))
        lastPresetIndex = std::clamp(xmlState->getIntAttribute("presetIndex", 0), 0, kNumPresets - 1);
    else
        lastPresetIndex = 0;

    snapNextBlock.store(true, std::memory_order_relaxed);
}

juce::RangedAudioParameter* PluginProcessor::getParamByID(const char* id) const noexcept
{
    if (id == nullptr)
        return nullptr;
    const auto it = paramMap.find(std::string_view(id));
    return (it != paramMap.end()) ? it->second : nullptr;
}

void PluginProcessor::resetAllParametersToDefault()
{
    for (auto* p : getParameters())
    {
        if (p == nullptr)
            continue;
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->getDefaultValue());
        p->endChangeGesture();
    }
    lastPresetIndex = 0;
}

void PluginProcessor::applyPreset(int presetIndex)
{
    const int idx = std::clamp(presetIndex, 0, kNumPresets - 1);
    const auto& pr = kPresets[static_cast<std::size_t>(idx)];
    setParamRawNotifying(hardnessParam, pr.hardness);
    setParamRawNotifying(massParam, pr.mass);
    setParamRawNotifying(scrapeParam, pr.scrape);
    setParamRawNotifying(pulsePhaseParam, pr.pulsePhase);
    setParamRawNotifying(strikePosParam, pr.strikePos);

    setParamRawNotifying(stiffnessParam, pr.stiffness);
    setParamRawNotifying(dispersionOrderParam, static_cast<float>(pr.stages));
    setParamRawNotifying(decayParam, pr.decay);
    setParamRawNotifying(dampingParam, pr.damping);
    setParamRawNotifying(keytrackDampParam, pr.keytrackDamp);

    setParamRawNotifying(driveParam, pr.drive);
    setParamRawNotifying(asymmetryParam, pr.asymmetry);
    setParamRawNotifying(curveParam, pr.curve);
    setParamRawNotifying(velDriveParam, pr.velDrive);

    setParamRawNotifying(wearParam, pr.wear);
    setParamRawNotifying(pitchDriftParam, pr.pitchDrift);
    setParamRawNotifying(dampDriftParam, pr.dampDrift);
    setParamRawNotifying(chaosRateParam, pr.chaosRate);
    setParamRawNotifying(chaosSpreadParam, pr.chaosSpread);

    setParamRawNotifying(velHardnessParam, pr.velHardness);
    setParamRawNotifying(unisonDetuneParam, pr.unisonDetune);
    setParamRawNotifying(transposeParam, static_cast<float>(pr.transpose));
    setParamRawNotifying(gainParam, pr.gainDb);
    lastPresetIndex = idx;
}

juce::String PluginProcessor::getPresetName(int presetIndex)
{
    const int idx = std::clamp(presetIndex, 0, kNumPresets - 1);
    return kPresets[static_cast<std::size_t>(idx)].name;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
