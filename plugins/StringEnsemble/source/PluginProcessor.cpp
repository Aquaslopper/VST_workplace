#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <bit>
#include <cmath>

namespace
{
using Group = juce::AudioProcessorParameterGroup;
constexpr double pi = juce::MathConstants<double>::pi;

// Inspect exponent bits even under MSVC /fp:fast.
bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double wrap(double phase) noexcept { return phase - std::floor(phase); }

// Periodic parabolic sine approximation, corrected near the zero crossings.
double wave(double phase) noexcept
{
    const double x = 2.0 * phase - 1.0;
    const double y = 4.0 * x * (std::abs(x) - 1.0);
    return y * (0.775 + 0.225 * std::abs(y));
}

double saw(double phase, double step) noexcept
{
    double x = 2.0 * phase - 1.0;
    if (phase < step)
    {
        const double t = 1.0 - phase / step;
        x += t * t;
    }
    else if (phase > 1.0 - step)
    {
        const double t = (phase - 1.0) / step + 1.0;
        x -= t * t;
    }
    return x;
}

// Fade each octave out before Nyquist, rather than folding high notes back down.
double rolloff(double step) noexcept { return juce::jlimit(0.0, 1.0, (0.49 - step) * 10.0); }

template <typename T>
T output(double x, uint32_t& seed) noexcept
{
    if (!finiteValue(x) || std::abs(x) < 1.0e-24)
        return T{};
    // Smooth saturation, followed by floating-point dither and a hard ceiling.
    x /= std::sqrt(1.0 + x * x);
    int exponent = 0;
    std::frexp(x, &exponent);
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    const double noise = (static_cast<double>(seed) - 2147483648.0) * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    x += std::ldexp(noise, exponent + 62);
    return static_cast<T>(juce::jlimit(-0.95, 0.95, x));
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    auto group = [](const char* id, const char* name) { return std::make_unique<Group>(id, name, "|"); };
    auto add = [this](Group& row, Param index, const char* id, const char* label, float initial,
                      float lo = 0, float hi = 100, const char* unit = "%", float skew = 1.0f)
    {
        const bool integer = index == voiceLimit;
        // Qualify repeated names for the host; the shared editor strips the section prefix.
        const juce::String prefix = index <= tone ? "Strings " : index <= org2 ? "Organ / Global "
                                  : index <= envAmount ? "Brass " : "";
        const auto attrs = juce::AudioParameterFloatAttributes().withLabel(unit).withStringFromValueFunction(
            [unit, integer, hi](float value, int)
            {
                return juce::String(value, integer || hi >= 100 ? 0 : hi <= 10 ? 2 : 1) + unit;
            });
        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID(id, 1), prefix + label,
            juce::NormalisableRange<float>(lo, hi, integer ? 1.0f : 0.0f, skew), initial, attrs);
        params[index] = p.get();
        row.addChild(std::move(p));
    };
    auto strings = group("strings", "Strings");
    auto stops = group("strings_stops", "Registers");
    add(*stops, str16, "str16", "16'", 44);
    add(*stops, str8, "str8", "8'", 85);
    add(*stops, str4, "str4", "4'", 23);
    strings->addChild(std::move(stops));
    auto swell = group("swell", "Strings + Organ");
    add(*swell, attack, "attack", "Attack", 0.46f, 0.005f, 5, " s", 0.4f);
    add(*swell, release, "release", "Release", 2.8f, 0.02f, 10, " s", 0.5f);
    strings->addChild(std::move(swell));
    add(*strings, tone, "tone", "Tone", 49);
    addParameterGroup(std::move(strings));

    auto organ = group("organ", "Organ / Global");
    auto pipes = group("pipes", "Registers");
    add(*pipes, org16, "org16", "16'", 0);
    add(*pipes, org8, "org8", "8'", 12);
    add(*pipes, org4, "org4", "4'", 0);
    add(*pipes, org2, "org2", "2'", 0);
    organ->addChild(std::move(pipes));
    auto modulation = group("modulation", "Vibrato");
    add(*modulation, speed, "speed", "Vib Hz", 5.1f, 0.1f, 9, " Hz");
    add(*modulation, depth, "depth", "Vib Amt", 5, 0, 50, " ct");
    add(*modulation, delayTime, "delay", "Vib Delay", 0.55f, 0, 4, " s");
    organ->addChild(std::move(modulation));
    auto tuning = group("tuning", "Tuning");
    add(*tuning, tune, "tune", "Tune", 0, -50, 50, " ct");
    add(*tuning, drift, "drift", "Drift", 24);
    organ->addChild(std::move(tuning));
    add(*organ, voiceLimit, "voices", "Voices", 8, 1, maxVoices, "");
    addParameterGroup(std::move(organ));

