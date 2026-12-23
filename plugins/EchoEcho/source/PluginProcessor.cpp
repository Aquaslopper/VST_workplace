#include "PluginProcessor.h"
#include "EchoEchoEditor.h"

#include <cmath>
#include <type_traits>

namespace
{
constexpr float percentToUnit (float v) noexcept   { return v * 0.01f; }
} // §7  namespace

// §7 ==============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, juce::Identifier (JucePlugin_Name), createParameterLayout())
{
    bypassValue             = apvts.getRawParameterValue ("bypass");
    modeValue               = apvts.getRawParameterValue ("mode");
    trigValue               = apvts.getRawParameterValue ("trig");
    rollValue               = apvts.getRawParameterValue ("roll");
    timeValue               = apvts.getRawParameterValue ("time");
    offsetValue             = apvts.getRawParameterValue ("offset_time");
    keepPitchValue          = apvts.getRawParameterValue ("keep_pitch");
    syncValue               = apvts.getRawParameterValue ("sync");
    pingPongValue           = apvts.getRawParameterValue ("ping_pong");
    panValue                = apvts.getRawParameterValue ("pan");
    feedbackValue           = apvts.getRawParameterValue ("feedback");
    feedbackOffsetValue     = apvts.getRawParameterValue ("feedback_offset_r");
    diffusionValue          = apvts.getRawParameterValue ("diffusion");
    spreadValue             = apvts.getRawParameterValue ("spread");
    diffusionAmountValue    = apvts.getRawParameterValue ("diffusion_amount");
    driveValue              = apvts.getRawParameterValue ("drive");
    driveTypeValue          = apvts.getRawParameterValue ("drive_type");
    filterFreqValue         = apvts.getRawParameterValue ("filter_freq");
    filterResoValue         = apvts.getRawParameterValue ("filter_reso");
    envValue                = apvts.getRawParameterValue ("env");
    wobbleValue             = apvts.getRawParameterValue ("wobble");
    lfoRateValue            = apvts.getRawParameterValue ("lfo_rate");
    lfoAmountValue          = apvts.getRawParameterValue ("lfo_amount");
    dryWetValue             = apvts.getRawParameterValue ("dry_wet");
    duckingValue            = apvts.getRawParameterValue ("ducking");

    timeParameterForSync     = apvts.getParameter ("time");
    offsetParameterForSync   = apvts.getParameter ("offset_time");
}

