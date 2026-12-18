#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>

namespace
{
constexpr double pi = 3.14159265358979323846;

uint32_t xorshift32(uint32_t& x) noexcept
{
    if (x == 0u) x = 0x9e3779b9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x;
}

double softClip(double x) noexcept
{
    if (!(x >= -100.0 && x <= 100.0)) return 0.0;
    return std::tanh(x);
}

double readDelay(const std::vector<double>& line, int write, double delay) noexcept
{
    const int size = static_cast<int>(line.size());
    if (size < 4) return 0.0;
    delay = juce::jlimit(1.0, static_cast<double>(size - 2), delay);
    double pos = static_cast<double>(write) - delay;
    while (pos < 0.0) pos += size;
    while (pos >= size) pos -= size;
    const int i0 = static_cast<int>(pos);
    const int i1 = i0 + 1 == size ? 0 : i0 + 1;
    const double fraction = pos - i0;
    const double value = line[static_cast<size_t>(i0)] + fraction *
        (line[static_cast<size_t>(i1)] - line[static_cast<size_t>(i0)]);
    return value >= -100.0 && value <= 100.0 ? value : 0.0;
}

template <typename T>
T safeOutput(double x, uint32_t& seed) noexcept
{
    if (!(x >= -100.0 && x <= 100.0)) x = 0.0;
    if (std::abs(x) < 1.0e-20) return T{};
    const int exponent = std::ilogb(std::abs(x) + 1.0e-30);
    const double random = static_cast<double>(xorshift32(seed)) / 4294967296.0;
    const double scale = sizeof(T) == sizeof(float) ? 1.0e-8 : 1.0e-17;
    const double dither = (random - 0.5) * std::ldexp(scale, exponent);
    return static_cast<T>(juce::jlimit(-2.0, 2.0, x + dither));
}

juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(juce::roundToInt(value * 100.0f)) + "%"; });
}

juce::AudioParameterFloatAttributes timeAttributes()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 0) + " ms"; });
}

juce::AudioParameterFloatAttributes dbAttributes()
{
    return juce::AudioParameterFloatAttributes().withStringFromValueFunction(
        [](float value, int) { return juce::String(value, 1) + " dB"; });
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    using Group = juce::AudioProcessorParameterGroup;

    auto heads = std::make_unique<Group>("heads", "HEAD SELECTOR", "|");
    juce::StringArray modes;
    modes.addArray({ "1 Repeat", "2 Repeat", "3 Repeat", "2+3 Repeat",
                     "1 Echo+Rev", "2 Echo+Rev", "3 Echo+Rev", "1+2 Echo+Rev",
                     "2+3 Echo+Rev", "1+3 Echo+Rev", "1+2+3 Echo+Rev", "Reverb Only" });
    auto mode = std::make_unique<juce::AudioParameterChoice>(juce::ParameterID("mode", 1), "Mode Selector", modes, 6);
    modeParam = mode.get();
    heads->addChild(std::move(mode));
    auto rate = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("repeat_rate", 1), "Repeat Rate",
        juce::NormalisableRange<float>(50.0f, 1000.0f, 1.0f, 0.55f), 300.0f, timeAttributes());
    rateParam = rate.get();
    heads->addChild(std::move(rate));
    addParameterGroup(std::move(heads));

    auto echo = std::make_unique<Group>("echo", "TAPE ECHO", "|");
    auto intensity = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("intensity", 1), "Intensity",
        juce::NormalisableRange<float>(0.0f, 1.1f, 0.001f), 0.4f, percentAttributes());
    intensityParam = intensity.get();
    echo->addChild(std::move(intensity));
    auto echoLevel = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("echo_volume", 1), "Echo Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.5f, percentAttributes());
    echoParam = echoLevel.get();
    echo->addChild(std::move(echoLevel));
    addParameterGroup(std::move(echo));

    auto tone = std::make_unique<Group>("tone", "TONE / SPRING", "|");
    auto reverbLevel = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("reverb_volume", 1), "Reverb Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.3f, percentAttributes());
    reverbParam = reverbLevel.get();
    tone->addChild(std::move(reverbLevel));
    auto bass = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("bass", 1), "Bass",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, dbAttributes());
    bassParam = bass.get();
    tone->addChild(std::move(bass));
    auto treble = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID("treble", 1), "Treble",
        juce::NormalisableRange<float>(-12.0f, 12.0f, 0.1f), 0.0f, dbAttributes());
    trebleParam = treble.get();
    tone->addChild(std::move(treble));
    addParameterGroup(std::move(tone));
}

