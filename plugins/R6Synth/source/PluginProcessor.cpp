#include "PluginProcessor.h"
#include "R6SynthEditor.h"
#include "R6Parameters.h"

namespace
{
juce::String oscId(int i, const char* suffix) { return "osc" + juce::String(i + 1) + "_" + suffix; }
float read(const std::atomic<float>* p) noexcept { return p->load(std::memory_order_relaxed); }
}

R6SynthProcessor::R6SynthProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, &undoManager, "R6SynthState", makeLayout()),
      floatEngine(std::make_unique<r6::Engine<float>>()), doubleEngine(std::make_unique<r6::Engine<double>>())
{
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        auto& p = oscParams[static_cast<size_t>(i)];
        p.waveform = parameters.getRawParameterValue(oscId(i, "waveform"));
        p.drive = parameters.getRawParameterValue(oscId(i, "drive"));
        p.keyTrack = parameters.getRawParameterValue(oscId(i, "keytrack"));
        p.filterMode = parameters.getRawParameterValue(oscId(i, "filtermode"));
        p.filterBypass = parameters.getRawParameterValue(oscId(i, "filterbypass"));
        p.mixer = parameters.getRawParameterValue(oscId(i, "mixer"));
        p.mute = parameters.getRawParameterValue(oscId(i, "mute"));
        p.solo = parameters.getRawParameterValue(oscId(i, "solo"));
        p.level = parameters.getRawParameterValue(oscId(i, "level"));
        p.pan = parameters.getRawParameterValue(oscId(i, "pan"));
        p.cutoff = parameters.getRawParameterValue(oscId(i, "cutoff"));
        p.resonance = parameters.getRawParameterValue(oscId(i, "resonance"));
        p.octave = parameters.getRawParameterValue(oscId(i, "octave"));
        p.semitone = parameters.getRawParameterValue(oscId(i, "semitone"));
        p.fine = parameters.getRawParameterValue(oscId(i, "fine"));
    }
    for (int i = 0; i < 3; ++i)
    {
        const auto prefix = "env" + juce::String(i + 2) + "_";
        auto& p = auxiliaryParams[static_cast<size_t>(i)];
        p.attack = parameters.getRawParameterValue(prefix + "attack");
        p.decay = parameters.getRawParameterValue(prefix + "decay");
        p.sustain = parameters.getRawParameterValue(prefix + "sustain");
        p.release = parameters.getRawParameterValue(prefix + "release");
        p.hold = parameters.getRawParameterValue(prefix + "hold");
        p.mode = parameters.getRawParameterValue(prefix + "mode");
    }
    for (int i = 0; i < r6::lfoCount; ++i)
    {
        const auto prefix = "lfo" + juce::String(i + 1) + "_";
        auto& p = lfoParams[static_cast<size_t>(i)];
        p.rate = parameters.getRawParameterValue(prefix + "rate");
        p.delay = parameters.getRawParameterValue(prefix + "delay");
        p.shape = parameters.getRawParameterValue(prefix + "shape");
        p.sync = parameters.getRawParameterValue(prefix + "sync");
    }
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto prefix = "mod" + juce::String(i + 1) + "_";
        auto& p = routeParams[static_cast<size_t>(i)];
        p.source = parameters.getRawParameterValue(prefix + "source");
        p.destination = parameters.getRawParameterValue(prefix + "destination");
        p.amount = parameters.getRawParameterValue(prefix + "amount");
    }
    for (int i = 0; i < r6::macroCount; ++i)
        macroParams[static_cast<size_t>(i)] = parameters.getRawParameterValue("macro" + juce::String(i + 1));
    master = parameters.getRawParameterValue("master");
    attack = parameters.getRawParameterValue("attack");
    decay = parameters.getRawParameterValue("decay");
    sustain = parameters.getRawParameterValue("sustain");
    release = parameters.getRawParameterValue("release");
    envelopeHold = parameters.getRawParameterValue("hold");
    envelopeMode = parameters.getRawParameterValue("envmode");
    polyphony = parameters.getRawParameterValue("polyphony");
    activeRoutes = parameters.getRawParameterValue("modrows");
    transpose = parameters.getRawParameterValue("transpose");
    bendRange = parameters.getRawParameterValue("bendrange");
    voiceMode = parameters.getRawParameterValue("voicemode");
    glide = parameters.getRawParameterValue("glide");
    glideMode = parameters.getRawParameterValue("glidemode");
    unison = parameters.getRawParameterValue("unison");
    detune = parameters.getRawParameterValue("detune");
    spread = parameters.getRawParameterValue("spread");
}

