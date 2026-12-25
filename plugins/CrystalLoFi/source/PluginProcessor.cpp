#include "PluginProcessor.h"

#include "CrystalLoFiEditor.h"

#include <cmath>
#include <memory>

namespace
{

float readParameter(const std::atomic<float>* parameter) noexcept
{
    return parameter != nullptr ? parameter->load(std::memory_order_relaxed) : 0.0f;
}

// Power-law skew with an interior centre (see the parameter record in
// README.md): the centre is the raw value sitting at knob/slider centre.
juce::NormalisableRange<float> skewedRange(float start, float end, float interval, float centre)
{
    auto range = juce::NormalisableRange<float> { start, end, interval };
    range.setSkewForCentre(centre);
    return range;
}

juce::String formatHz(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 2) + " kHz";
    return juce::String(static_cast<int>(std::round(value))) + " Hz";
}

float hzFromString(const juce::String& text)
{
    const auto cleaned = text.trim().toUpperCase();
    const float value = cleaned.getFloatValue();
    return cleaned.endsWith("KHZ") ? value * 1000.0f : value;
}

juce::String formatMs(float value, int)
{
    if (value >= 1000.0f)
        return juce::String(value / 1000.0f, 2) + "S";
    return juce::String(static_cast<int>(std::round(value))) + " ms";
}

float msFromString(const juce::String& text)
{
    const auto cleaned = text.trim().toUpperCase();
    const float value = cleaned.getFloatValue();
    // "MS" must be checked before the bare "S" suffix of seconds.
    return cleaned.endsWith("MS") ? value : value * 1000.0f;
}

juce::String formatPercent(float value, int)
{
    return juce::String(static_cast<int>(std::round(value))) + " %";
}

float percentFromString(const juce::String& text)
{
    return text.trim().getFloatValue();
}

juce::String formatDb(float value, int)
{
    if (std::abs(value) < 0.05f)
        value = 0.0f;
    return juce::String(value, 1) + " dB";
}

float dbFromString(const juce::String& text)
{
    return text.trim().getFloatValue();
}

} // namespace

CrystalLoFiProcessor::CrystalLoFiProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "crystalLofiState", createParameterLayout()),
      floatEngine(std::make_unique<crystal_lofi::Engine<float>>()),
      doubleEngine(std::make_unique<crystal_lofi::Engine<double>>())
{
    waveParameter = parameters.getRawParameterValue("wave");
    cutoffParameter = parameters.getRawParameterValue("cutoff");
    resoParameter = parameters.getRawParameterValue("reso");
    attackParameter = parameters.getRawParameterValue("attack");
    decayParameter = parameters.getRawParameterValue("decay");
    sustainParameter = parameters.getRawParameterValue("sustain");
    releaseParameter = parameters.getRawParameterValue("release");
    wowParameter = parameters.getRawParameterValue("wow");
    crushParameter = parameters.getRawParameterValue("crush");
    noiseParameter = parameters.getRawParameterValue("noise");
    volumeParameter = parameters.getRawParameterValue("volume");

    jassert(waveParameter != nullptr && cutoffParameter != nullptr && resoParameter != nullptr
            && attackParameter != nullptr && decayParameter != nullptr && sustainParameter != nullptr
            && releaseParameter != nullptr && wowParameter != nullptr && crushParameter != nullptr
            && noiseParameter != nullptr && volumeParameter != nullptr);
}