    auto brass = group("brass", "Brass");
    auto horns = group("horns", "Registers");
    add(*horns, br16, "br16", "16'", 0);
    add(*horns, br8, "br8", "8'", 9);
    add(*horns, br4, "br4", "4'", 0);
    brass->addChild(std::move(horns));
    auto env = group("envelope", "Brass envelope");
    add(*env, brAttack, "br_attack", "Attack", 0.65f, 0.005f, 5, " s", 0.4f);
    add(*env, brDecay, "br_decay", "Decay", 1.2f, 0.01f, 5, " s", 0.5f);
    add(*env, brSustain, "br_sustain", "Sustain", 62);
    add(*env, brRelease, "br_release", "Release", 1.9f, 0.02f, 10, " s", 0.5f);
    brass->addChild(std::move(env));
    auto filter = group("filter", "Brass filter");
    add(*filter, cutoff, "cutoff", "Cutoff", 920, 60, 14000, " Hz", 0.3f);
    add(*filter, resonance, "resonance", "Res", 22);
    add(*filter, envAmount, "env_amount", "Env", 38);
    brass->addChild(std::move(filter));
    addParameterGroup(std::move(brass));

    auto ensemble = group("ensemble", "Ensemble");
    auto chorus = group("chorus", "Motion");
    add(*chorus, rate, "rate", "Rate", 0.34f, 0.08f, 1.2f, " Hz");
    add(*chorus, amount, "amount", "Depth", 63);
    ensemble->addChild(std::move(chorus));
    add(*ensemble, mix, "mix", "Mix", 57);
    add(*ensemble, width, "width", "Width", 85);
    add(*ensemble, volume, "volume", "Volume", 58);
    addParameterGroup(std::move(ensemble));
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this, { "str16", "str8", "str4", "attack", "release",
        "org16", "org8", "org4", "org2", "br16", "br8", "br4",
        "br_attack", "br_decay", "br_sustain", "br_release" });
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto out = layout.getMainOutputChannelSet();
    return layout.getMainInputChannelSet().isDisabled()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

PluginProcessor::Values PluginProcessor::targets() const noexcept
{
    Values values {};
    for (size_t i = 0; i < values.size(); ++i)
    {
        const auto& range = params[i]->getNormalisableRange();
        const double x = params[i]->get();
        values[i] = finiteValue(x) ? juce::jlimit<double>(range.start, range.end, x) : range.start;
    }
    // Interpolate rates and filter coefficients, not expensive per-sample transforms.
    for (auto i : { attack, release, brAttack, brDecay, brRelease })
        values[i] = dt / values[i];
    values[tone] = 1.0 - std::exp(-2.0 * pi * dt * 480.0 * std::exp2(values[tone] * 0.05));
    values[tune] = std::exp2(values[tune] / 1200.0);
    return values;
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const double overallscale = sampleRate > 0.0 && finiteValue(sampleRate) ? sampleRate / 44100.0 : 1.0;
    dt = 1.0 / (44100.0 * overallscale);
    line.assign(static_cast<size_t>(0.035 / dt) + 4, 0.0);
    fade = std::exp(-dt / 0.0015);
    wetCoeff = 1.0 - std::exp(-2.0 * pi * 6500.0 * dt);
    reset();
}

void PluginProcessor::reset()
{
    active = writeIndex = filled = 0;
    pedal.fill(false);
    serial = 0;
    clockSeconds = stealTail = vibrato = slow = fast = colour = wetLow = 0.0;
    current = targets();
}

void PluginProcessor::Voice::releaseKey() noexcept
{
    if (releasing) return;
    releasing = true;
    strTail = strings;
    brTail = brass;
}

void PluginProcessor::steal() noexcept
{
    // Retire the oldest release first, then sustained notes, then held keys.
    const auto priority = [](const Voice& v) { return v.releasing ? 0 : v.held ? 2 : 1; };
    int victim = 0;
    for (int i = 1; i < active; ++i)
    {
        const auto& a = voices[i];
        const auto& b = voices[victim];
        if (priority(a) < priority(b) || (priority(a) == priority(b) && a.order < b.order))
            victim = i;
    }
    stealTail += voices[victim].last;
    voices[victim] = voices[--active];
}