juce::AudioProcessorValueTreeState::ParameterLayout R6SynthProcessor::makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>("osc" + juce::String(i + 1), "OSC " + juce::String(i + 1), " | ");
        const auto add = [&](const char* id, const char* name, juce::NormalisableRange<float> range, float value, const char* unit)
        {
            auto attributes = juce::AudioParameterFloatAttributes().withLabel(unit);
            if (juce::String(id) == "pan")
                attributes = attributes.withStringFromValueFunction([](float pan, int)
                {
                    if (std::abs(pan) < 0.05f) return juce::String("C");
                    return juce::String(juce::roundToInt(std::abs(pan))) + (pan < 0 ? "L" : "R");
                }).withValueFromStringFunction([](const juce::String& text)
                {
                    const auto value = text.trim().toUpperCase();
                    if (value == "C") return 0.0f;
                    const auto number = value.getFloatValue();
                    return value.endsWithChar('L') ? -std::abs(number) : number;
                });
            group->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { oscId(i, id), 1 }, name, range, value, attributes));
        };
        // Per-oscillator default waves follow the reference design preset
        // (Saw / Pulse / Triangle / Saw / Noise / Sine top to bottom).
        static constexpr int waveformDefaults[] = { 1, 2, 4, 1, 5, 0 };
        group->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { oscId(i, "waveform"), 1 }, "Waveform",
                        juce::StringArray { "Sine", "Saw", "Pulse", "Square", "Triangle", "Noise" },
                        waveformDefaults[juce::jlimit(0, 5, i)]));
        // Every Level knob's gold arc ends at roughly +50 degrees in the
        // reference artwork (~70% of the sweep), so the preset ships there.
        add("level", "Level", { 0, 100, 0.1f }, 70.0f, "%");
        add("pan", "Pan", { -100, 100, 0.1f }, 0, "");
        add("octave", "Octave", { -4, 4, 1 }, 0, "");
        add("semitone", "Semitone", { -12, 12, 1 }, 0, "");
        add("fine", "Fine", { -100, 100, 0.01f }, 0, "cent");
        add("cutoff", "Cutoff", { 20, 20000, 0.01f, 0.25f }, 20000, "Hz");
        add("resonance", "Resonance", { 0, 80, 0.1f }, 0, "%");
        add("drive", "Drive", { 0, 24, 0.1f }, 0, "dB");
        add("keytrack", "Key Trk", { 0, 100, 0.1f }, 0, "%");
        group->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { oscId(i, "filtermode"), 1 }, "Slope",
                        juce::StringArray { "12 dB/oct", "24 dB/oct" }, 1));
        group->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { oscId(i, "filterbypass"), 1 }, "Bypass", false));
        // Mixer arcs in the artwork end at east (~85% of sweep, pointer due
        // east), not pinned at maximum.
        add("mixer", "Mixer", { 0, 100, 0.1f }, 85, "%");
        group->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { oscId(i, "mute"), 1 }, "Mute", false));
        group->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { oscId(i, "solo"), 1 }, "Solo", false));
        layout.add(std::move(group));
    }
    auto envelope = std::make_unique<juce::AudioProcessorParameterGroup>("envelope", "ENV 1", " | ");
    const auto addEnvelope = [&](const char* id, const char* name, juce::NormalisableRange<float> range, float value, const char* unit)
    {
        envelope->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { id, 1 }, name, range, value,
                           juce::AudioParameterFloatAttributes().withLabel(unit)));
    };
    // Env 1 defaults measured from the artwork's gold arcs (arc ends at
    // roughly Attack 40%, Decay 50%, Sustain 75%, Release 40% of sweep):
    // the previous 10/100/100/200 ms sat at 12/25/100/31% and matched none.
    addEnvelope("attack", "Attack", { 1, 10000, 0.1f, 0.3f }, 300, "ms");
    addEnvelope("decay", "Decay", { 1, 10000, 0.1f, 0.3f }, 1000, "ms");
    addEnvelope("sustain", "Sustain", { 0, 100, 0.1f }, 75, "%");
    addEnvelope("release", "Release", { 1, 10000, 0.1f, 0.3f }, 400, "ms");
    addEnvelope("hold", "Hold", { 0, 10000, 0.1f, 0.3f }, 0, "ms");
    envelope->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "envmode", 1 }, "Mode", juce::StringArray { "ADSR", "AD", "AHDSR" }, 0));
    layout.add(std::move(envelope));
    for (int i = 0; i < 3; ++i)
    {
        const auto prefix = "env" + juce::String(i + 2) + "_";
        auto aux = std::make_unique<juce::AudioProcessorParameterGroup>(prefix, "ENV " + juce::String(i + 2), " | ");
        const auto addAux = [&](const char* id, const char* name, juce::NormalisableRange<float> range, float value, const char* unit)
        {
            aux->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { prefix + id, 1 }, name, range, value,
                          juce::AudioParameterFloatAttributes().withLabel(unit)));
        };
        addAux("attack", "Attack", { 1, 10000, 0.1f, 0.3f }, 100, "ms");
        addAux("decay", "Decay", { 1, 10000, 0.1f, 0.3f }, 100, "ms");
        addAux("sustain", "Sustain", { 0, 100, 0.1f }, 100, "%");
        addAux("release", "Release", { 1, 10000, 0.1f, 0.3f }, 100, "ms");
        addAux("hold", "Hold", { 0, 10000, 0.1f, 0.3f }, 0, "ms");
        aux->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { prefix + "mode", 1 }, "Mode", juce::StringArray { "ADSR", "AD", "AHDSR" }, 0));
        layout.add(std::move(aux));
    }
    for (int i = 0; i < r6::lfoCount; ++i)
    {
        const auto prefix = "lfo" + juce::String(i + 1) + "_";
        auto lfo = std::make_unique<juce::AudioProcessorParameterGroup>(prefix, "LFO " + juce::String(i + 1), " | ");
        lfo->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { prefix + "rate", 1 }, "Rate",
                      juce::NormalisableRange<float> { 0.01f, 20.0f, 0.01f, 0.35f }, 1.0f,
                      juce::AudioParameterFloatAttributes().withLabel("Hz")));
        lfo->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { prefix + "delay", 1 }, "Delay",
                      juce::NormalisableRange<float> { 0, 10000, 1, 0.35f }, 0,
                      juce::AudioParameterFloatAttributes().withLabel("ms")));
        lfo->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { prefix + "shape", 1 }, "Shape",
                      juce::StringArray { "Sine", "Triangle", "Saw", "Square" }, 0));
        lfo->addChild(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { prefix + "sync", 1 }, "Sync", false));
        layout.add(std::move(lfo));
    }
    auto mod = std::make_unique<juce::AudioProcessorParameterGroup>("modulation", "MOD MATRIX", " | ");
    mod->addChild(std::make_unique<juce::AudioParameterInt>(juce::ParameterID { "modrows", 1 }, "Mod Rows", 1, r6::routeCount, 4,
                  juce::AudioParameterIntAttributes().withAutomatable(false)));
    // The first four routes ship as drawn in the reference artwork:
    // LFO 1 -> Filter 1 Cutoff +.50, Env 1 -> Osc 1 Level +.75,
    // Mod Wheel -> All Filter Cutoff +.50, Aftertouch -> All Filter Drive +.30
    // (the artwork's fourth label reads "Osc 1-6 Drive", but drive lives on
    // the filters — there is no per-oscillator drive destination in the DSP).
    static constexpr int routeSourceDefaults[] { 1, 3, 7, 8 };
    static constexpr int routeDestinationDefaults[] { 7, 1, 25, 26 };
    static constexpr float routeAmountDefaults[] { 50.0f, 75.0f, 50.0f, 30.0f };
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto prefix = "mod" + juce::String(i + 1) + "_";
        const int sourceDefault = i < 4 ? routeSourceDefaults[i] : 0;
        const int destinationDefault = i < 4 ? routeDestinationDefaults[i] : 0;
        const float amountDefault = i < 4 ? routeAmountDefaults[i] : 0.0f;
        mod->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { prefix + "source", 1 }, "Source " + juce::String(i + 1), r6::modulationSources(), sourceDefault));
        mod->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { prefix + "destination", 1 }, "Destination " + juce::String(i + 1), r6::modulationDestinations(), destinationDefault));
        mod->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { prefix + "amount", 1 }, "Amount " + juce::String(i + 1),
                      juce::NormalisableRange<float> { -100, 100, 0.1f }, amountDefault, juce::AudioParameterFloatAttributes().withLabel("%")));
    }
    for (int i = 0; i < r6::macroCount; ++i)
        mod->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "macro" + juce::String(i + 1), 1 }, "Macro " + juce::String(i + 1),
                      juce::NormalisableRange<float> { 0, 100, 0.1f }, 0, juce::AudioParameterFloatAttributes().withLabel("%")));
    layout.add(std::move(mod));
    auto global = std::make_unique<juce::AudioProcessorParameterGroup>("global", "GLOBAL", " | ");
    // Master arc ends at roughly +50 degrees in the artwork (~68% of sweep).
    global->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "master", 1 }, "Master",
                     juce::NormalisableRange<float> { -60, 6, 0.1f }, -15,
                     juce::AudioParameterFloatAttributes().withLabel("dB")));
    global->addChild(std::make_unique<juce::AudioParameterInt>(juce::ParameterID { "polyphony", 1 }, "Polyphony", 1, 16, 4));
    global->addChild(std::make_unique<juce::AudioParameterInt>(juce::ParameterID { "transpose", 1 }, "Transpose", -24, 24, 0,
                  juce::AudioParameterIntAttributes().withLabel("st")));
    global->addChild(std::make_unique<juce::AudioParameterInt>(juce::ParameterID { "bendrange", 1 }, "Pitch Bend", 0, 24, 12));
    global->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "voicemode", 1 }, "Voice Mode", juce::StringArray { "Poly", "Mono", "Unison" }, 0));
    // Glide/Detune/Spread gold arcs in the artwork end at roughly 35% /
    // 26% / 44% of sweep (measured), not all parked at minimum.
    global->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "glide", 1 }, "Glide",
                     juce::NormalisableRange<float> { 0, 5000, 0.1f, 0.35f }, 250,
                     juce::AudioParameterFloatAttributes().withLabel("ms")));
    global->addChild(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID { "glidemode", 1 }, "Glide Mode", juce::StringArray { "Portamento", "Always" }, 0));
    global->addChild(std::make_unique<juce::AudioParameterInt>(juce::ParameterID { "unison", 1 }, "Unison", 1, r6::maxUnison, 1));
    global->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "detune", 1 }, "Detune",
                     juce::NormalisableRange<float> { 0, 50, 0.1f }, 13, juce::AudioParameterFloatAttributes().withLabel("cent")));
    global->addChild(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { "spread", 1 }, "Spread",
                     juce::NormalisableRange<float> { 0, 100, 0.1f }, 44, juce::AudioParameterFloatAttributes().withLabel("%")));
    layout.add(std::move(global));
    return layout;
}

