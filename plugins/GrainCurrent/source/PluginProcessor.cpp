#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>

namespace
{
constexpr double tau = juce::MathConstants<double>::twoPi;
constexpr double butterworthQ = 0.7071067811865476;
constexpr double maxFilterQ = 8.0;
constexpr float legacyMaxFilterQ = 5.0f;

juce::NormalisableRange<float> resonanceRange()
{
    return {static_cast<float>(butterworthQ), static_cast<float>(maxFilterQ),
        [](float, float, float normalized)
        {
            return static_cast<float>(butterworthQ * std::pow(maxFilterQ / butterworthQ,
                std::clamp(static_cast<double>(normalized), 0.0, 1.0)));
        },
        [](float, float, float q)
        {
            return static_cast<float>(std::log(std::clamp(static_cast<double>(q), butterworthQ, maxFilterQ) / butterworthQ)
                / std::log(maxFilterQ / butterworthQ));
        }};
}
double wrap(double x) { const auto p = x - std::floor(x); return p < 1 ? p : 0; }
double lerp(double a, double b, double t) { return a + (b - a) * t; }
double bounded(double x) { return (x >= -2 && x <= 2) ? x : (x > 2 ? 2 : (x < -2 ? -2 : 0)); }
double modCurve(int type, double p)
{
    switch (type)
    {
        case 1: return 1 - 4 * std::abs(p - 0.5);
        case 2: return 2 * p - 1;
        case 3: return p < 0.5 ? 1.0 : -1.0;
        default: return std::sin(tau * p);
    }
}
}

GrainCurrentProcessor::GrainBank::GrainBank()
{
    // Original, phase-aligned spectral frames. Each octave bank has a strict harmonic budget.
    std::array<std::array<double, 32>, length> sine {};
    for (int sample = 0; sample < length; ++sample)
        for (int h = 1; h <= 32; ++h)
            sine[sample][h - 1] = std::sin(tau * h * sample / length);
    for (int type = 0; type < types; ++type)
        for (int frame = 0; frame < cycles; ++frame)
        {
            const auto p = static_cast<double>(frame) / cycles;
            const auto sweep = 0.5 - 0.5 * std::cos(tau * p);
            std::array<double, 34> source {};
            for (int h = 1; h <= 32; ++h)
            {
                double w = 0;
                switch (type)
                {
                    case 0: w = std::pow(h, -lerp(2.8, 1.05, sweep)); break;
                    case 1: w = 0.9 * std::exp(-0.35 * std::pow(h - (2 + 8 * sweep), 2))
                              + 0.45 * std::exp(-0.08 * std::pow(h - (14 - 5 * sweep), 2)); break;
                    case 2: w = (h % 2 ? 1.0 : 0.08) * std::cos(h * p * tau) / std::sqrt(h); break;
                    default: w = (h == 1 || h == 3 || h == 7 || h == 12 ? 1.0 : 0.02)
                               * (0.6 + 0.4 * std::cos(tau * p * (h % 4 + 1))) / std::sqrt(h); break;
                }
                source[h] = h == 1 ? 1.0 : w;
            }
            for (int shiftFrame = 0; shiftFrame < shifts; ++shiftFrame)
            {
                // Rescale the harmonic envelope, not the oscillator's phase or scan rate.
                const auto ratio = std::exp2((shiftFrame - 4) * 0.5);
                std::array<double, 32> weights {};
                double total = 0;
                for (int h = 1; h <= 32; ++h)
                {
                    const auto bin = h / ratio;
                    if (bin < 33)
                    {
                        const auto n = static_cast<int>(bin);
                        weights[h - 1] = lerp(source[n], source[n + 1], bin - n);
                    }
                    if (h == 1) weights[0] = std::max(0.25, weights[0]);
                    total += std::abs(weights[h - 1]);
                }
                auto& bank = data[type][shiftFrame];
                for (int sample = 0; sample < length; ++sample)
                {
                    double sum = 0;
                    int h = 0;
                    for (int band = bands - 1; band >= 0; --band)
                    {
                        for (; h < (32 >> band); ++h) sum += weights[h] * sine[sample][h];
                        bank[band][frame][sample] = static_cast<float>(sum / total);
                    }
                }
                for (auto& band : bank) band[frame][length] = band[frame][0];
            }
        }
}

