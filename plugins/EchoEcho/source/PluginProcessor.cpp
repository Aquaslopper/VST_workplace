#include "PluginProcessor.h"
#include "EchoEchoEditor.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace
{
constexpr float percentToUnit (float v) noexcept   { return v * 0.01f; }
} // namespace

//==============================================================================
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

    // Sync is created first so the Time / Offset strings can react to it, but
    // added at its panel position (the layout order is the host param order).
    auto syncParam = std::make_unique<BoolParam> (juce::ParameterID {"sync", 1}, "Sync", false);
    const auto* syncRaw = syncParam.get();

    auto timeAttributes = Attributes()
                              .withLabel ("ms")
                              .withStringFromValueFunction (
                                  [syncRaw] (float v, int) -> juce::String
                                  {
                                      if (syncRaw != nullptr && syncRaw->get() >= 0.5f)
                                      {
                                          const float norm = juce::jlimit (0.0f, 1.0f, (v - 1.0f) / 999.0f);
                                          const int index = echo_echo::normalizedToDivision (norm);
                                          return juce::String (echo_echo::kDivisionLabels[static_cast<std::size_t> (index)]);
                                      }
                                      return juce::String (v, 1) + " ms";
                                  });

    auto offsetAttributes = Attributes()
                                .withLabel ("ms")
                                .withStringFromValueFunction (
                                    [syncRaw] (float v, int) -> juce::String
                                    {
                                        if (syncRaw != nullptr && syncRaw->get() >= 0.5f)
                                        {
                                            const float norm = juce::jlimit (0.0f, 1.0f, v / 1000.0f);
                                            const int index = echo_echo::normalizedToDivision (norm);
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
                              .withLabel ("Q")
                              .withStringFromValueFunction (
                                  [] (float v, int) -> juce::String
                                  {
                                      const double norm = juce::jlimit (0.0, 1.0, static_cast<double> (v) / 100.0);
                                      const double q = 0.7071067811865476
                                          * std::pow (8.0 / 0.7071067811865476, norm);
                                      return "Q " + juce::String (q, 2);
                                  });

    auto freqAttributes = Attributes()
                              .withLabel ("Hz")
                              .withStringFromValueFunction (
                                  [] (float v, int) -> juce::String
                                  {
                                      if (v >= 1000.0f)
                                          return juce::String (v / 1000.0f, 2) + " kHz";
                                      return juce::String (juce::roundToInt (v)) + " Hz";
                                  });

    auto rateAttributes = Attributes()
                              .withLabel ("Hz")
                              .withStringFromValueFunction (
                                  [] (float v, int) -> juce::String
                                  {
                                      if (v >= 10.0f)
                                          return juce::String (v, 1) + " Hz";
                                      return juce::String (v, 2) + " Hz";
                                  });

    Range timeRange (1.0f, 1000.0f, 0.1f, 1.0f);
    Range offsetRange (0.0f, 1000.0f, 0.1f, 1.0f);
    Range percentRange (0.0f, 100.0f, 1.0f, 50.0f);
    Range driveRange (0.0f, 100.0f, 1.0f, 0.0f);
    Range feedbackRange (0.0f, 200.0f, 1.0f, 50.0f);
    Range bipolarRange (-100.0f, 100.0f, 1.0f, 0.0f);
    Range freqRange (100.0f, 12000.0f, 1.0f, 2000.0f);
    freqRange.setSkewForCentre (1000.0f);
    Range rateRange (0.02f, 20.0f, 0.01f, 1.0f);
    rateRange.setSkewForCentre (1.0f);

    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID {"bypass", 1}, "Bypass", false));
    layout.add (std::make_unique<ChoiceParam> (juce::ParameterID {"mode", 1}, "Mode",
                                               juce::StringArray {"Normal", "Triggered", "Roll"}, 0));
    layout.add (std::make_unique<BoolParam> (juce::ParameterID {"trig", 1}, "Trig", false));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"roll", 1}, "Roll", percentRange, 0.0f,
                                              Attributes().withLabel ("%")));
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
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"feedback_offset_r", 1}, "Feedback Offset R",
                                              bipolarRange, 0.0f, Attributes().withLabel ("%")));
    layout.add (std::make_unique<BoolParam> (juce::ParameterID {"diffusion", 1}, "Diffusion", false));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"spread", 1}, "Spread", percentRange, 50.0f,
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"diffusion_amount", 1}, "Diffusion Amount",
                                              percentRange, 50.0f, Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"drive", 1}, "Drive", driveRange, 0.0f,
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<ChoiceParam> (juce::ParameterID {"drive_type", 1}, "Type",
                                               juce::StringArray {"LIM", "OVDR", "DIST", "TUBE"}, 0));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"filter_freq", 1}, "Freq", freqRange, 2000.0f,
                                              freqAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"filter_reso", 1}, "Reso", percentRange, 0.0f,
                                              resoAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"env", 1}, "Env", bipolarRange, 0.0f,
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"wobble", 1}, "Wobble", percentRange, 0.0f,
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"lfo_rate", 1}, "LFO Rate", rateRange, 1.0f,
                                              rateAttributes));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"lfo_amount", 1}, "LFO Amount", percentRange, 0.0f,
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"dry_wet", 1}, "Dry/Wet", percentRange, 50.0f,
                                              Attributes().withLabel ("%")));
    layout.add (std::make_unique<FloatParam> (juce::ParameterID {"ducking", 1}, "Ducking", percentRange, 0.0f,
                                              Attributes().withLabel ("%")));

    return layout;
}

