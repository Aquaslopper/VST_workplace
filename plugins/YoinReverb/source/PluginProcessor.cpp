#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <cmath>
#include <algorithm>

const juce::StringArray PluginProcessor::cardNames = {
    "January · Matsu (Pine)",
    "February · Ume (Plum)",
    "March · Sakura (Cherry)",
    "April · Fuji (Wisteria)",
    "May · Ayame (Iris)",
    "June · Botan (Peony)",
    "July · Hagi (Bush Clover)",
    "August · Susuki (Pampas Grass)",
    "September · Kiku (Chrysanthemum)",
    "October · Momiji (Maple)",
    "November · Yanagi (Willow)",
    "December · Kiri (Paulownia)"
};

// 24-tap irregular multi-delay lattice with subtle ITD and acoustic level shading
const std::array<PluginProcessor::EarlyTap, PluginProcessor::numTaps> PluginProcessor::earlyLattice = {{
    {  3.7f, 0.72f, 0.21f },
    {  7.2f, 0.28f, 0.65f },
    { 11.5f, 0.58f, 0.14f },
    { 14.8f, 0.18f, 0.54f },
    { 18.3f, 0.49f, 0.38f },
    { 22.1f, 0.35f, 0.45f },
    { 25.9f, 0.41f, 0.22f },
    { 29.4f, 0.19f, 0.38f },
    { 33.2f, 0.35f, 0.31f },
    { 37.1f, 0.25f, 0.32f },
    { 41.5f, 0.29f, 0.18f },
    { 45.8f, 0.17f, 0.27f },
    { 50.2f, 0.25f, 0.20f },
    { 54.6f, 0.14f, 0.23f },
    { 59.1f, 0.21f, 0.19f },
    { 63.7f, 0.19f, 0.15f },
    { 68.4f, 0.12f, 0.18f },
    { 73.2f, 0.16f, 0.14f },
    { 78.1f, 0.15f, 0.11f },
    { 83.0f, 0.10f, 0.14f },
    { 88.2f, 0.13f, 0.09f },
    { 93.5f, 0.08f, 0.12f },
    { 98.9f, 0.11f, 0.08f },
    { 104.3f, 0.07f, 0.10f }
}};

// 12 Seasonal Hanafuda Card macro-topologies
const std::array<PluginProcessor::CardProfile, 12> PluginProcessor::cardProfiles = {{
    // 0: January · Matsu (Pine & Crane): tight, crystalline, lifted damping, crisp temple eaves
    { 0.85f, -0.10f, 0.70f, 1.30f, 0.90f, 0.80f, 1.25f },
    // 1: February · Ume (Plum): delicate, soft reflections, gentle high rolloff
    { 0.90f,  0.00f, 0.85f, 1.15f, 0.95f, 0.90f, 1.10f },
    // 2: March · Sakura (Cherry): blooming diffusion, lush mid-frequencies, floating decay
    { 1.05f,  0.15f, 1.10f, 1.00f, 1.10f, 1.05f, 0.95f },
    // 3: April · Fuji (Wisteria): cascading tail, extended diffusion wash, gentle shimmer
    { 1.10f,  0.25f, 1.15f, 0.95f, 1.15f, 1.10f, 0.90f },
    // 4: May · Ayame (Iris): rich low-mids, serene reflections, balanced absorbency
    { 1.00f,  0.05f, 0.95f, 1.00f, 1.00f, 1.00f, 1.00f },
    // 5: June · Botan (Peony): sumptuous body, rich resonance contour
    { 1.05f,  0.10f, 1.05f, 0.90f, 1.10f, 1.20f, 0.95f },
    // 6: July · Hagi (Bush Clover): intricate early lattice, fast transient breakup
    { 0.95f,  0.05f, 1.10f, 1.05f, 0.95f, 1.00f, 1.15f },
    // 7: August · Susuki (Pampas Grass & Moon): vast infinite late tail, moonlit saturation bloom
    { 1.30f,  0.20f, 1.20f, 0.85f, 1.35f, 1.40f, 0.80f },
    // 8: September · Kiku (Chrysanthemum): golden sheen, architectural high reflections
    { 1.00f, -0.05f, 0.80f, 1.20f, 1.00f, 0.90f, 1.10f },
    // 9: October · Momiji (Maple): tight dry early reflections, autumn courtyard, warm mid damping
    { 0.90f, -0.10f, 0.75f, 0.90f, 0.85f, 1.10f, 1.20f },
    // 10: November · Yanagi (Willow in Rain): weeping pitch drift, wide diffusers, dark twilight damping
    { 1.20f,  0.30f, 1.50f, 0.70f, 1.25f, 1.25f, 0.85f },
    // 11: December · Kiri (Paulownia): noble density, dense Hadamard cross-feeding, deep velvety absorption
    { 1.15f,  0.15f, 0.90f, 0.80f, 1.15f, 1.30f, 0.90f }
}};