void PluginProcessor::midi(const juce::MidiMessageMetadata& event) noexcept
{
    // Read short messages directly; never allocate for incoming SysEx.
    if (event.numBytes < 3) return;
    const int type = event.data[0] & 0xf0;
    const int ch = event.data[0] & 15;
    const int key = event.data[1] & 127;
    const int value = event.data[2] & 127;
    if (type == 0x90 && value != 0)
    {
        if (active >= limit) steal();
        auto& v = voices[active++];
        v = Voice{};
        v.key = key;
        v.channel = ch;
        v.order = ++serial;
        v.velocity = std::sqrt(value / 127.0);
        const double hz = 220.0 * std::exp2((key - 69) / 12.0);
        v.increment = hz * dt;
        v.phase = wrap(clockSeconds * hz);
        v.detune = wrap(0.618034 * static_cast<double>(serial));
        return;
    }
    if (type == 0x80 || type == 0x90)
    {
        Voice* oldest = nullptr;
        for (int i = 0; i < active; ++i)
        {
            auto& v = voices[i];
            if (v.channel == ch && v.key == key && v.held && (!oldest || v.order < oldest->order))
                oldest = &v;
        }
        if (oldest)
        {
            oldest->held = false;
            if (!pedal[ch]) oldest->releaseKey();
        }
        return;
    }
    if (type != 0xb0) return;
    if (key == 120) // Silence the shared effects immediately as well.
    {
        for (int i = active - 1; i >= 0; --i)
            if (voices[i].channel == ch) voices[i] = voices[--active];
        filled = 0;
        colour = wetLow = stealTail = 0.0;
        pedal[ch] = false;
        return;
    }
    if (key != 64 && key != 121 && key != 123) return;
    pedal[ch] = key == 64 && value >= 64;
    for (int i = 0; i < active; ++i)
    {
        auto& v = voices[i];
        if (v.channel != ch) continue;
        if (key == 123) v.held = false;
        if (!v.held && !pedal[ch]) v.releaseKey();
    }
}

double PluginProcessor::renderVoice(Voice& v, double pitch) noexcept
{
    const auto& p = current;
    if (v.releasing)
    {
        v.strings = juce::jmax(0.0, v.strings - v.strTail * p[release]);
        v.brass = juce::jmax(0.0, v.brass - v.brTail * p[brRelease]);
    }
    else
    {
        v.strings = juce::jmin(1.0, v.strings + p[attack]);
        if (v.attacking)
        {
            v.brass = juce::jmin(1.0, v.brass + p[brAttack]);
            v.attacking = v.brass < 1.0;
        }
        else
        {
            v.decayPhase = juce::jmin(1.0, v.decayPhase + p[brDecay]);
            v.brass = 1.0 - v.decayPhase * (1.0 - p[brSustain] * 0.01);
        }
    }
    v.age += dt;
    const double onset = juce::jlimit(0.0, 1.0, (v.age - p[delayTime]) * 2.5);
    const double wander = wave(wrap(v.detune + slow)) * p[drift] * 0.085;
    const double step = v.increment * p[tune] * (1.0 + 0.000577623 * (pitch * onset + wander));
    const double a = v.phase;
    const double b = wrap(a * 2.0), c = wrap(b * 2.0), d = wrap(c * 2.0);
    v.phase = wrap(a + step);
    const double r16 = rolloff(step), r8 = rolloff(2 * step), r4 = rolloff(4 * step);
    const double s16 = saw(a, step) * r16, s8 = saw(b, step * 2) * r8, s4 = saw(c, step * 4) * r4;
    const double strings = s16 * p[str16] + s8 * p[str8] + s4 * p[str4];
    const double organ = wave(a) * r16 * p[org16] + wave(b) * r8 * p[org8]
                       + wave(c) * r4 * p[org4] + wave(d) * rolloff(step * 8) * p[org2];

    // Asymmetric pulse bank into a per-note topology-preserving state-variable lowpass.
    double filtered = 0.0;
    if (p[br16] + p[br8] + p[br4] > 0.0)
    {
        const double pulse = (s16 - saw(wrap(a + 0.38), step) * r16) * p[br16]
                           + (s8 - saw(wrap(b + 0.38), 2 * step) * r8) * p[br8]
                           + (s4 - saw(wrap(c + 0.38), 4 * step) * r4) * p[br4];
        const double f = juce::jmin(0.35, dt * p[cutoff] * (1.0 + 0.07 * p[envAmount] * v.brass));
        const double x = pi * f;
        const double g = x * (15.0 - x*x) / (15.0 - 6.0*x*x); // tan approximation
        const double k = 2.0 - 0.016 * p[resonance];
        const double band = (v.band + g * (pulse - v.low)) / (1.0 + g * (g + k));
        filtered = v.low + g * band;
        v.band = 2.0 * band - v.band;
        v.low = 2.0 * filtered - v.low;
    }
    else v.band = v.low = 0.0;
    const double swell = v.strings * v.strings * (3.0 - 2.0 * v.strings);
    v.last = v.velocity * 0.0015 * ((strings - organ) * swell + 0.7 * filtered * v.brass);
    return v.last;
}