double GrainCurrentProcessor::GrainBank::read(int type, double position, double phase,
                                             double spectralShift, double hz, double sr) const noexcept
{
    if (hz >= 0.45 * sr) return 0;
    int band = 0;
    while (band < bands - 1 && hz * (32 >> band) >= 0.45 * sr) ++band;
    const auto frame = position * cycles;
    const auto f = static_cast<int>(frame);
    const auto sample = phase * length;
    const auto s = static_cast<int>(sample);
    const auto frameShift = juce::jlimit(0.0, 8.0, 4.0 + spectralShift / 6.0);
    const auto j = juce::jmin(7, static_cast<int>(frameShift));
    const auto at = [&](int spec)
    {
        const auto& set = data[type][spec][band];
        const auto& a = set[f];
        const auto& b = set[(f + 1) % cycles];
        return lerp(lerp(a[s], a[s + 1], sample - s), lerp(b[s], b[s + 1], sample - s), frame - f);
    };
    return lerp(at(j), at(j + 1), frameShift - j);
}

GrainCurrentProcessor::GrainCurrentProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto add = [this](auto& group, int i, const juce::String& name, juce::NormalisableRange<float> span,
                            float initial, const juce::String& unit = {})
    {
        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID {group.getID() + "_" + name.toLowerCase().replaceCharacter(' ', '_'), 1},
            name, span, initial, juce::AudioParameterFloatAttributes().withLabel(unit).withStringFromValueFunction(
                [unit](float x, int) { return juce::String(x, unit == "Q" ? 2 : 1) + (unit.isEmpty() ? "" : " " + unit); }));
        parameters[i] = floats[i] = p.get();
        group.addChild(std::move(p));
    };
    const auto pick = [this](auto& group, int i, const juce::String& name, juce::StringArray items, int initial)
    {
        auto p = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID {group.getID() + "_" + name.toLowerCase(), 1}, name, items, initial);
        parameters[i] = choices[i] = p.get();
        group.addChild(std::move(p));
    };
    const auto envelope = [&](auto& group, int i, float a, float r)
    {
        add(group, i, "Attack", {2, 4000, 1, 0.35f}, a, "ms");
        add(group, i + 1, "Decay", {5, 4000, 1, 0.4f}, 380, "ms");
        add(group, i + 2, "Sustain", {0, 100, 0.1f}, 74, "%");
        add(group, i + 3, "Release", {5, 8000, 1, 0.36f}, r, "ms");
    };
    for (int lane = 0; lane < 2; ++lane)
    {
        const auto i = lane * grainCount;
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(lane ? "osc_b" : "osc_a", lane ? "Grain B" : "Grain A", " / ");
        pick(*group, i + table, "Table", {"Flux", "Vowel", "Hollow", "Alloy"}, lane);
        add(*group, i + index, "Index", {0, 100, 0.1f}, lane ? 36.0f : 15.0f, "%");
        add(*group, i + motion, "Motion", {-4, 4, 0.01f}, lane ? -0.14f : 0.23f, "Hz");
        add(*group, i + shift, "Shift", {-24, 24, 0.1f}, 0, "st");
        add(*group, i + tune, "Tune", {-24, 24, 0.01f}, lane ? 0.07f : 0.0f, "st");
        add(*group, i + level, "Level", {-60, 0, 0.1f}, lane ? -10.0f : -3.0f, "dB");
        envelope(*group, i + attack, lane ? 130.0f : 40.0f, lane ? 760.0f : 430.0f);
        addParameterGroup(std::move(group));
    }
    for (int lane = 0; lane < 2; ++lane)
    {
        const auto i = modA + lane * modCount;
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(lane ? "mod_b" : "mod_a", lane ? "Mod B" : "Mod A", " / ");
        pick(*group, i + curve, "Curve", {"Sine", "Triangle", "Ramp", "Pulse"}, lane);
        pick(*group, i + target, "Target", {"A", "B", "A + B"}, 2);
        pick(*group, i + clock, "Clock", {"Free", "1 bar (4 beats)", "1/4", "1/8", "1/8 dotted", "1/16"}, 0);
        pick(*group, i + run, "Run", {"Cycle", "One Shot"}, 0);
        add(*group, i + rate, "Rate", {0.03f, 20, 0.01f, 0.4f}, lane ? 0.17f : 0.41f, "Hz");
        add(*group, i + first, lane ? "Motion" : "Pitch", {-100, 100, 0.1f}, 0, "%");
        add(*group, i + second, lane ? "Level" : "Index", {-100, 100, 0.1f}, lane ? 0.0f : 12.0f, "%");
        add(*group, i + third, lane ? "Filter" : "Shift", {-100, 100, 0.1f}, lane ? 10.0f : 0.0f, "%");
        if (lane == 1)
            add(*group, crossDepth, "Mod A Depth", {-100, 100, 0.1f}, 0, "%");
        else
            add(*group, wheelDepth, "Wheel Depth", {-100, 100, 0.1f}, 0, "%");
        addParameterGroup(std::move(group));
    }
    for (int lane = 0; lane < 2; ++lane)
    {
        const auto i = filterA + lane * filterCount;
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(lane ? "filter_b" : "filter_a", lane ? "Filter B" : "Filter A", " / ");
        pick(*group, i + mode, "Mode", {"Low-pass", "Band-pass", "High-pass", "Comb +", "Comb −", "AM"}, 0);
        add(*group, i + cutoff, "Cutoff", {20, 20000, 1, 0.25f}, lane ? 3400.0f : 7600.0f, "Hz");
        add(*group, i + resonance, "Resonance", resonanceRange(), static_cast<float>(butterworthQ), "Q");
        addParameterGroup(std::move(group));
    }
    auto env = std::make_unique<juce::AudioProcessorParameterGroup>("filter_env", "Filter Envelope", " / ");
    envelope(*env, envAttack, 320, 640);
    add(*env, envAmount, "Amount", {-100, 100, 0.1f}, 24, "%");
    addParameterGroup(std::move(env));
    auto main = std::make_unique<juce::AudioProcessorParameterGroup>("main", "Shaper and Output", " / ");
    add(*main, drive, "Drive", {0, 24, 0.1f}, 0, "dB");
    pick(*main, route, "Routing", {"Parallel", "B feeds A", "A feeds B", "Direct", "Both to A", "Both to B", "A shaped / B direct", "A shaped / B filtered"}, 0);
    pick(*main, shapeMode, "Shape", {"Soft", "Clip", "Fold"}, 0);
    add(*main, width, "Width", {0, 200, 0.1f}, 82, "%");
    add(*main, output, "Output", {-36, 6, 0.1f}, -6, "dB");
    juce::StringArray voiceCounts;
    for (int n = 1; n <= maxVoices; ++n) voiceCounts.add(juce::String(n));
    pick(*main, polyphony, "Polyphony", voiceCounts, defaultVoices - 1);
    addParameterGroup(std::move(main));
}