const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRateHz = sampleRate > 0.0 ? sampleRate : 44100.0;
    overallscale = sampleRateHz / 44100.0;
    const int tapeSize = static_cast<int>(std::ceil(sampleRateHz * 3.0)) + 16;
    const std::array<double, 3> springTimes { 0.0297, 0.0371, 0.0411 };
    for (auto& channel : state)
    {
        channel.tape.assign(static_cast<size_t>(tapeSize), 0.0);
        for (size_t i = 0; i < channel.spring.size(); ++i)
        {
            const int delay = juce::jmax(8, juce::roundToInt(sampleRateHz * springTimes[i]));
            channel.spring[i].assign(static_cast<size_t>(delay + 1), 0.0);
        }
        channel.springWrite.fill(0);
        channel.springDamp.fill(0.0);
        channel.springLow.fill(0.0);
        channel.springHigh.fill(0.0);
        channel.tapeWrite = 0;
        channel.tapeLoss = channel.inputLow = channel.inputHigh = 0.0;
        channel.bassLow = channel.trebleLow = 0.0;
        channel.wowPhase = 0.0;
    }
    previousRate = rateParam->get();
    previousIntensity = intensityParam->get();
    previousEcho = echoParam->get();
    previousReverb = reverbParam->get();
    previousBass = bassParam->get();
    previousTreble = trebleParam->get();
    motorDelaySamples = previousRate * 0.001 * sampleRateHz;
}

void PluginProcessor::releaseResources() {}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo())
        && output == layouts.getMainInputChannelSet();
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this, {}, {}, nullptr,
        { { "mode", BasePluginEditor::Knob::FlutedSilver, 108 } });
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("SpaceEcho201");
    for (auto* parameter : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            xml->setAttribute(withId->paramID, parameter->getValue());
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("SpaceEcho201")) return;
    for (auto* parameter : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            if (xml->hasAttribute(withId->paramID))
                parameter->setValue(juce::jlimit(0.0f, 1.0f, (float) xml->getDoubleAttribute(withId->paramID)));
}