//==============================================================================
void PluginProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engineFloat.prepare (sampleRate, samplesPerBlock);
    engineDouble.prepare (sampleRate, samplesPerBlock);

    const double safeSampleRate = std::isfinite (sampleRate)
        ? std::clamp (sampleRate, 8000.0, 384000.0) : 44100.0;
    bypassSmoothingCoeff = static_cast<float> (1.0 - std::exp (-1.0 / (0.006 * safeSampleRate)));
    bypassMix = bypassValue != nullptr && bypassValue->load (std::memory_order_relaxed) >= 0.5f
        ? 1.0f : 0.0f;

    const int scratchSize = juce::jmax (1, samplesPerBlock);
    bypassScratchFloat.setSize (3, scratchSize, false, true, true);
    bypassScratchDouble.setSize (3, scratchSize, false, true, true);
    cachedBpm.store (120.0f, std::memory_order_relaxed);
}

void PluginProcessor::releaseResources()
{
    engineFloat.reset();
    engineDouble.reset();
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
                if (std::isfinite (static_cast<double> (*hostBpm))
                    && *hostBpm >= echo_echo::kMinimumSyncBpm && *hostBpm <= 400.0)
                    return static_cast<double> (*hostBpm);
    return fallback;
}

//==============================================================================
void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal (buffer);
}

void PluginProcessor::processBlock (juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    processInternal (buffer);
}