juce::AudioProcessorValueTreeState::ParameterLayout CrystalLoFiProcessor::createParameterLayout()
{
    using Attributes = juce::AudioParameterFloatAttributes;

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    // Order is saved state: Triangle, Square, Saw, Sine (see LofiEngine.h).
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { "wave", 1 }, "Waveform",
        juce::StringArray { "Triangle", "Square", "Saw", "Sine" }, crystal_lofi::waveTriangle));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "cutoff", 1 }, "Cutoff", skewedRange(100.0f, 14000.0f, 1.0f, 1800.0f), 2400.0f,
        Attributes().withLabel("Hz")
            .withStringFromValueFunction(formatHz)
            .withValueFromStringFunction(hzFromString)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "reso", 1 }, "Resonance",
        juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 12.0f,
        Attributes().withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(percentFromString)));

    const auto timeAttributes = [](const char* unit)
    {
        return Attributes().withLabel(unit)
            .withStringFromValueFunction(formatMs)
            .withValueFromStringFunction(msFromString);
    };

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "attack", 1 }, "Attack", skewedRange(1.0f, 2000.0f, 0.1f, 50.0f), 30.0f,
        timeAttributes("ms")));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "decay", 1 }, "Decay", skewedRange(1.0f, 2000.0f, 0.1f, 200.0f), 200.0f,
        timeAttributes("ms")));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "sustain", 1 }, "Sustain",
        juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 70.0f,
        Attributes().withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(percentFromString)));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "release", 1 }, "Release", skewedRange(1.0f, 4000.0f, 0.1f, 400.0f), 500.0f,
        timeAttributes("ms")));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "wow", 1 }, "Wow", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 30.0f,
        Attributes().withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(percentFromString)));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "crush", 1 }, "Crush", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 25.0f,
        Attributes().withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(percentFromString)));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "noise", 1 }, "Noise", juce::NormalisableRange<float> { 0.0f, 100.0f, 0.1f }, 8.0f,
        Attributes().withLabel("%")
            .withStringFromValueFunction(formatPercent)
            .withValueFromStringFunction(percentFromString)));

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "volume", 1 }, "Volume",
        juce::NormalisableRange<float> { -24.0f, 6.0f, 0.01f }, -6.0f,
        Attributes().withLabel("dB")
            .withStringFromValueFunction(formatDb)
            .withValueFromStringFunction(dbFromString)));

    return layout;
}

CrystalLoFiProcessor::~CrystalLoFiProcessor() = default;

const juce::String CrystalLoFiProcessor::getName() const
{
    return JucePlugin_Name;
}

bool CrystalLoFiProcessor::acceptsMidi() const
{
    return true;
}

bool CrystalLoFiProcessor::producesMidi() const
{
    return false;
}

bool CrystalLoFiProcessor::isMidiEffect() const
{
    return false;
}

double CrystalLoFiProcessor::getTailLengthSeconds() const
{
    // Longest release (4 s) plus margin; the voices themselves go silent.
    return 5.0;
}

int CrystalLoFiProcessor::getNumPrograms()
{
    return 1;
}

int CrystalLoFiProcessor::getCurrentProgram()
{
    return 0;
}

void CrystalLoFiProcessor::setCurrentProgram(int index)
{
    juce::ignoreUnused(index);
}

const juce::String CrystalLoFiProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    // Steinberg's VST3 validator fails plugins whose single default program has no name
    return "Default";
}

void CrystalLoFiProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void CrystalLoFiProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    floatEngine->prepare(sampleRate);
    doubleEngine->prepare(sampleRate);
    prepared = true;
}

void CrystalLoFiProcessor::releaseResources()
{
    prepared = false;
}

bool CrystalLoFiProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    return output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo();
}

bool CrystalLoFiProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

crystal_lofi::Settings CrystalLoFiProcessor::snapshotSettings() const noexcept
{
    crystal_lofi::Settings settings;

    settings.wave = juce::jlimit(0, crystal_lofi::numWaves - 1,
                                 static_cast<int>(std::round(readParameter(waveParameter))));
    settings.cutoffHz = readParameter(cutoffParameter);

    // Resonance % -> Q, exponential from the Butterworth point (0.7071) at
    // 0% to Q 6.0 at 100%. Recorded in README.md; the mapping lives only here.
    const double resoFraction = juce::jlimit(0.0f, 100.0f, readParameter(resoParameter)) / 100.0;
    settings.resonanceQ = static_cast<float>(
        0.70710678 * std::exp(std::log(6.0 / 0.70710678) * resoFraction));

    settings.attack = readParameter(attackParameter) * 0.001f;
    settings.decay = readParameter(decayParameter) * 0.001f;
    settings.sustain = readParameter(sustainParameter) * 0.01f;
    settings.release = readParameter(releaseParameter) * 0.001f;

    settings.wowAmount = readParameter(wowParameter) * 0.01f;
    settings.crushAmount = readParameter(crushParameter) * 0.01f;
    settings.noiseAmount = readParameter(noiseParameter) * 0.01f;
    settings.masterGain = juce::Decibels::decibelsToGain(readParameter(volumeParameter));

    return settings;
}

void CrystalLoFiProcessor::pushUiNote(int noteNumber, bool noteOn, float velocity) noexcept
{
    const int head = uiQueueHead.load(std::memory_order_relaxed);
    const int next = (head + 1) % uiQueueSize;
    if (next == uiQueueTail.load(std::memory_order_acquire))
        return; // queue full: drop rather than block the message thread

    uiQueueNotes[static_cast<size_t>(head)] = noteNumber;
    uiQueueVelocities[static_cast<size_t>(head)] = velocity;
    uiQueueKinds[static_cast<size_t>(head)] = noteOn ? 1 : 2;
    uiQueueHead.store(next, std::memory_order_release);
}