juce::AudioProcessorValueTreeState::ParameterLayout PluginProcessor::createParameterLayout()
{
    using FloatParam = juce::AudioParameterFloat;
    using BoolParam  = juce::AudioParameterBool;
    using ChoiceParam = juce::AudioParameterChoice;
    using Attributes = juce::AudioParameterFloatAttributes;
    using Range = juce::NormalisableRange<float>;

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto syncParam = std::make_unique<BoolParam> (juce::ParameterID {"sync", 1}, "Sync", false);
    const auto* syncRaw = syncParam.get();

    auto percentAttributes = Attributes()
                                 .withStringFromValueFunction (
                                     [] (float v, int) -> juce::String { return juce::String (juce::roundToInt (v)) + "%"; });

    Range timeRange (1.0f, 1000.0f, 0.1f);
    timeRange.setSkewForCentre (100.0f);
    Range offsetRange (0.0f, 1000.0f, 0.1f);
    offsetRange.setSkewForCentre (100.0f);

    auto timeAttributes = Attributes()
                              .withStringFromValueFunction (
                                  [syncRaw, timeRange] (float v, int) -> juce::String
                                  {
                                      if (syncRaw != nullptr && syncRaw->get() >= 0.5f)
                                      {
                                          const int index = echo_echo::normalizedToDivision (timeRange.convertTo0to1 (v));
                                          return juce::String (echo_echo::kDivisionLabels[static_cast<std::size_t> (index)]);
                                      }
                                      return juce::String (v, 1) + " ms";
                                  });

    auto offsetAttributes = Attributes()
                                .withStringFromValueFunction (
                                    [syncRaw, offsetRange] (float v, int) -> juce::String
                                    {
                                        if (syncRaw != nullptr && syncRaw->get() >= 0.5f)
                                        {
                                            const int index = echo_echo::normalizedToDivision (offsetRange.convertTo0to1 (v));
                                            if (index == 0)
                                                return juce::String ("0 ms");
                                            return juce::String (echo_echo::kDivisionLabels[static_cast<std::size_t> (index)]);
                                        }
                                        return juce::String (v, 1) + " ms";
                                    });

    auto panAttributes = Attributes()
                             .withStringFromValueFunction (
                                 [] (float v, int) -> juce::String
                                 {
                                     if (v > -0.5f && v < 0.5f) return "C";
                                     if (v < 0.0f) return juce::String (juce::roundToInt (-v)) + "L";
                                     return juce::String (juce::roundToInt (v)) + "R";
                                 });

    auto resoAttributes = Attributes()
                              .withStringFromValueFunction (
                                  [] (float v, int) -> juce::String
                                  {
                                      const double norm = juce::jlimit (0.0, 1.0, static_cast<double> (v) / 100.0);
                                      const double q = 0.7071067811865476
                                          * std::pow (8.0 / 0.7071067811865476, norm);
                                      return "Q " + juce::String (q, 2);
                                  });

    auto freqAttributes = Attributes()
                              .withStringFromValueFunction (
                                  [] (float v, int) -> juce::String
                                  {
                                      if (v >= 1000.0f)
                                          return juce::String (v / 1000.0f, 2) + " kHz";
                                      return juce::String (juce::roundToInt (v)) + " Hz";
                                  });

    auto rateAttributes = Attributes()
                              .withStringFromValueFunction (
                                  [] (float v, int) -> juce::String
                                  {
                                      if (v >= 10.0f)
                                          return juce::String (v, 1) + " Hz";
                                      return juce::String (v, 2) + " Hz";
                                  });

    Range percentRange (0.0f, 100.0f, 1.0f);
    Range driveRange (0.0f, 100.0f, 1.0f);
    Range feedbackRange (0.0f, 200.0f, 1.0f);
    Range bipolarRange (-100.0f, 100.0f, 1.0f);
    Range freqRange (100.0f, 12000.0f, 1.0f);
    freqRange.setSkewForCentre (1000.0f);
    Range rateRange (0.02f, 20.0f, 0.01f);
    rateRange.setSkewForCentre (1.0f);

    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID {"bypass", 1}, "Bypass", false));
    layout.add (std::make_unique<ChoiceParam> (juce::ParameterID {"mode", 1}, "Mode",
                                               juce::StringArray {"Normal", "Triggered", "Roll"}, 0));
    layout.add (std::make_unique<BoolParam> (juce::ParameterID {"trig", 1}, "Trig", false));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"roll", 1}, "Roll", percentRange, 0.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"time", 1}, "Time", timeRange, 250.0f,
                                              timeAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"offset_time", 1}, "Offset Time", offsetRange, 0.0f,
                                              offsetAttributes));
    layout.add (std::make_unique<BoolParam> (juce::ParameterID {"keep_pitch", 1}, "Keep Pitch", true));
    layout.add (std::move (syncParam));
    layout.add (std::make_unique<BoolParam> (juce::ParameterID {"ping_pong", 1}, "Ping-Pong", false));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"pan", 1}, "Pan", bipolarRange, 0.0f,
                                              panAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"feedback", 1}, "Feedback", feedbackRange, 50.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"feedback_offset_r", 1}, "Feedback Offset R",
                                              bipolarRange, 0.0f, percentAttributes));
    layout.add (std::make_unique<BoolParam> (juce::ParameterID {"diffusion", 1}, "Diffusion", false));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"spread", 1}, "Spread", percentRange, 50.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"diffusion_amount", 1}, "Diffusion Amount",
                                              percentRange, 50.0f, percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"drive", 1}, "Drive", driveRange, 0.0f,
                                              percentAttributes));
    layout.add (std::make_unique<ChoiceParam> (juce::ParameterID {"drive_type", 1}, "Type",
                                               juce::StringArray {"LIM", "OVDR", "DIST", "TUBE"}, 0));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"filter_freq", 1}, "Freq", freqRange, 2000.0f,
                                              freqAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"filter_reso", 1}, "Reso", percentRange, 0.0f,
                                              resoAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"env", 1}, "Env", bipolarRange, 0.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"wobble", 1}, "Wobble", percentRange, 0.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"lfo_rate", 1}, "LFO Rate", rateRange, 1.0f,
                                              rateAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"lfo_amount", 1}, "LFO Amount", percentRange, 0.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"dry_wet", 1}, "Dry/Wet", percentRange, 50.0f,
                                              percentAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"ducking", 1}, "Ducking", percentRange, 0.0f,
                                              percentAttributes));

    return layout;
}