template <typename Sample>
void PluginProcessor::processInternal (juce::AudioBuffer<Sample>& buffer)
{
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    const auto mainInput  = getBusBuffer (buffer, true, 0);
    auto mainOutput = getBusBuffer (buffer, false, 0);

    // ---- panel input meter: accumulate the block peak for the editor ----
    float peak = 0.0f;
    for (int ch = 0; ch < mainInput.getNumChannels(); ++ch)
    {
        const auto* in = mainInput.getReadPointer (ch);
        for (int i = 0; i < numSamples; ++i)
        {
            double magnitude = std::abs (static_cast<double> (in[i]));
            if (! (magnitude >= 0.0 && magnitude <= 1.0e6))
                magnitude = 0.0; // NaN / Inf are ignored
            if (magnitude > static_cast<double> (peak))
                peak = static_cast<float> (std::min (magnitude, 4.0));
        }
    }
    {
        const float previous = inputPeakAccum.load (std::memory_order_relaxed);
        if (peak > previous)
            inputPeakAccum.store (peak, std::memory_order_relaxed);
    }

    // ---- resolve tempo and assemble the engine parameters ----
    const double fallbackBpm = static_cast<double> (cachedBpm.load (std::memory_order_relaxed));
    const double bpm = currentBpm (fallbackBpm);
    cachedBpm.store (static_cast<float> (bpm), std::memory_order_relaxed);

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

    // ---- run the echo engine with a click-free bypass crossfade ----------
    const float bypassTarget = bypassValue != nullptr
        && bypassValue->load (std::memory_order_relaxed) >= 0.5f ? 1.0f : 0.0f;
    const bool fullyBypassed = bypassTarget >= 1.0f && bypassMix >= 0.9999f;

    if (mainInput.getNumChannels() > 0 && mainOutput.getNumChannels() > 0)
    {
        if (fullyBypassed)
        {
            bypassMix = 1.0f;
            for (int ch = 0; ch < mainOutput.getNumChannels(); ++ch)
            {
                // §7: channel index clamped to the available input channels on the bypass copy path
                const auto* in = mainInput.getReadPointer (
                    juce::jmin (ch, mainInput.getNumChannels() - 1)); // §7: clamp channel index before bus read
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
            const bool blendBypass = bypassTarget > 0.0f || bypassMix > 0.0f;
            const int chunkSize = (blendBypass || mainOutput.getNumChannels() == 1)
                ? juce::jmax (1, scratch.getNumSamples()) : numSamples;

            const auto runEngine = [this, &params] (const Sample* inL, const Sample* inR,
                                                     Sample* outL, Sample* outR, int count)
            {
                if constexpr (std::is_same_v<Sample, double>)
                    engineDouble.process (params, inL, inR, outL, outR, count);
                else
                    engineFloat.process (params, inL, inR, outL, outR, count);
            };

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
                runEngine (inL, inR, outL, outR, count);

                if (mainOutput.getNumChannels() == 1)
                {
                    const auto* dry = blendBypass ? scratch.getReadPointer (0) : nullptr;
                    const auto* wetR = scratch.getReadPointer (2);
                    for (int i = 0; i < count; ++i)
                    {
                        if (blendBypass)
                            bypassMix += bypassSmoothingCoeff * (bypassTarget - bypassMix);
                        const Sample wet = Sample (0.5) * (outL[i] + wetR[i]);
                        outL[i] = blendBypass
                            ? static_cast<Sample> (bypassMix) * dry[i]
                                + (Sample (1) - static_cast<Sample> (bypassMix)) * wet
                            : wet;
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
                        bypassMix += bypassSmoothingCoeff * (bypassTarget - bypassMix);
                        const Sample mix = static_cast<Sample> (bypassMix);
                        wetL[i] = mix * dryL[i] + (Sample (1) - mix) * wetL[i];
                        wetR[i] = mix * dryR[i] + (Sample (1) - mix) * wetR[i];
                    }
                }
            }
        }
    }

    // §7: final hard safety clamp at +/-2.0 dBFS on every channel the bus
    // leaves the plugin with (covers bypass, engine and cleared channels).
    using SampleBits = std::conditional_t<std::is_same_v<Sample, float>, std::uint32_t, std::uint64_t>;
    constexpr SampleBits exponentMask = std::is_same_v<Sample, float>
        ? static_cast<SampleBits> (0x7f800000u)
        : static_cast<SampleBits> (0x7ff0000000000000ull);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        auto* out = buffer.getWritePointer (ch);
        for (int i = 0; i < numSamples; ++i)
        {
            // Bitwise exponent test remains valid in optimized /fp:fast builds.
            const auto bits = std::bit_cast<SampleBits> (out[i]);
            if ((bits & exponentMask) == exponentMask)
                out[i] = Sample (0); // §7: discard NaN/Inf before applying the final bound
            else
                out[i] = static_cast<Sample> (std::clamp (static_cast<double> (out[i]), -2.0, 2.0)); // §7: final output-safety bound
        }
    }
}

//==============================================================================
juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new EchoEchoEditor (*this);
}

//==============================================================================
void PluginProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void PluginProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