template <typename Sample>
void CrystalLoFiProcessor::handleMidiMessage(const unsigned char* data, int numBytes,
                                             crystal_lofi::Engine<Sample>& engine) noexcept
{
    if (data == nullptr || numBytes < 1)
        return;

    const auto status = data[0];
    const auto type = static_cast<unsigned char>(status & 0xf0);
    const int channel = (status & 0x0f) + 1;

    if (numBytes >= 3)
    {
        const int data1 = data[1];
        const int data2 = data[2];
        if (type == 0x90 && data2 != 0)
        {
            engine.noteOn(channel, data1, static_cast<float>(data2) / 127.0f);
            lastNote.store(data1, std::memory_order_relaxed);
        }
        else if (type == 0x80 || (type == 0x90 && data2 == 0))
        {
            engine.noteOff(channel, data1);
        }
        else if (type == 0xb0 && (data1 == 120 || data1 == 123))
        {
            engine.allNotesOff(channel, data1 == 120);
        }
        else if (type == 0xe0)
        {
            engine.setPitchBend(channel, (data2 << 7) | data1);
        }
    }
}

template <typename Sample>
void CrystalLoFiProcessor::processAudio(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midiMessages,
                                        crystal_lofi::Engine<Sample>& engine)
{
    buffer.clear();

    auto* outputBus = getBus(false, 0);
    if (outputBus == nullptr || !outputBus->isEnabled() || buffer.getNumChannels() == 0 || !prepared)
        return;

    auto settings = snapshotSettings();
    engine.update(settings);

    // Drain the on-screen keyboard queue (single consumer: this thread).
    {
        int tail = uiQueueTail.load(std::memory_order_relaxed);
        const int head = uiQueueHead.load(std::memory_order_acquire);
        while (tail != head)
        {
            const auto index = static_cast<size_t>(tail);
            const int noteNumber = uiQueueNotes[index];
            if (uiQueueKinds[index] == 1)
            {
                engine.noteOn(1, noteNumber, uiQueueVelocities[index]);
                lastNote.store(noteNumber, std::memory_order_relaxed);
            }
            else if (uiQueueKinds[index] == 2)
            {
                engine.noteOff(1, noteNumber);
            }
            tail = (tail + 1) % uiQueueSize;
        }
        uiQueueTail.store(tail, std::memory_order_release);
    }

    Sample* left = buffer.getWritePointer(0);
    Sample* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;

    int position = 0;
    for (const auto metadata : midiMessages)
    {
        const int next = juce::jlimit(position, buffer.getNumSamples(), metadata.samplePosition);
        engine.render(left, right, position, next);
        position = next;
        handleMidiMessage<Sample>(metadata.data, metadata.numBytes, engine);
    }
    engine.render(left, right, position, buffer.getNumSamples());

    activeVoices.store(engine.countActiveVoices(), std::memory_order_relaxed);

    Sample peakL = Sample(0);
    Sample peakR = Sample(0);
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        peakL = juce::jmax(peakL, std::abs(left[i]));
        if (right != nullptr)
            peakR = juce::jmax(peakR, std::abs(right[i]));
    }
    const auto publishPeak = [](std::atomic<float>& peak, float measured) noexcept
    {
        auto previous = peak.load(std::memory_order_relaxed);
        if (measured > previous)
            peak.compare_exchange_strong(previous, measured, std::memory_order_relaxed);
    };
    publishPeak(peakLeft, static_cast<float>(peakL));
    publishPeak(peakRight, static_cast<float>(peakR));
}

void CrystalLoFiProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    processAudio(buffer, midiMessages, *floatEngine);
}

void CrystalLoFiProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    processAudio(buffer, midiMessages, *doubleEngine);
}

bool CrystalLoFiProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* CrystalLoFiProcessor::createEditor()
{
    return new CrystalLoFiEditor(*this);
}

void CrystalLoFiProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void CrystalLoFiProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0 || sizeInBytes > 4 * 1024 * 1024)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("crystalLofiState"))
        parameters.replaceState(juce::ValueTree::fromXml(*xmlState));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CrystalLoFiProcessor();
}