// §7 ==============================================================================
void PluginProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    cachedBpm.store (120.0f, std::memory_order_relaxed);
    const auto params = readParams (120.0);
    engineFloat.prepare (sampleRate, samplesPerBlock, params);
    engineDouble.prepare (sampleRate, samplesPerBlock, params);

    bypassMix.reset (sampleRate, 0.02);
    bypassMix.setCurrentAndTargetValue (bypassValue->load (std::memory_order_relaxed) >= 0.5f ? 1.0f : 0.0f);

    const int scratchSize = juce::jmax (1, samplesPerBlock);
    bypassScratchFloat.setSize (3, scratchSize, false, true, true);
    bypassScratchDouble.setSize (3, scratchSize, false, true, true);
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    const auto params = readParams (static_cast<double> (cachedBpm.load (std::memory_order_relaxed)));
    engineFloat.reset (params);
    engineDouble.reset (params);
    bypassMix.setCurrentAndTargetValue (bypassMix.getTargetValue());
}

bool PluginProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in  = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();
    if (in.isDisabled() || out.isDisabled())
        return false;
    return (in == juce::AudioChannelSet::mono()  || in == juce::AudioChannelSet::stereo())
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

double PluginProcessor::currentBpm (double fallback) const noexcept
{
    if (auto* playHead = getPlayHead())
        if (const auto position = playHead->getPosition())
            if (const auto hostBpm = position->getBpm())
                if (*hostBpm >= echo_echo::kMinimumSyncBpm && *hostBpm <= 400.0)
                    return *hostBpm;
    return fallback;
}

echo_echo::Params PluginProcessor::readParams (double bpm) const noexcept
{
    echo_echo::Params params;
    params.mode   = static_cast<int> (std::lround (modeValue->load (std::memory_order_relaxed)));
    params.trig   = trigValue->load (std::memory_order_relaxed) >= 0.5f;
    params.roll   = percentToUnit (rollValue->load (std::memory_order_relaxed));

    double timeMs   = static_cast<double> (timeValue->load (std::memory_order_relaxed));
    double offsetMs = static_cast<double> (offsetValue->load (std::memory_order_relaxed));
    if (syncValue->load (std::memory_order_relaxed) >= 0.5f)
    {
        if (timeParameterForSync != nullptr)
        {
            const float norm = timeParameterForSync->convertTo0to1 (static_cast<float> (timeMs));
            timeMs = echo_echo::divisionSeconds (echo_echo::normalizedToDivision (norm), bpm) * 1000.0;
        }
        if (offsetParameterForSync != nullptr)
        {
            const float norm = offsetParameterForSync->convertTo0to1 (static_cast<float> (offsetMs));
            const int index = echo_echo::normalizedToDivision (norm);
            offsetMs = index == 0 ? 0.0 : echo_echo::divisionSeconds (index, bpm) * 1000.0;
        }
    }
    params.timeMs   = timeMs;
    params.offsetMs = offsetMs;

    params.keepPitch         = keepPitchValue->load (std::memory_order_relaxed) >= 0.5f;
    params.pingPong          = pingPongValue->load (std::memory_order_relaxed) >= 0.5f;
    params.pan               = percentToUnit (panValue->load (std::memory_order_relaxed));
    params.feedback          = percentToUnit (feedbackValue->load (std::memory_order_relaxed));
    params.feedbackOffsetR   = percentToUnit (feedbackOffsetValue->load (std::memory_order_relaxed));
    params.diffusionOn       = diffusionValue->load (std::memory_order_relaxed) >= 0.5f;
    params.diffusionSpread   = percentToUnit (spreadValue->load (std::memory_order_relaxed));
    params.diffusionAmount   = percentToUnit (diffusionAmountValue->load (std::memory_order_relaxed));
    params.drive             = percentToUnit (driveValue->load (std::memory_order_relaxed));
    params.driveType         = static_cast<int> (std::lround (driveTypeValue->load (std::memory_order_relaxed)));
    params.filterFreqHz      = filterFreqValue->load (std::memory_order_relaxed);
    params.filterReso        = percentToUnit (filterResoValue->load (std::memory_order_relaxed));
    params.env               = percentToUnit (envValue->load (std::memory_order_relaxed));
    params.wobble            = percentToUnit (wobbleValue->load (std::memory_order_relaxed));
    params.lfoRateHz         = lfoRateValue->load (std::memory_order_relaxed);
    params.lfoAmount         = percentToUnit (lfoAmountValue->load (std::memory_order_relaxed));
    params.dryWet            = percentToUnit (dryWetValue->load (std::memory_order_relaxed));
    params.ducking           = percentToUnit (duckingValue->load (std::memory_order_relaxed));
    return params;
}