double PluginProcessor::tap(double seconds) const noexcept
{
    const double offset = seconds / dt;
    const int n = static_cast<int>(offset);
    if (n < 1 || n + 1 > filled) return 0.0;
    int i = writeIndex - n;
    if (i < 0) i += static_cast<int>(line.size());
    const int j = i == 0 ? static_cast<int>(line.size()) - 1 : i - 1;
    return line[i] + (offset - n) * (line[j] - line[i]);
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer, juce::MidiBuffer& events)
{
    juce::ScopedNoDenormals noDenormals;
    const auto* outBus = getBus(false, 0);
    const int samples = buffer.getNumSamples();
    const int channels = buffer.getNumChannels();
    buffer.clear();
    if (!outBus || !outBus->isEnabled() || channels == 0 || line.empty())
    {
        events.clear();
        return;
    }
    auto* left = buffer.getWritePointer(0);
    auto* right = channels > 1 ? buffer.getWritePointer(1) : nullptr;
    const auto next = targets();
    limit = juce::jlimit(1, maxVoices, juce::roundToInt(next[voiceLimit]));
    while (active > limit) steal();
    Values delta {};
    const double scale = 1.0 / juce::jmax(1, samples);
    for (size_t i = 0; i < count; ++i)
        delta[i] = (next[i] - current[i]) * scale;

    auto event = events.begin();
    const auto end = events.end();
    for (int n = 0; n < samples; ++n)
    {
        while (event != end && (*event).samplePosition <= n)
        {
            midi(*event);
            ++event;
        }
        for (size_t i = 0; i < count; ++i) current[i] += delta[i];
        clockSeconds += dt;
        vibrato = wrap(vibrato + current[speed] * dt);
        slow = wrap(slow + current[rate] * dt);
        fast = wrap(fast + (4.7 + current[rate]) * dt);
        const double pitch = wave(vibrato) * current[depth];
        double sum = stealTail;
        stealTail *= fade;
        for (int i = 0; i < active;)
        {
            auto& v = voices[i];
            sum += renderVoice(v, pitch);
            if (v.releasing && v.strings <= 0.0 && v.brass <= 0.0)
                v = voices[--active];
            else
                ++i;
        }
        colour += current[tone] * (sum - colour);
        wetLow += wetCoeff * (colour - wetLow);
        line[writeIndex] = wetLow;

        // Three staggered delay heads. Opposing fast motion keeps the centre stable.
        const auto head = [&](double base, double phase)
        {
            const double motion = 0.0026 * wave(wrap(slow + phase)) + 0.00024 * wave(wrap(fast - phase));
            return tap(base + current[amount] * 0.01 * motion);
        };
        const double a = head(0.012, 0.0);
        const double b = head(0.017, 1.0 / 3.0);
        const double c = head(0.022, 2.0 / 3.0);
        if (++writeIndex == static_cast<int>(line.size())) writeIndex = 0;
        if (filled < static_cast<int>(line.size()) - 1) ++filled;
        const double wet = current[mix] * 0.01;
        const double mid = colour * (1.0 - wet) + wet * (a + b + c) / 3.0;
        const double side = wet * current[width] * 0.01 * (a - c) / 3.0;
        const double gain = current[volume] * 0.01;
        left[n] = output<T>((mid + (right ? side : 0.0)) * gain, fpdL);
        if (right) right[n] = output<T>((mid - side) * gain, fpdR);
    }
    // Hosts may flush MIDI with a zero-length block.
    while (event != end)
    {
        midi(*event);
        ++event;
    }
    current = next;
    events.clear();
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& events)
{
    render(buffer, events);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& events)
{
    render(buffer, events);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("stringensemble");
    for (juce::AudioProcessorParameterWithID* p : params) xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destination);
}

void PluginProcessor::setStateInformation(const void* data, int bytes)
{
    const auto xml = getXmlFromBinary(data, bytes);
    if (!xml || !xml->hasTagName("stringensemble")) return;
    for (auto* p : params)
    {
        if (!xml->hasAttribute(p->paramID)) continue;
        const double value = xml->getDoubleAttribute(p->paramID);
        if (finiteValue(value)) p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