r6::Settings R6SynthProcessor::snapshot() const noexcept
{
    r6::Settings result;
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto& p = oscParams[static_cast<size_t>(i)];
        auto& s = result.oscillators[static_cast<size_t>(i)];
        s.waveform = static_cast<int>(read(p.waveform));
        s.driveDb = read(p.drive); s.keyTrack = read(p.keyTrack) * 0.01f;
        s.filterMode = static_cast<int>(read(p.filterMode));
        s.filterBypass = read(p.filterBypass) >= 0.5f;
        s.mixerLevel = read(p.mixer) * 0.01f;
        s.mute = read(p.mute) >= 0.5f; s.solo = read(p.solo) >= 0.5f;
        s.level = read(p.level) * 0.01f; s.pan = read(p.pan) * 0.01f;
        s.cutoff = read(p.cutoff); s.resonance = read(p.resonance) * 0.01f;
        s.octave = read(p.octave); s.semitone = read(p.semitone); s.fine = read(p.fine);
    }
    result.envelope = { read(attack) * 0.001f, read(decay) * 0.001f,
                        read(sustain) * 0.01f, read(release) * 0.001f };
    result.envelopeHold[0] = read(envelopeHold) * 0.001f;
    result.envelopeModes[0] = static_cast<int>(read(envelopeMode));
    for (int i = 0; i < 3; ++i)
    {
        const auto& p = auxiliaryParams[static_cast<size_t>(i)];
        result.auxiliaryEnvelopes[static_cast<size_t>(i)] = { read(p.attack) * 0.001f, read(p.decay) * 0.001f,
                                                              read(p.sustain) * 0.01f, read(p.release) * 0.001f };
        result.envelopeHold[static_cast<size_t>(i + 1)] = read(p.hold) * 0.001f;
        result.envelopeModes[static_cast<size_t>(i + 1)] = static_cast<int>(read(p.mode));
    }
    for (int i = 0; i < r6::lfoCount; ++i)
    {
        const auto& p = lfoParams[static_cast<size_t>(i)];
        auto& lfo = result.lfos[static_cast<size_t>(i)];
        lfo.rate = read(p.rate); lfo.delay = read(p.delay) * 0.001f;
        lfo.shape = static_cast<int>(read(p.shape)); lfo.sync = read(p.sync) >= 0.5f;
    }
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto& p = routeParams[static_cast<size_t>(i)];
        auto& route = result.routes[static_cast<size_t>(i)];
        route.source = static_cast<int>(read(p.source)); route.destination = static_cast<int>(read(p.destination));
        route.amount = read(p.amount) * 0.01f;
    }
    for (int i = 0; i < r6::macroCount; ++i) result.macros[static_cast<size_t>(i)] = read(macroParams[static_cast<size_t>(i)]) * 0.01f;
    result.masterDb = read(master);
    result.polyphony = static_cast<int>(read(polyphony));
    result.activeRoutes = static_cast<int>(read(activeRoutes));
    result.transpose = static_cast<int>(read(transpose)); result.pitchBendRange = static_cast<int>(read(bendRange));
    result.voiceMode = static_cast<int>(read(voiceMode)); result.glide = read(glide) * 0.001f;
    result.glideMode = static_cast<int>(read(glideMode)); result.unison = static_cast<int>(read(unison));
    result.detune = read(detune); result.spread = read(spread) * 0.01f;
    return result;
}