bool GrainCurrentProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    return layout.getMainInputChannelSet().isDisabled()
        && (layout.getMainOutputChannelSet() == juce::AudioChannelSet::mono()
            || layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo());
}

double GrainCurrentProcessor::value(size_t i) const
{
    return floats[i] ? static_cast<double>(floats[i]->get()) : static_cast<double>(choices[i]->getIndex());
}

void GrainCurrentProcessor::prepareToPlay(double sr, int maxBlock)
{
    sampleRate = sr > 0 ? sr : 44100.0;
    age = 0;
    controlTick = 0;
    activeVoices = 0;
    activeVoiceMeter.store(0, std::memory_order_relaxed);
    for (auto& b : bend) { b.reset(sampleRate, 0.018); b.setCurrentAndTargetValue(1.0); }
    for (auto& w : wheel) { w.reset(sampleRate, 0.018); w.setCurrentAndTargetValue(0); }
    sustainPedal.fill(false);
    peak.store(0, std::memory_order_relaxed);
    for (size_t i = 0; i < parameters.size(); ++i)
    {
        smooth[i].reset(sampleRate, 0.018);
        smooth[i].setCurrentAndTargetValue(values[i] = value(i));
    }
    for (auto& v : voices)
    {
        v.note = -1;
        for (auto& e : v.env) { e.setSampleRate(sampleRate); e.reset(); }
        const juce::dsp::ProcessSpec spec {sampleRate, static_cast<juce::uint32>(juce::jmax(1, maxBlock)), 1};
        for (auto& f : v.filters) f.prepare(spec);
        for (auto& delay : v.comb)
        {
            delay.setMaximumDelayInSamples(static_cast<int>(std::ceil(sampleRate / 20)) + 4);
            delay.prepare(spec);
        }
    }
}