// §7 ==============================================================================
void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal (buffer, false);
}

void PluginProcessor::processBlock (juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal (buffer, false);
}

// §7  The host's own bypass switch. JUCE's default passes the input on without the safety guard.
void PluginProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal (buffer, true);
}

void PluginProcessor::processBlockBypassed (juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal (buffer, true);
}

template <typename Sample>
void PluginProcessor::processInternal (juce::AudioBuffer<Sample>& buffer, bool hostBypass)
{
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, numSamples);

    if (! (getBus (false, 0)->isEnabled() && getBus (true, 0)->isEnabled()))
    {
        buffer.clear();
        return;
    }

    const auto mainInput  = getBusBuffer (buffer, true, 0);
    auto mainOutput = getBusBuffer (buffer, false, 0);

    // §7  ---- panel input meter: accumulate the block peak for the editor ----
    float peak = 0.0f;
    for (int ch = 0; ch < mainInput.getNumChannels(); ++ch)
    {
        const auto* in = mainInput.getReadPointer (ch);
        for (int i = 0; i < numSamples; ++i)
        {
            const double magnitude = std::abs (static_cast<double> (echo_echo::finiteOr (in[i], Sample (0))));
            if (magnitude > static_cast<double> (peak))
                peak = static_cast<float> (std::min (magnitude, 4.0)); // §7  limits the meter display only, not the audio
        }
    }
    {
        const float previous = inputPeakAccum.load (std::memory_order_relaxed);
        if (peak > previous)
            inputPeakAccum.store (peak, std::memory_order_relaxed);
    }

    // §7  ---- resolve tempo and assemble the engine parameters ----
    const double fallbackBpm = static_cast<double> (cachedBpm.load (std::memory_order_relaxed));
    const double bpm = currentBpm (fallbackBpm);
    cachedBpm.store (static_cast<float> (bpm), std::memory_order_relaxed);

    const auto params = readParams (bpm);

    auto& engine = [this]() -> echo_echo::Engine<Sample>&
    {
        if constexpr (std::is_same_v<Sample, double>)
            return engineDouble;
        else
            return engineFloat;
    }();
    if (stateRestored.exchange (false, std::memory_order_relaxed))
        engine.clearTail (params);

    // §7  ---- run the echo engine with a click-free bypass crossfade ----------
    const bool bypassed = hostBypass || bypassValue->load (std::memory_order_relaxed) >= 0.5f;
    if (! bypassed && bypassMix.getCurrentValue() >= 1.0f)
        engine.reset (params); // §7  it stood still during the bypass, so its old echoes must not come back
    bypassMix.setTargetValue (bypassed ? 1.0f : 0.0f);
    const bool blendBypass = bypassMix.isSmoothing();

    if (mainInput.getNumChannels() > 0 && mainOutput.getNumChannels() > 0)
    {
        if (bypassed && ! blendBypass)
        {
            for (int ch = 0; ch < mainOutput.getNumChannels(); ++ch)
            {
                const auto* in = mainInput.getReadPointer (
                    juce::jmin (ch, mainInput.getNumChannels() - 1));
                auto* out = mainOutput.getWritePointer (ch);
                for (int i = 0; i < numSamples; ++i)
                    out[i] = in[i];
            }
        }
        else
        {
            juce::AudioBuffer<Sample>& scratch = [&]() -> juce::AudioBuffer<Sample>&
            {
                if constexpr (std::is_same_v<Sample, double>)
                    return bypassScratchDouble;
                else
                    return bypassScratchFloat;
            }();
            const int chunkSize = (blendBypass || mainOutput.getNumChannels() == 1)
                ? juce::jmax (1, scratch.getNumSamples()) : numSamples;

            for (int offset = 0; offset < numSamples; offset += chunkSize)
            {
                const int count = juce::jmin (chunkSize, numSamples - offset);
                if (blendBypass)
                {
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        const int sourceChannel = juce::jmin (ch, mainInput.getNumChannels() - 1);
                        const auto* source = mainInput.getReadPointer (sourceChannel, offset);
                        auto* dry = scratch.getWritePointer (ch);
                        for (int i = 0; i < count; ++i)
                            dry[i] = source[i];
                    }
                }

                const auto* inL = mainInput.getReadPointer (0, offset);
                const auto* inR = mainInput.getNumChannels() > 1
                    ? mainInput.getReadPointer (1, offset) : inL;
                auto* outL = mainOutput.getWritePointer (0, offset);
                auto* outR = mainOutput.getNumChannels() > 1
                    ? mainOutput.getWritePointer (1, offset) : scratch.getWritePointer (2);
                engine.process (params, inL, inR, outL, outR, count);

                if (mainOutput.getNumChannels() == 1)
                {
                    const auto* dry = blendBypass ? scratch.getReadPointer (0) : nullptr;
                    const auto* wetR = scratch.getReadPointer (2);
                    for (int i = 0; i < count; ++i)
                    {
                        const Sample wet = Sample (0.5) * (outL[i] + wetR[i]);
                        const Sample mix = static_cast<Sample> (bypassMix.getNextValue());
                        outL[i] = blendBypass ? mix * dry[i] + (Sample (1) - mix) * wet : wet;
                    }
                }
                else if (blendBypass)
                {
                    const auto* dryL = scratch.getReadPointer (0);
                    const auto* dryR = scratch.getReadPointer (1);
                    auto* wetL = mainOutput.getWritePointer (0, offset);
                    auto* wetR = mainOutput.getWritePointer (1, offset);
                    for (int i = 0; i < count; ++i)
                    {
                        const Sample mix = static_cast<Sample> (bypassMix.getNextValue());
                        wetL[i] = mix * dryL[i] + (Sample (1) - mix) * wetL[i];
                        wetR[i] = mix * dryR[i] + (Sample (1) - mix) * wetR[i];
                    }
                }
            }
        }
    }

    // §7  Safety limiter required by AGENTS.md section 7: a hard clamp at +/-2 (+6 dB), the last step on every channel.
    // §7  It protects ears and speakers from a math bug and does not touch anything below +6 dB.
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        auto* out = buffer.getWritePointer (ch);
        for (int i = 0; i < numSamples; ++i)
            out[i] = std::clamp (echo_echo::finiteOr (out[i], Sample (0)), Sample (-2), Sample (2));
    }
}