// 16 mutually prime delay lengths at 44.1 kHz
static constexpr int kBasePrimeLengths[16] = {
    887,  997,  1087, 1181, 1297, 1409, 1523, 1627,
    1753, 1877, 1999, 2131, 2273, 2411, 2557, 2699
};

// 16 irrational LFO rate multipliers for asynchronous wandering modulation
static constexpr double kLfoRateMultipliers[16] = {
    1.000, 1.123, 0.871, 1.254, 0.743, 1.382, 0.917, 1.189,
    0.812, 1.311, 0.967, 1.218, 0.789, 1.432, 0.845, 1.056
};

// 4 nested Schroeder allpass diffuser lengths
static constexpr int kDiffuserLengths[4] = { 149, 223, 331, 467 };

// Orthogonal 16x16 Fast Walsh-Hadamard Transform with 0.25 unitary scaling
static inline void fwht16(float* a) noexcept
{
    for (int step = 1; step < 16; step <<= 1)
    {
        for (int i = 0; i < 16; i += (step << 1))
        {
            for (int j = 0; j < step; ++j)
            {
                const float u = a[i + j];
                const float v = a[i + j + step];
                a[i + j] = u + v;
                a[i + j + step] = u - v;
            }
        }
    }
    for (int i = 0; i < 16; ++i)
        a[i] *= 0.25f;
}