GrainCurrentProcessor::Voice* GrainCurrentProcessor::chooseVoice(bool allowIdle)
{
    Voice* best = nullptr;
    for (auto& v : voices)
    {
        if (v.note < 0)
        {
            if (allowIdle) return &v;
            continue;
        }
        if (best == nullptr || (best->held && !v.held) || (best->held == v.held && v.age < best->age)) best = &v;
    }
    return best;
}

void GrainCurrentProcessor::retireVoice(Voice& v)
{
    if (v.note >= 0) { v.note = -1; --activeVoices; }
}

void GrainCurrentProcessor::audition(int note, float velocity)
{
    if (const auto slot = auditionFifo.write(1); slot.blockSize1 > 0)
        auditionEvents[static_cast<size_t>(slot.startIndex1)] = { 0x90, static_cast<uint8_t>(note),
            static_cast<uint8_t>(velocity > 0 ? juce::jlimit(1, 127, juce::roundToInt(velocity * 127)) : 0) };
    else
        auditionPanic.store(true, std::memory_order_release);
}

void GrainCurrentProcessor::midi(const uint8_t* data, int size, bool preview)
{
    if (size != 3 || data[1] >= 128 || data[2] >= 128) return;
    const auto channel = data[0] & 15;
    const auto status = data[0] & 0xf0;
    const auto key = data[1];
    const auto velocity = data[2];
    const auto stop = [](Voice& v) { for (auto& env : v.env) env.noteOff(); };
    if (status == 0xe0)
        bend[channel].setTargetValue(std::exp2(((key + 128 * velocity) - 8192) / (8192.0 * 6.0)));
    else if (status == 0xb0)
    {
        if (key == 1) wheel[channel].setTargetValue(velocity / 127.0);
        if (key == 64)
        {
            sustainPedal[channel] = velocity >= 64;
            if (!sustainPedal[channel])
                for (auto& v : voices) if (v.note >= 0 && v.channel == channel && !v.preview && !v.held) stop(v);
        }
        if (key == 120 || key == 123)
        {
            sustainPedal[channel] = false;
            for (auto& v : voices) if (v.note >= 0 && v.channel == channel && !v.preview)
            {
                v.held = false;
                if (key == 120) retireVoice(v);
                else stop(v);
            }
        }
    }
    else if (status == 0x80 || (status == 0x90 && velocity == 0))
    {
        for (auto& v : voices) if (v.note == key && v.channel == channel && v.preview == preview && v.held)
        {
            v.held = false;
            if (preview || !sustainPedal[channel]) stop(v);
        }
    }
    else if (status == 0x90)
    {
        auto* best = chooseVoice(activeVoices < voiceLimit);
        if (best == nullptr) return;
        auto& v = *best;
        if (v.note < 0) ++activeVoices;
        v.note = key;
        v.channel = channel;
        v.preview = preview;
        v.held = true;
        v.age = ++age;
        v.frequency = juce::MidiMessage::getMidiNoteInHertz(key);
        v.velocity = velocity / 127.0;
        v.phase.fill(0);
        v.scan.fill(0);
        v.lfo.fill(0);
        v.filterPhase.fill(0);
        v.combWritten.fill(0);
        for (auto& f : v.filters) f.reset();
        for (int i = 0; i < 3; ++i)
        {
            const auto e = i == 2 ? static_cast<int>(envAttack) : i * grainCount + attack;
            v.env[i].reset();
            v.env[i].setParameters({static_cast<float>(values[e] * 0.001), static_cast<float>(values[e + 1] * 0.001),
                                    static_cast<float>(values[e + 2] * 0.01), static_cast<float>(values[e + 3] * 0.001)});
            v.env[i].noteOn();
        }
        updateVoice(v);
        for (int lane = 0; lane < 2; ++lane)
        {
            v.filterHz[lane] = juce::jlimit(1.0, sampleRate * 0.45, values[filterA + lane * filterCount + cutoff]);
            v.filters[lane].setCutoffFrequency(v.filterHz[lane]);
        }
    }
}