// §7 ==============================================================================
juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new EchoEchoEditor (*this);
}

// §7 ==============================================================================
void PluginProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void PluginProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 8)
        return;

    auto xml = getXmlFromBinary (data, sizeInBytes);

    // §7  The root tag "Echo Echo" is frozen for project compatibility, but its space makes the
    // §7  saved XML unparseable for JUCE, so rename it in memory before reading (8-byte JUCE header).
    const auto* text = static_cast<const char*> (data) + 8;
    if (xml == nullptr && juce::CharPointer_UTF8::isValidString (text, sizeInBytes - 8))
        xml = juce::parseXML (juce::String::fromUTF8 (text, sizeInBytes - 8)
                                  .replace ("<" JucePlugin_Name, "<EchoEcho")
                                  .replace ("</" JucePlugin_Name, "</EchoEcho"));

    if (xml == nullptr || ! (xml->hasTagName (apvts.state.getType()) || xml->hasTagName ("EchoEcho")))
        return;

    juce::ValueTree restored (apvts.state.getType());
    restored.copyPropertiesAndChildrenFrom (juce::ValueTree::fromXml (*xml), nullptr);

    // §7  Older builds saved "nan" for some parameters: drop those values so the defaults load.
    for (auto parameter : restored)
        if (! echo_echo::isFiniteValue (static_cast<double> (parameter.getProperty ("value"))))
            parameter.removeProperty ("value", nullptr);

    apvts.replaceState (restored);
    stateRestored.store (true, std::memory_order_relaxed);
}

// §7 ==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