void R6SynthProcessor::prepareToPlay(double sampleRate, int)
{
    auto s = snapshot();
    floatEngine->prepare(sampleRate, s);
    doubleEngine->prepare(sampleRate, s);
}
bool R6SynthProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::mono()
        || layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

template <typename Sample>
void R6SynthProcessor::process(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi, r6::Engine<Sample>& engine)
{
    buffer.clear();
    // AudioProcessor::getBus takes isInput: false selects this synth's output bus.
    auto* outputBus = getBus(false, 0);
    if (outputBus == nullptr || !outputBus->isEnabled() || buffer.getNumChannels() == 0) return;
    auto settings = snapshot();
    if (settings.lfos[0].sync || settings.lfos[1].sync)
        if (auto* playHead = getPlayHead())
            if (const auto positionInfo = playHead->getPosition())
                if (const auto bpm = positionInfo->getBpm())
                    if (*bpm >= 20.0 && *bpm <= 400.0) settings.bpm = *bpm;
    engine.update(settings);
    auto* left = buffer.getWritePointer(0);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
    int position = 0;
    for (const auto metadata : midi)
    {
        const int next = juce::jlimit(position, buffer.getNumSamples(), metadata.samplePosition);
        engine.render(left, right, position, next);
        position = next;
        // Read short MIDI messages directly: constructing a SysEx MidiMessage can allocate.
        if (metadata.numBytes < 1) continue;
        const auto status = metadata.data[0];
        const auto type = status & 0xf0;
        const int channel = (status & 0x0f) + 1;
        if (metadata.numBytes >= 3)
        {
            const auto a = metadata.data[1], b = metadata.data[2];
            if (type == 0x90 && b != 0) engine.noteOn(channel, a, b / 127.0f, settings);
            else if (type == 0x80 || (type == 0x90 && b == 0)) engine.noteOff(channel, a);
            else if (type == 0xb0 && (a == 120 || a == 123)) engine.allNotesOff(channel, a == 120);
            else if (type == 0xb0 && a == 1) engine.setModWheel(channel, b / 127.0f);
            else if (type == 0xa0) engine.setAftertouch(channel, a, b / 127.0f);
            else if (type == 0xe0) engine.setPitchWheel(channel, (static_cast<int>(b) << 7) | a);
        }
        else if (metadata.numBytes >= 2 && type == 0xd0)
            engine.setAftertouch(channel, -1, metadata.data[1] / 127.0f);
    }
    engine.render(left, right, position, buffer.getNumSamples());
    // The sole hard safety bound is at the completed plugin output. Internal
    // voice mixing retains floating-point headroom up to this +6 dBFS guard.
    engine.applyOutputSafetyGuard(left, right, buffer.getNumSamples());
    Sample blockPeakLeft = 0, blockPeakRight = 0;
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        blockPeakLeft = juce::jmax(blockPeakLeft, std::abs(left[i]));
        if (right != nullptr) blockPeakRight = juce::jmax(blockPeakRight, std::abs(right[i]));
    }
    const auto publishPeak = [](std::atomic<float>& peak, float measured) noexcept
    {
        auto previous = peak.load(std::memory_order_relaxed);
        if (measured > previous)
            peak.compare_exchange_strong(previous, measured, std::memory_order_relaxed);
    };
    publishPeak(peakLeft, static_cast<float>(blockPeakLeft));
    publishPeak(peakRight, static_cast<float>(blockPeakRight));
}
void R6SynthProcessor::processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& m)
{ juce::ScopedNoDenormals guard; process(b, m, *floatEngine); }
void R6SynthProcessor::processBlock(juce::AudioBuffer<double>& b, juce::MidiBuffer& m)
{ juce::ScopedNoDenormals guard; process(b, m, *doubleEngine); }