void GrainCurrentProcessor::updateVoice(Voice& v)
{
    using Type = juce::dsp::StateVariableTPTFilterType;
    const std::array types {Type::lowpass, Type::bandpass, Type::highpass};
    for (int lane = 0; lane < 2; ++lane)
    {
        const auto i = filterA + lane * filterCount;
        const auto type = static_cast<size_t>(values[i + mode]);
        if (type < types.size())
        {
            v.filters[lane].setType(types[type]);
            v.filters[lane].setResonance(values[i + resonance]);
        }
    }
}

template <typename Float>
void GrainCurrentProcessor::render(juce::AudioBuffer<Float>& buffer, const juce::MidiBuffer& messages)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* outputBus = getBus(false, 0);
    const auto channels = outputBus != nullptr && outputBus->isEnabled() ? outputBus->getNumberOfChannels() : 0;
    buffer.clear(); // This instrument has no input buses to preserve.
    if ((channels != 1 && channels != 2) || buffer.getNumChannels() != channels) return;
    auto* left = buffer.getWritePointer(0);
    auto* right = channels == 2 ? buffer.getWritePointer(1) : nullptr;
    for (size_t i = 0; i < parameters.size(); ++i)
        if (floats[i]) smooth[i].setTargetValue(value(i));
        else values[i] = value(i);
    voiceLimit = 1 + static_cast<int>(values[polyphony]);
    // Enforce the cap even when it is lowered under held notes or long release tails.
    while (activeVoices > voiceLimit)
    {
        if (auto* discard = chooseVoice(false)) retireVoice(*discard);
        else break;
    }
    double beatsPerSecond = 2.0;
    if (values[modA + clock] != 0 || values[modB + clock] != 0)
        if (auto* head = getPlayHead())
            if (const auto position = head->getPosition())
                if (const auto bpm = position->getBpm(); bpm && *bpm >= 10 && *bpm <= 999)
                    beatsPerSecond = *bpm / 60.0;
    constexpr std::array cyclesPerBeat {0.0, 0.25, 1.0, 2.0, 4.0 / 3.0, 4.0};
    const auto panic = auditionPanic.exchange(false, std::memory_order_acq_rel);
    if (buffer.getNumSamples() > 0 || panic)
    {
        const auto slots = auditionFifo.read(auditionFifo.getNumReady());
        if (!panic)
            slots.forEach([&](int i) { midi(auditionEvents[static_cast<size_t>(i)].data(), 3, true); });
        else
            for (auto& v : voices) if (v.preview) retireVoice(v);
    }
    auto event = messages.begin();
    const auto end = messages.end();
    double maxPeak = 0;
    for (int s = 0; s < buffer.getNumSamples(); ++s)
    {
        for (size_t i = 0; i < parameters.size(); ++i) if (floats[i]) values[i] = smooth[i].getNextValue();
        while (event != end && (*event).samplePosition <= s)
        {
            const auto message = *event;
            midi(message.data, message.numBytes);
            ++event;
        }
        for (auto& w : wheel) if (w.isSmoothing()) w.getNextValue();
        for (auto& b : bend) if (b.isSmoothing()) b.getNextValue();
        double l = 0, r = 0;
        if (activeVoices == 0) continue; // The output was cleared before the render loop.
        const auto outGain = juce::Decibels::decibelsToGain(values[output]);
        const auto saturation = juce::Decibels::decibelsToGain(values[drive]) - 1;
        const auto shaping = static_cast<int>(values[shapeMode]);
        const std::array laneGain {juce::Decibels::decibelsToGain(values[oscA + level]),
                                   juce::Decibels::decibelsToGain(values[oscB + level])};
        const std::array baseTune {std::exp2(values[oscA + tune] / 12), std::exp2(values[oscB + tune] / 12)};
        const auto pitchDepth = values[modA + first] * 0.01;
        std::array<double, 2> modStep {};
        for (int lane = 0; lane < 2; ++lane)
        {
            const auto i = modA + lane * modCount;
            const auto clockMode = static_cast<size_t>(values[i + clock]);
            modStep[lane] = (clockMode == 0 ? values[i + rate] : beatsPerSecond * cyclesPerBeat[clockMode]) / sampleRate;
        }
        const auto shapeFn = [saturation, shaping](double y)
        {
            if (saturation <= 0) return y;
            const auto driven = y * (1 + saturation);
            if (shaping == 1) return juce::jlimit(-1.0, 1.0, driven);
            if (shaping == 2) return 1.0 - 4.0 * std::abs(wrap(driven * 0.25 + 0.25) - 0.5);
            return driven / (1 + saturation * std::abs(y));
        };
        const juce::dsp::WaveShaper<double, decltype(shapeFn)> shape {shapeFn};
        for (auto& v : voices)
        {
            if (v.note < 0) continue;
            if (controlTick == 0) updateVoice(v);
            double mod[2] {};
            for (int lane = 0; lane < 2; ++lane)
            {
                const auto i = modA + lane * modCount;
                mod[lane] = modCurve(static_cast<int>(values[i + curve]), v.lfo[lane]);
                const auto next = v.lfo[lane] + modStep[lane];
                v.lfo[lane] = values[i + run] == 0 ? wrap(next) : juce::jmin(next, std::nextafter(1.0, 0.0));
            }
            const auto filterEnvelope = v.env[2].getNextSample();
            double x[2] {};
            for (int lane = 0; lane < 2; ++lane)
            {
                const auto i = lane * grainCount;
                const auto b = (values[modB + target] == 2 || values[modB + target] == lane) ? mod[1] : 0;
                const auto w = v.preview ? 0.0 : wheel[v.channel].getCurrentValue();
                const auto depth = juce::jlimit(0.0, 2.0, 1 + 0.01 * (b * values[crossDepth] + w * values[wheelDepth]));
                const auto a = (values[modA + target] == 2 || values[modA + target] == lane) ? mod[0] * depth : 0;
                const auto pitchOffset = a * pitchDepth;
                const auto hz = v.frequency * (v.preview ? 1.0 : bend[v.channel].getCurrentValue()) * baseTune[lane]
                              * (pitchOffset == 0 ? 1.0 : std::exp2(pitchOffset));
                const auto p = wrap(v.scan[lane] + (values[i + index] + a * values[modA + second]) * 0.01);
                const auto spectralShift = values[i + shift] + 0.24 * a * values[modA + third];
                x[lane] = bank.read(static_cast<int>(values[i + table]), p, v.phase[lane], spectralShift, hz, sampleRate)
                         * v.env[lane].getNextSample() * laneGain[lane]
                         * juce::jlimit(0.0, 2.0, 1 + b * values[modB + second] * 0.01);
                v.phase[lane] = wrap(v.phase[lane] + hz / sampleRate);
                v.scan[lane] = wrap(v.scan[lane] + (values[i + motion] + 0.04 * b * values[modB + first]) / sampleRate);
                if (controlTick == 0)
                {
                    const auto f = filterA + lane * filterCount;
                    const auto octaves = (filterEnvelope * values[envAmount] + b * values[modB + third]) * 0.04;
                    v.filterHz[lane] = juce::jlimit(1.0, sampleRate * 0.45, values[f + cutoff] * std::exp2(octaves));
                    if (values[f + mode] < 3) v.filters[lane].setCutoffFrequency(v.filterHz[lane]);
                }
            }
            const auto filtered = [&](int lane, double input)
            {
                const auto f = filterA + lane * filterCount;
                const auto type = static_cast<int>(values[f + mode]);
                const auto depth = (values[f + resonance] - butterworthQ) / (maxFilterQ - butterworthQ);
                if (type == 3 || type == 4)
                {
                    auto& delay = v.comb[lane];
                    auto& written = v.combWritten[lane];
                    const auto length = sampleRate / juce::jmax(20.0, v.filterHz[lane]);
                    const auto tapped = delay.popSample(0, length);
                    // A stolen voice must not inherit the preceding note's delay history.
                    const auto past = written >= static_cast<int>(std::ceil(length)) + 2
                                   && tapped >= -8 && tapped <= 8 ? tapped : 0.0;
                    const auto feedback = (type == 3 ? 0.92 : -0.92) * juce::jlimit(0.0, 1.0, depth);
                    const auto loop = past / (1 + std::abs(past));
                    delay.pushSample(0, juce::jlimit(-4.0, 4.0, input + feedback * loop));
                    if (written < delay.getMaximumDelayInSamples()) ++written;
                    return 0.5 * (input + (type == 3 ? past : -past));
                }
                v.combWritten[lane] = 0;
                if (type == 5)
                {
                    const auto carrier = std::sin(tau * v.filterPhase[lane]);
                    v.filterPhase[lane] = wrap(v.filterPhase[lane] + v.filterHz[lane] / sampleRate);
                    return input * lerp(1.0, carrier, juce::jlimit(0.0, 1.0, depth));
                }
                const auto y = v.filters[lane].processSample(0, input);
                if (y >= -16 && y <= 16) return y;
                v.filters[lane].reset();
                return 0.0;
            };
            const auto routing = static_cast<int>(values[route]);
            switch (routing)
            {
                case 1: x[0] = filtered(0, shape.processSample(x[0] + filtered(1, x[1]))); x[1] = 0; break;
                case 2: x[1] = filtered(1, shape.processSample(x[1] + filtered(0, x[0]))); x[0] = 0; break;
                case 3: break;
                case 4: x[0] = filtered(0, shape.processSample(x[0] + x[1])); x[1] = 0; break;
                case 5: x[1] = filtered(1, x[0] + x[1]); x[0] = 0; break;
                case 6: x[0] = shape.processSample(x[0]); break;
                case 7: x[0] = shape.processSample(x[0]); x[1] = filtered(1, x[1]); break;
                default: x[0] = filtered(0, shape.processSample(x[0])); x[1] = filtered(1, x[1]); break;
            }
            const auto mid = 0.5 * (x[0] + x[1]);
            const auto side = (routing == 0 || routing == 3 || routing >= 6)
                            ? 0.005 * values[width] * (x[0] - x[1]) : 0.0;
            const auto gain = 0.12 * v.velocity;
            l += gain * (mid + side);
            r += gain * (mid - side);
            if (!v.env[0].isActive() && !v.env[1].isActive()) retireVoice(v);
        }
        controlTick = (controlTick + 1) & 15;
        const auto a = bounded(outGain * (right ? l : 0.5 * (l + r)));
        const auto b = right ? bounded(outGain * r) : a;
        left[s] = static_cast<Float>(a);
        if (right) right[s] = static_cast<Float>(b);
        maxPeak = juce::jmax(maxPeak, std::abs(a), std::abs(b));
    }
    activeVoiceMeter.store(activeVoices, std::memory_order_relaxed);
    if (buffer.getNumSamples() > 0)
        peak.store(static_cast<float>(juce::jmax(maxPeak, peak.load(std::memory_order_relaxed)
            * std::exp(-3.0 * buffer.getNumSamples() / sampleRate))), std::memory_order_relaxed);
}

void GrainCurrentProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    juce::XmlElement xml("GrainCurrentState");
    xml.setAttribute("routeSchema", 2);
    xml.setAttribute("resonanceSchema", 2);
    for (auto* p : parameters) xml.setAttribute(p->getParameterID(), static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, dest);
}

void GrainCurrentProcessor::setStateInformation(const void* data, int length)
{
    if (auto xml = getXmlFromBinary(data, length); xml && xml->hasTagName("GrainCurrentState"))
        for (auto* p : parameters)
        {
            auto x = xml->getDoubleAttribute(p->getParameterID(), p->getDefaultValue());
            if (!(x >= 0 && x <= 1)) continue;
            if (xml->getIntAttribute("routeSchema") < 2 && xml->hasAttribute(p->getParameterID())
                && (p == parameters[route] || p == parameters[filterA + mode] || p == parameters[filterB + mode]))
                x = p->convertTo0to1(static_cast<float>(juce::roundToInt(x * 2)));
            if (xml->getIntAttribute("resonanceSchema") < 2 && xml->hasAttribute(p->getParameterID())
                && (p == parameters[filterA + resonance] || p == parameters[filterB + resonance]))
            {
                const juce::NormalisableRange<float> legacy {static_cast<float>(butterworthQ), legacyMaxFilterQ, 0.001f, 0.5f};
                const auto oldQ = legacy.snapToLegalValue(legacy.convertFrom0to1(static_cast<float>(x)));
                x = p->convertTo0to1(oldQ);
            }
            p->setValueNotifyingHost(static_cast<float>(x));
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new GrainCurrentProcessor; }