// Cubic Hermite fractional-delay interpolation
static inline float readCubic(const float* buffer, int mask, float delay) noexcept
{
    const int intDelay = static_cast<int>(delay);
    const float frac = delay - static_cast<float>(intDelay);

    const float y0 = buffer[(intDelay - 1) & mask];
    const float y1 = buffer[intDelay & mask];
    const float y2 = buffer[(intDelay + 1) & mask];
    const float y3 = buffer[(intDelay + 2) & mask];

    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);

    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    // Registration Notch parameters
    addParameter(preDelayParam = new juce::AudioParameterFloat(
        juce::ParameterID("pre_delay", 1), "Pre-Delay",
        juce::NormalisableRange<float>(0.0f, 250.0f, 0.1f, 0.4f), 20.0f,
        juce::AudioParameterFloatAttributes().withLabel("ms")));

    addParameter(earlyLevelParam = new juce::AudioParameterFloat(
        juce::ParameterID("early_level", 1), "Early Level",
        juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f, 2.0f), -6.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    addParameter(earlySoftParam = new juce::AudioParameterFloat(
        juce::ParameterID("early_soft", 1), "Edge Softness",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // Bokashi in Code parameters
    addParameter(washParam = new juce::AudioParameterFloat(
        juce::ParameterID("wash", 1), "Wash",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    addParameter(decayParam = new juce::AudioParameterFloat(
        juce::ParameterID("decay", 1), "Decay",
        juce::NormalisableRange<float>(0.2f, 20.0f, 0.01f, 0.35f), 2.5f,
        juce::AudioParameterFloatAttributes().withLabel("s")));

    addParameter(sizeParam = new juce::AudioParameterFloat(
        juce::ParameterID("size", 1), "Size",
        juce::NormalisableRange<float>(20.0f, 100.0f, 0.1f), 70.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    // Absorbency of Paper parameters
    addParameter(dampHighParam = new juce::AudioParameterFloat(
        juce::ParameterID("damp_high", 1), "High Damping",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    addParameter(dampMidParam = new juce::AudioParameterFloat(
        juce::ParameterID("damp_mid", 1), "Mid Contour",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    addParameter(dampLowParam = new juce::AudioParameterFloat(
        juce::ParameterID("damp_low", 1), "Low Damping",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    addParameter(harmonicsParam = new juce::AudioParameterFloat(
        juce::ParameterID("harmonics", 1), "Harmonics",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 15.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    addParameter(modDepthParam = new juce::AudioParameterFloat(
        juce::ParameterID("mod_depth", 1), "Mod Depth",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 25.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    addParameter(modRateParam = new juce::AudioParameterFloat(
        juce::ParameterID("mod_rate", 1), "Mod Rate",
        juce::NormalisableRange<float>(0.05f, 5.0f, 0.01f, 0.4f), 0.40f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    addParameter(dryLevelParam = new juce::AudioParameterFloat(
        juce::ParameterID("dry_level", 1), "Dry",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f, 2.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    addParameter(wetLevelParam = new juce::AudioParameterFloat(
        juce::ParameterID("wet_level", 1), "Wet",
        juce::NormalisableRange<float>(-60.0f, 6.0f, 0.1f, 2.0f), -3.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    addParameter(cardParam = new juce::AudioParameterChoice(
        juce::ParameterID("card", 1), "Card", cardNames, 0));

    // Pre-allocate buffers
    preDelayBufferL.assign(maxPreDelaySamples, 0.0f);
    preDelayBufferR.assign(maxPreDelaySamples, 0.0f);

    for (size_t i = 0; i < numFdn; ++i)
    {
        fdnChannels[i].buffer.assign(fdnBufferSize, 0.0f);
        fdnChannels[i].basePrimeSamples = kBasePrimeLengths[i];
        fdnChannels[i].lfoRateMult = kLfoRateMultipliers[i];
    }
}

PluginProcessor::~PluginProcessor() = default;

void PluginProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = sampleRate > 8000.0 ? sampleRate : 44100.0;

    preDelayBufferL.assign(maxPreDelaySamples, 0.0f);
    preDelayBufferR.assign(maxPreDelaySamples, 0.0f);
    preDelayWritePos = 0;

    earlyFilterStateL = 0.0f;
    earlyFilterStateR = 0.0f;

    const float srScale = static_cast<float>(currentSampleRate / 44100.0);

    for (size_t i = 0; i < numDiffusers; ++i)
    {
        const int len = std::max(8, juce::roundToInt(static_cast<float>(kDiffuserLengths[i]) * srScale));
        diffusersL[i].reset(len);
        diffusersR[i].reset(len);
    }

    for (size_t i = 0; i < numFdn; ++i)
    {
        fdnChannels[i].buffer.assign(fdnBufferSize, 0.0f);
        fdnChannels[i].writePos = 0;
        fdnChannels[i].dcX1 = 0.0f;
        fdnChannels[i].dcY1 = 0.0f;
        fdnChannels[i].lpState = 0.0f;
        fdnChannels[i].hpState = 0.0f;
        fdnChannels[i].midState = 0.0f;
        fdnChannels[i].lfoPhase = (double(i) / double(numFdn)) * 2.0 * juce::MathConstants<double>::pi;
    }

    const double smoothTime = 0.02; // 20 ms parameter smoothing
    smoothedPreDelay.reset(currentSampleRate, smoothTime);
    smoothedEarlyLevel.reset(currentSampleRate, smoothTime);
    smoothedEarlySoft.reset(currentSampleRate, smoothTime);
    smoothedWash.reset(currentSampleRate, smoothTime);
    smoothedDecay.reset(currentSampleRate, smoothTime);
    smoothedSize.reset(currentSampleRate, smoothTime);
    smoothedDampHigh.reset(currentSampleRate, smoothTime);
    smoothedDampMid.reset(currentSampleRate, smoothTime);
    smoothedDampLow.reset(currentSampleRate, smoothTime);
    smoothedHarmonics.reset(currentSampleRate, smoothTime);
    smoothedModDepth.reset(currentSampleRate, smoothTime);
    smoothedModRate.reset(currentSampleRate, smoothTime);
    smoothedDry.reset(currentSampleRate, smoothTime);
    smoothedWet.reset(currentSampleRate, smoothTime);

    smoothedPreDelay.setCurrentAndTargetValue(preDelayParam->get());
    smoothedEarlyLevel.setCurrentAndTargetValue(earlyLevelParam->get());
    smoothedEarlySoft.setCurrentAndTargetValue(earlySoftParam->get());
    smoothedWash.setCurrentAndTargetValue(washParam->get());
    smoothedDecay.setCurrentAndTargetValue(decayParam->get());
    smoothedSize.setCurrentAndTargetValue(sizeParam->get());
    smoothedDampHigh.setCurrentAndTargetValue(dampHighParam->get());
    smoothedDampMid.setCurrentAndTargetValue(dampMidParam->get());
    smoothedDampLow.setCurrentAndTargetValue(dampLowParam->get());
    smoothedHarmonics.setCurrentAndTargetValue(harmonicsParam->get());
    smoothedModDepth.setCurrentAndTargetValue(modDepthParam->get());
    smoothedModRate.setCurrentAndTargetValue(modRateParam->get());
    smoothedDry.setCurrentAndTargetValue(dryLevelParam->get());
    smoothedWet.setCurrentAndTargetValue(wetLevelParam->get());
}

void PluginProcessor::releaseResources()
{
    preDelayBufferL.assign(maxPreDelaySamples, 0.0f);
    preDelayBufferR.assign(maxPreDelaySamples, 0.0f);
    for (auto& ch : fdnChannels)
        ch.buffer.assign(fdnBufferSize, 0.0f);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& mainIn = layouts.getMainInputChannelSet();
    const auto& mainOut = layouts.getMainOutputChannelSet();

    if (mainOut != juce::AudioChannelSet::mono() && mainOut != juce::AudioChannelSet::stereo())
        return false;

    return mainIn == mainOut;
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

template <typename SampleType>
void PluginProcessor::processBlockInternal(juce::AudioBuffer<SampleType>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const int totalNumInputChannels = getTotalNumInputChannels();
    const int totalNumOutputChannels = getTotalNumOutputChannels();
    const int numSamples = buffer.getNumSamples();

    for (int i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (totalNumInputChannels == 0 || numSamples == 0)
        return;

    const bool isStereo = totalNumInputChannels > 1 && totalNumOutputChannels > 1;

    // Set parameter smoothing targets once per block
    smoothedPreDelay.setTargetValue(preDelayParam->get());
    smoothedEarlyLevel.setTargetValue(earlyLevelParam->get());
    smoothedEarlySoft.setTargetValue(earlySoftParam->get());
    smoothedWash.setTargetValue(washParam->get());
    smoothedDecay.setTargetValue(decayParam->get());
    smoothedSize.setTargetValue(sizeParam->get());
    smoothedDampHigh.setTargetValue(dampHighParam->get());
    smoothedDampMid.setTargetValue(dampMidParam->get());
    smoothedDampLow.setTargetValue(dampLowParam->get());
    smoothedHarmonics.setTargetValue(harmonicsParam->get());
    smoothedModDepth.setTargetValue(modDepthParam->get());
    smoothedModRate.setTargetValue(modRateParam->get());
    smoothedDry.setTargetValue(dryLevelParam->get());
    smoothedWet.setTargetValue(wetLevelParam->get());

    const int cardIdx = juce::jlimit(0, 11, cardParam->getIndex());
    const auto& card = cardProfiles[static_cast<size_t>(cardIdx)];

    const float srScale = static_cast<float>(currentSampleRate / 44100.0);
    const float twoPiOverSr = static_cast<float>(2.0 * juce::MathConstants<double>::pi / currentSampleRate);

    // Pre-delay buffer length
    const int preBufferMask = maxPreDelaySamples - 1;

    // In-loop DC blocker pole (15 Hz)
    const float dcR = 1.0f - (twoPiOverSr * 15.0f);

    auto* channelL = buffer.getWritePointer(0);
    auto* channelR = isStereo ? buffer.getWritePointer(1) : nullptr;

    float fdnInputs[numFdn];
    float fdnOutputs[numFdn];

    for (int s = 0; s < numSamples; ++s)
    {
        // Advance smoothed parameters
        const float curPreDelayMs = smoothedPreDelay.getNextValue();
        const float curEarlyDb = smoothedEarlyLevel.getNextValue();
        const float curEarlySoft = smoothedEarlySoft.getNextValue();
        const float curWash = smoothedWash.getNextValue();
        const float curDecaySec = smoothedDecay.getNextValue() * card.decayMult;
        const float curSize = (smoothedSize.getNextValue() * 0.01f) * card.sizeMult;
        const float curDampHigh = smoothedDampHigh.getNextValue() * card.dampHighMult;
        const float curDampMid = smoothedDampMid.getNextValue();
        const float curDampLow = smoothedDampLow.getNextValue();
        const float curHarmonics = smoothedHarmonics.getNextValue() * card.harmonicsMult;
        const float curModDepth = smoothedModDepth.getNextValue() * card.modMult;
        const float curModRate = smoothedModRate.getNextValue();
        const float curDryGain = juce::Decibels::decibelsToGain(smoothedDry.getNextValue(), -60.0f);
        const float curWetGain = juce::Decibels::decibelsToGain(smoothedWet.getNextValue(), -60.0f);

        const float inL = static_cast<float>(channelL[s]);
        const float inR = channelR ? static_cast<float>(channelR[s]) : inL;

        // 1. Pre-delay write
        preDelayBufferL[static_cast<size_t>(preDelayWritePos)] = inL;
        preDelayBufferR[static_cast<size_t>(preDelayWritePos)] = inR;

        // Pre-delay read (with pure ma negative space)
        const float preDelaySamples = juce::jlimit(0.0f, static_cast<float>(maxPreDelaySamples - 16),
                                                  curPreDelayMs * 0.001f * static_cast<float>(currentSampleRate));
        const int preReadPos = (preDelayWritePos - static_cast<int>(preDelaySamples) + maxPreDelaySamples) & preBufferMask;
        const float preDelayedL = preDelayBufferL[static_cast<size_t>(preReadPos)];
        const float preDelayedR = preDelayBufferR[static_cast<size_t>(preReadPos)];

        preDelayWritePos = (preDelayWritePos + 1) & preBufferMask;

        // 2. 24-Tap Early Reflections Lattice
        float earlyOutL = 0.0f;
        float earlyOutR = 0.0f;

        for (int tap = 0; tap < numTaps; ++tap)
        {
            const auto& t = earlyLattice[static_cast<size_t>(tap)];
            const float tapSamples = t.delayMs * 0.001f * static_cast<float>(currentSampleRate);
            const int tapReadPos = (preDelayWritePos - static_cast<int>(tapSamples) + maxPreDelaySamples) & preBufferMask;

            earlyOutL += preDelayBufferL[static_cast<size_t>(tapReadPos)] * t.gainL;
            earlyOutR += preDelayBufferR[static_cast<size_t>(tapReadPos)] * t.gainR;
        }

        // Early reflection edge filter (soft mulberry fibers vs sharp carved block)
        // early_soft: 0% = crisp (18 kHz cutoff), 100% = soft diffusion (1.2 kHz cutoff)
        const float earlyCutoffHz = juce::jmap(curEarlySoft * 0.01f, 18000.0f, 1200.0f);
        const float earlyAlpha = juce::jlimit(0.01f, 0.99f, twoPiOverSr * earlyCutoffHz);
        earlyFilterStateL += earlyAlpha * (earlyOutL - earlyFilterStateL);
        earlyFilterStateR += earlyAlpha * (earlyOutR - earlyFilterStateR);

        // Sanitize early filter state under /fp:fast
        if (!(earlyFilterStateL >= -100.0f && earlyFilterStateL <= 100.0f)) earlyFilterStateL = 0.0f;
        if (!(earlyFilterStateR >= -100.0f && earlyFilterStateR <= 100.0f)) earlyFilterStateR = 0.0f;

        const float earlyGain = juce::Decibels::decibelsToGain(curEarlyDb, -60.0f) * card.earlyMult;
        const float finalEarlyL = earlyFilterStateL * earlyGain;
        const float finalEarlyR = earlyFilterStateR * earlyGain;

        // 3. Bokashi Input Diffuser (4 nested Schroeder allpass filters)
        // wash dial: 0% = crisp wood-carved echoes, 100% = transients dissolve into fog
        const float diffuserCoeff = juce::jlimit(0.0f, 0.75f, (curWash * 0.01f + card.diffBias) * 0.70f);
        float diffL = preDelayedL;
        float diffR = preDelayedR;
        for (size_t d = 0; d < numDiffusers; ++d)
        {
            diffL = diffusersL[d].process(diffL, diffuserCoeff);
            diffR = diffusersR[d].process(diffR, diffuserCoeff);
        }

        // Inject diffused signal across 16 FDN channels with alternating polarity
        for (int i = 0; i < numFdn; ++i)
        {
            const float src = (i % 2 == 0) ? diffL : diffR;
            const float sign = ((i / 2) % 2 == 0) ? 1.0f : -1.0f;
            fdnInputs[i] = src * (sign * 0.25f);
        }

        // 4. 16-Channel FDN Processing Loop
        // Filter parameters
        const float lpCutoff = juce::jmap(juce::jlimit(0.0f, 1.0f, curDampHigh * 0.01f),
                                          juce::jmin(18000.0f, static_cast<float>(currentSampleRate * 0.42)),
                                          800.0f);
        const float lpAlpha = juce::jlimit(0.01f, 0.99f, twoPiOverSr * lpCutoff);

        const float hpCutoff = juce::jmap(juce::jlimit(0.0f, 1.0f, curDampLow * 0.01f), 20.0f, 600.0f);
        const float hpAlpha = juce::jlimit(0.01f, 0.99f, twoPiOverSr * hpCutoff);

        const float midGainFactor = juce::jmap(curDampMid * 0.01f, 0.85f, 1.15f);

        for (size_t i = 0; i < numFdn; ++i)
        {
            auto& ch = fdnChannels[i];

            // Modulation: asynchronous wandering LFO
            const double lfoFreq = static_cast<double>(curModRate) * ch.lfoRateMult;
            ch.lfoPhase += (2.0 * juce::MathConstants<double>::pi * lfoFreq) / currentSampleRate;
            if (ch.lfoPhase >= 2.0 * juce::MathConstants<double>::pi)
                ch.lfoPhase -= 2.0 * juce::MathConstants<double>::pi;

            const float lfoExcursion = (curModDepth * 0.01f) * 14.0f;
            const float lfoOffset = lfoExcursion * static_cast<float>(std::sin(ch.lfoPhase));

            // Scaled prime delay line length
            const float targetDelay = (static_cast<float>(ch.basePrimeSamples) * srScale * curSize) + lfoOffset;
            const float boundedDelay = juce::jlimit(16.0f, static_cast<float>(fdnBufferSize - 16), targetDelay);

            // Read from delay line with cubic fractional-delay interpolation (Rule 5)
            const float readPosFloat = static_cast<float>(ch.writePos) - boundedDelay;
            const float wrappedReadPos = readPosFloat < 0.0f ? (readPosFloat + static_cast<float>(fdnBufferSize)) : readPosFloat;
            float delayed = readCubic(ch.buffer.data(), fdnBufferMask, wrappedReadPos);

            // Sanitize read sample against NaN/Inf under /fp:fast
            if (!(delayed >= -10.0f && delayed <= 10.0f)) delayed = 0.0f;

            // Step 1: In-loop DC blocker (15 Hz) (Rule 1 & Rule 3)
            const float dcOut = delayed - ch.dcX1 + dcR * ch.dcY1;
            ch.dcX1 = delayed;
            ch.dcY1 = dcOut;
            if (!(ch.dcY1 >= -10.0f && ch.dcY1 <= 10.0f)) { ch.dcX1 = 0.0f; ch.dcY1 = 0.0f; }

            // Step 2: 3-Band In-Loop Damping Filters (Rule 1 & Rule 4)
            // Low-pass (high damping)
            ch.lpState += lpAlpha * (dcOut - ch.lpState);
            if (!(ch.lpState >= -10.0f && ch.lpState <= 10.0f)) ch.lpState = 0.0f;

            // High-pass (low damping)
            ch.hpState += hpAlpha * (ch.lpState - ch.hpState);
            if (!(ch.hpState >= -10.0f && ch.hpState <= 10.0f)) ch.hpState = 0.0f;
            const float hpOut = ch.lpState - ch.hpState;

            // Mid-body contour
            ch.midState += 0.05f * (hpOut - ch.midState);
            if (!(ch.midState >= -10.0f && ch.midState <= 10.0f)) ch.midState = 0.0f;
            const float filtered = hpOut + (midGainFactor - 1.0f) * ch.midState;

            // Step 3: Decay feedback gain calculation
            // T60 decay formula: gain = 10^(-3 * delay_sec / T60)
            const float delaySec = boundedDelay / static_cast<float>(currentSampleRate);
            const float loopFeedback = std::pow(10.0f, -3.0f * delaySec / std::max(0.1f, curDecaySec));
            const float feedbackGain = juce::jlimit(0.0f, 0.995f, loopFeedback);

            // Product to soft-clip (Rule 2: soft-clip product delayed * feedback)
            const float product = filtered * feedbackGain;

            // Step 4: Mineral Pigment Soft-Clipper with subtle even harmonics (Rule 2)
            const float h = (curHarmonics * 0.01f) * 0.20f;
            const float biased = product + h * (product * product);
            const float saturated = std::tanh(biased);

            fdnOutputs[i] = saturated;
        }

        // 5. Orthogonal 16x16 Hadamard Scattering Matrix (FWHT 16)
        fwht16(fdnOutputs);

        // 6. Write back to delay buffers (Sum with input, Rule 1 step 5)
        for (size_t i = 0; i < numFdn; ++i)
        {
            auto& ch = fdnChannels[i];
            const float nextVal = fdnInputs[i] + fdnOutputs[i];
            // Bounded state guard
            ch.buffer[static_cast<size_t>(ch.writePos)] = juce::jlimit(-2.0f, 2.0f, nextVal);
            ch.writePos = (ch.writePos + 1) & fdnBufferMask;
        }

        // 7. Stereo Wet Mix from 16 FDN lines (spatial decorrelation)
        float wetL = 0.0f;
        float wetR = 0.0f;

        // Even indices to Left, odd indices to Right with alternating decorrelation signs
        for (int i = 0; i < numFdn; ++i)
        {
            const float signL = ((i % 4 == 0 || i % 4 == 1) ? 1.0f : -1.0f) * 0.35f;
            const float signR = ((i % 4 == 1 || i % 4 == 2) ? 1.0f : -1.0f) * 0.35f;
            wetL += fdnOutputs[i] * signL;
            wetR += fdnOutputs[i] * signR;
        }

        // Combine Early Reflections and Late Tail
        const float totalWetL = (wetL + finalEarlyL) * curWetGain;
        const float totalWetR = (wetR + finalEarlyR) * curWetGain;

        const float outL = inL * curDryGain + totalWetL;
        const float outR = inR * curDryGain + totalWetR;

        // Final mandatory safety clamp at [-2.0, 2.0] (+6 dBFS) (AGENTS.md §7)
        channelL[s] = static_cast<SampleType>(juce::jlimit(-2.0f, 2.0f, outL));
        if (channelR)
            channelR[s] = static_cast<SampleType>(juce::jlimit(-2.0f, 2.0f, outR));
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& /*midiMessages*/)
{
    processBlockInternal(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& /*midiMessages*/)
{
    processBlockInternal(buffer);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

const juce::String PluginProcessor::getName() const
{
    return "YoinReverb";
}

bool PluginProcessor::acceptsMidi() const
{
    return false;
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
    return decayParam ? static_cast<double>(decayParam->get()) : 2.5;
}

int PluginProcessor::getNumPrograms()
{
    return 1;
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram(int /*index*/) {}

const juce::String PluginProcessor::getProgramName(int /*index*/)
{
    return "Default";
}

void PluginProcessor::changeProgramName(int /*index*/, const juce::String& /*newName*/) {}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("YoinReverbState");
    xml.setAttribute("version", 1);

    for (auto* param : getParameters())
    {
        if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml.setAttribute(p->paramID, static_cast<double>(p->getValue()));
    }

    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        if (xml->hasTagName("YoinReverbState"))
        {
            for (auto* param : getParameters())
            {
                if (auto* p = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
                {
                    if (xml->hasAttribute(p->paramID))
                    {
                        const float val = static_cast<float>(xml->getDoubleAttribute(p->paramID, p->getDefaultValue()));
                        p->setValueNotifyingHost(val);
                    }
                }
            }
        }
    }
}