juce::AudioProcessorEditor* R6SynthProcessor::createEditor() { return new R6SynthEditor(*this); }
void R6SynthProcessor::getStateInformation(juce::MemoryBlock& dest)
{ if (auto xml = parameters.copyState().createXml()) copyXmlToBinary(*xml, dest); }
bool R6SynthProcessor::restoreState(const void* data, int size)
{
    if (data == nullptr || size <= 0 || size > 4 * 1024 * 1024) return false;
    if (auto xml = getXmlFromBinary(data, size))
        if (xml->hasTagName("R6SynthState"))
        {
            auto state = juce::ValueTree::fromXml(*xml);
            if (!state.isValid()) return false;
            parameters.replaceState(state);
            return true;
        }
    return false;
}
void R6SynthProcessor::setStateInformation(const void* data, int size) { restoreState(data, size); }
void R6SynthProcessor::initialiseComparison()
{
    if (comparisonSlots[static_cast<size_t>(activeComparisonSlot)].isEmpty())
        getStateInformation(comparisonSlots[static_cast<size_t>(activeComparisonSlot)]);
}
bool R6SynthProcessor::switchComparison(int next)
{
    if (next < 0 || next > 1 || next == activeComparisonSlot) return false;
    getStateInformation(comparisonSlots[static_cast<size_t>(activeComparisonSlot)]);
    auto& target = comparisonSlots[static_cast<size_t>(next)];
    if (target.isEmpty()) target = comparisonSlots[static_cast<size_t>(activeComparisonSlot)];
    if (!restoreState(target.getData(), static_cast<int>(target.getSize()))) return false;
    activeComparisonSlot = next;
    return true;
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new R6SynthProcessor(); }