template <typename Sample>
void PluginProcessor::process(juce::AudioBuffer<Sample>& buffer) noexcept
{
    const int samples = buffer.getNumSamples();
    const int inputs = getTotalNumInputChannels();
    const int outputs = getTotalNumOutputChannels();
    for (int ch = inputs; ch < outputs; ++ch) buffer.clear(ch, 0, samples);
    if (getBus(false, 0) == nullptr || getBus(true, 0) == nullptr
        || !getBus(false, 0)->isEnabled() || !getBus(true, 0)->isEnabled()) return;

    auto output = getBusBuffer(buffer, false, 0);
    auto input = getBusBuffer(buffer, true, 0);
    const int channels = juce::jmin(2, juce::jmin(input.getNumChannels(), output.getNumChannels()));
    if (channels == 0) return;

    const double targetRate = rateParam->get();
    const double targetIntensity = intensityParam->get();
    const double targetEcho = echoParam->get();
    const double targetReverb = reverbParam->get();
    const double targetBass = bassParam->get();
    const double targetTreble = trebleParam->get();
    const int mode = juce::jlimit(0, 11, modeParam->getIndex());
    const double bassCoeff = std::exp(-2.0 * pi * 240.0 / sampleRateHz);
    const double trebleCoeff = std::exp(-2.0 * pi * 2600.0 / sampleRateHz);
    const double inputLowCoeff = std::exp(-2.0 * pi * 180.0 / sampleRateHz);
    const double inputHighCoeff = std::exp(-2.0 * pi * 9000.0 / sampleRateHz);
    const double desiredLossCoeff = std::exp(-2.0 * pi * juce::jlimit(1800.0, 7000.0,
        4100.0 * std::pow(10.0, (targetTreble / 12.0) * 0.18)) / sampleRateHz);

    const double dr = targetRate - previousRate;
    const double di = targetIntensity - previousIntensity;
    const double de = targetEcho - previousEcho;
    const double dv = targetReverb - previousReverb;
    const double db = targetBass - previousBass;
    const double dt = targetTreble - previousTreble;
    const bool head1 = mode == 0 || mode == 4 || mode == 7 || mode == 9 || mode == 10;
    const bool head2 = mode == 1 || mode == 3 || mode == 5 || mode == 7 || mode == 8 || mode == 10;
    const bool head3 = mode == 2 || mode == 3 || mode == 6 || mode == 8 || mode == 9 || mode == 10;
    const bool reverbOn = mode >= 4;
    const double reverbFeedback = std::exp(-3.0 * (0.0371 / 2.2));
    const double motorAlpha = 1.0 - std::exp(-1.0 / (0.72 * sampleRateHz));

    for (int i = 0; i < samples; ++i)
    {
        const double f = samples > 1 ? static_cast<double>(i + 1) / samples : 1.0;
        const double rate = previousRate + dr * f;
        const double intensity = previousIntensity + di * f;
        const double echoLevel = previousEcho + de * f;
        const double reverbLevel = previousReverb + dv * f;
        const double bassDb = previousBass + db * f;
        const double trebleDb = previousTreble + dt * f;
        motorDelaySamples += (rate * 0.001 * sampleRateHz - motorDelaySamples) * motorAlpha;
        const double bassGain = std::pow(10.0, bassDb / 20.0);
        const double trebleGain = std::pow(10.0, trebleDb / 20.0);

        for (int ch = 0; ch < channels; ++ch)
        {
            auto& s = state[static_cast<size_t>(ch)];
            const double dry = static_cast<double>(input.getSample(ch, i));
            const double inputDither = (static_cast<double>(xorshift32(s.dither)) / 4294967296.0 - 0.5) * 2.0e-24;
            const double source = (dry >= -100.0 && dry <= 100.0 ? dry : 0.0) + inputDither;

            // Colored transistor preamp feeding both the tape and spring tank, never the dry path.
            s.inputLow = inputLowCoeff * s.inputLow + (1.0 - inputLowCoeff) * source;
            s.inputHigh = inputHighCoeff * s.inputHigh + (1.0 - inputHighCoeff) * source;
            const double preamp = softClip((source + 0.08 * s.inputLow - 0.035 * (source - s.inputHigh)) * 1.1) / 1.1;

            const double wobble = (std::sin(s.wowPhase) + 0.28 * std::sin(2.17 * s.wowPhase + 0.7)) * 1.55 * overallscale;
            s.wowPhase += 2.0 * pi * (0.83 + 0.09 * ch) / sampleRateHz;
            if (s.wowPhase >= 2.0 * pi) s.wowPhase -= 2.0 * pi;
            const double baseDelay = juce::jlimit(1.0, static_cast<double>(s.tape.size() - 2), motorDelaySamples);
            double echo = 0.0;
            double feedbackMix = 0.0;
            if (head1) { const double tap = readDelay(s.tape, s.tapeWrite, baseDelay + wobble); echo += tap; feedbackMix += tap; }
            if (head2) { const double tap = readDelay(s.tape, s.tapeWrite, baseDelay * 2.0 + wobble); echo += tap; feedbackMix += tap; }
            if (head3) { const double tap = readDelay(s.tape, s.tapeWrite, baseDelay * 3.0 + wobble); echo += tap; feedbackMix += tap; }
            // One-pole tape loss in the feedback loop; hotter Treble retains more top end.
            s.tapeLoss = desiredLossCoeff * s.tapeLoss + (1.0 - desiredLossCoeff) * feedbackMix;
            const double tapeFeedback = softClip((s.tapeLoss * intensity) * 1.35) / 1.35;
            s.tape[static_cast<size_t>(s.tapeWrite)] = preamp + tapeFeedback;
            if (++s.tapeWrite >= static_cast<int>(s.tape.size())) s.tapeWrite = 0;

            // Wet-only two-band shelving tone stack.
            s.bassLow = bassCoeff * s.bassLow + (1.0 - bassCoeff) * echo;
            const double bassShaped = echo + (bassGain - 1.0) * s.bassLow;
            s.trebleLow = trebleCoeff * s.trebleLow + (1.0 - trebleCoeff) * bassShaped;
            const double echoOut = bassShaped + (trebleGain - 1.0) * (bassShaped - s.trebleLow);

            // Three short, cross-coupled delay lines form a compact spring-like FDN.
            double revOut = 0.0;
            if (reverbOn)
            {
                std::array<double, 3> taps{};
                double sum = 0.0;
                for (size_t line = 0; line < 3; ++line)
                {
                    const auto& ring = s.spring[line];
                    const int pos = s.springWrite[line];
                    const int read = pos;
                    taps[line] = ring[static_cast<size_t>(read)];
                    sum += taps[line];
                }
                for (size_t line = 0; line < 3; ++line)
                {
                    const double mixed = (2.0 / 3.0) * sum - taps[line];
                    s.springDamp[line] = 0.72 * s.springDamp[line] + 0.28 * mixed;
                    const double bandLowA = 0.91 * s.springLow[line] + 0.09 * s.springDamp[line];
                    const double bandLowB = 0.78 * s.springHigh[line] + 0.22 * s.springDamp[line];
                    s.springLow[line] = bandLowA;
                    s.springHigh[line] = bandLowB;
                    const double boing = (bandLowB - bandLowA) * 0.10;
                    const double feed = preamp * 0.19 + reverbFeedback * (s.springDamp[line] + boing);
                    auto& ring = s.spring[line];
                    ring[static_cast<size_t>(s.springWrite[line])] = softClip(feed * 1.25) / 1.25;
                    if (++s.springWrite[line] >= static_cast<int>(ring.size())) s.springWrite[line] = 0;
                }
                revOut = (taps[0] - taps[1] + taps[2]) * 0.42;
            }

            const double mixed = dry + echoOut * echoLevel + revOut * reverbLevel;
            output.setSample(ch, i, safeOutput<Sample>(mixed, s.dither));
        }
    }
    previousRate = targetRate;
    previousIntensity = targetIntensity;
    previousEcho = targetEcho;
    previousReverb = targetReverb;
    previousBass = targetBass;
    previousTreble = targetTreble;
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ignoreUnused(midi);
    juce::ScopedNoDenormals noDenormals;
    process(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    juce::ignoreUnused(midi);
    juce::ScopedNoDenormals noDenormals;
    process(buffer);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PluginProcessor(); }
