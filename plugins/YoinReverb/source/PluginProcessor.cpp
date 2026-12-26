#include "PluginProcessor.h"
#include <juce_dsp/juce_dsp.h>

#include <cmath>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kChunk = 512;

// Full-scale-relative ceiling of the in-loop soft clipper (-6 dBFS); see DESIGN.md.
constexpr double kLoopCeiling = 0.5;
// Asymmetry depth of the loop clipper at Harmonics = 100 %; see DESIGN.md.
constexpr double kAsymmetryDepth = 0.3;
// Schroeder all-pass coefficient; see DESIGN.md.
constexpr double kAllpassGain = 0.5;
// Modulation depth at 100 %, in milliseconds of delay-read wander.
constexpr double kModDepthMaxMs = 2.0;
constexpr double kInvSqrt2 = 0.70710678118654752440;

constexpr std::array<double, PluginProcessor::kLines> kBasePrimeMs {
    23.1, 25.7, 28.9, 31.3, 34.7, 37.2, 41.1, 43.9,
    47.3, 51.6, 55.2, 58.8, 63.4, 67.1, 71.7, 75.9 };

constexpr std::array<double, PluginProcessor::kAllpassStages> kAllpassDelayMs { 4.7, 6.1, 8.3, 10.9 };

struct CardProfile
{
    double earlyWash;      // multiplier on Wash
    double earlyEdgePct;   // offset added to Edge, in percent points
    double tailDelay;      // multiplier on FDN line lengths
    double tailCross;      // matrix choice: 0 = eight 2x2 Hadamard pairs, 1 = full 16-point Hadamard
    double tailHf;         // multiplier on the High damping cut
    double tailMod;        // multiplier on modulation depth
    double tailHarmPct;    // offset added to Harmonics, in percent points
};

// Per-card macro-topology values; see DESIGN.md (card table).
constexpr std::array<CardProfile, PluginProcessor::kCardCount> kCards { {
    { 0.5,  20.0, 0.85, 0.0, 0.5, 0.5,  0.0 },  // Matsu
    { 0.7,  10.0, 0.92, 0.0, 0.8, 0.8,  0.0 },  // Ume
    { 1.3, -10.0, 1.05, 1.0, 1.0, 1.2,  0.0 },  // Sakura
    { 1.2,  -5.0, 1.20, 1.0, 1.1, 1.5,  0.0 },  // Fuji
    { 1.0,   0.0, 1.10, 1.0, 0.9, 1.0, 20.0 },  // Ayame
    { 1.0, -15.0, 1.00, 1.0, 1.2, 0.8, 60.0 },  // Botan
    { 1.1,  -5.0, 0.95, 1.0, 1.2, 1.3,  0.0 },  // Hagi
    { 0.8, -10.0, 1.30, 1.0, 0.7, 0.6, 90.0 },  // Susuki
    { 0.9,   0.0, 1.00, 0.0, 1.0, 1.0, 30.0 },  // Kiku
    { 0.6,  15.0, 0.90, 0.0, 1.1, 0.9,  0.0 },  // Momiji
    { 1.6, -10.0, 1.10, 1.0, 1.6, 2.0,  0.0 },  // Yanagi
    { 0.9,   0.0, 1.00, 0.0, 0.9, 1.0, 10.0 },  // Kiri
} };

const char* const kCardNames[PluginProcessor::kCardCount] {
    "Matsu", "Ume", "Sakura", "Fuji", "Ayame", "Botan",
    "Hagi", "Susuki", "Kiku", "Momiji", "Yanagi", "Kiri" };

// One-pole TPT section (zero-delay feedback). Stable for any G in (0, 1).
inline double onePoleGain(double cutoffHz, double rate)
{
    const double clampedHz = std::min(cutoffHz, 0.45 * rate);
    const double g = std::tan(kPi * clampedHz / rate);
    return g / (1.0 + g);
}

inline double onePoleLowpass(double& state, double input, double gain)
{
    const double v = (input - state) * gain;
    const double lowpass = v + state;
    state = lowpass + v;
    if (!(state >= -100.0 && state <= 100.0))
        state = 0.0;
    return lowpass;
}

inline float sanitiseInput(float x)
{
    return (x >= -2.0f && x <= 2.0f) ? x : (x > 0.0f ? 2.0f : (x < 0.0f ? -2.0f : 0.0f));
}

inline double sanitiseState(double x)
{
    return (x >= -100.0 && x <= 100.0) ? x : 0.0;
}

bool isPrime(int n)
{
    if (n < 2)
        return false;
    for (int d = 2; d * d <= n; ++d)
        if (n % d == 0)
            return false;
    return true;
}

// Asymmetric soft clip: slope 1 at zero and never above the input magnitude.
inline double loopClip(double x, double harmonics)
{
    const double positiveCeiling = kLoopCeiling;
    const double negativeCeiling = kLoopCeiling * (1.0 - kAsymmetryDepth * harmonics);
    return x > 0.0 ? positiveCeiling * std::tanh(x / positiveCeiling)
                   : negativeCeiling * std::tanh(x / negativeCeiling);
}

// Unnormalised 16-point Walsh-Hadamard transform; multiply by 0.25 for an orthonormal matrix.
void hadamard16(std::array<double, PluginProcessor::kLines>& values)
{
    for (int half = 1; half < PluginProcessor::kLines; half <<= 1)
        for (int start = 0; start < PluginProcessor::kLines; start += 2 * half)
            for (int j = start; j < start + half; ++j)
            {
                const double a = values[(size_t) j];
                const double b = values[(size_t) (j + half)];
                values[(size_t) j] = a + b;
                values[(size_t) (j + half)] = a - b;
            }
}

inline double rightSign(int line)
{
    return (line & 1) ? -1.0 : 1.0;
}
} // namespace

//==============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto percent = [](const juce::String& id, const juce::String& name, float def)
    {
        return std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { id, 1 }, name,
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), def,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) { return juce::String(v, 0) + " %"; }));
    };

    auto addFloat = [this](std::unique_ptr<juce::RangedAudioParameter> p, ParamIndex index)
    {
        params[(size_t) index] = p.get();
        addParameter(p.release());
    };

    {
        juce::NormalisableRange<float> range(0.0f, 200.0f, 0.1f);
        range.setSkewForCentre(20.0f);
        addFloat(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { "predelay", 1 }, "Pre-Delay", range, 20.0f,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " ms"; })),
            Predelay);
    }
    addFloat(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { "early_level", 1 }, "Early Level",
        juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -12.0f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " dB"; })),
        EarlyLevel);
    addFloat(percent("edge", "Edge", 50.0f), Edge);
    addFloat(percent("wash", "Wash", 50.0f), Wash);
    {
        juce::NormalisableRange<float> range(0.2f, 10.0f, 0.01f);
        range.setSkewForCentre(2.0f);
        addFloat(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { "decay", 1 }, "Decay", range, 2.0f,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " s"; })),
            Decay);
    }
    addFloat(percent("size", "Size", 50.0f), Size);
    addFloat(percent("damp_high", "Damp High", 50.0f), DampHigh);
    addFloat(percent("damp_mid", "Damp Mid", 50.0f), DampMid);
    addFloat(percent("damp_low", "Damp Low", 50.0f), DampLow);
    addFloat(percent("harmonics", "Harmonics", 25.0f), Harmonics);
    addFloat(percent("mod_depth", "Depth", 25.0f), ModDepth);
    {
        juce::NormalisableRange<float> range(0.05f, 2.0f, 0.01f);
        range.setSkewForCentre(0.3f);
        addFloat(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { "mod_rate", 1 }, "Rate", range, 0.3f,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) { return juce::String(v, 2) + " Hz"; })),
            ModRate);
    }
    addFloat(percent("dry", "Dry", 100.0f), Dry);
    addFloat(percent("wet", "Wet", 30.0f), Wet);
    addFloat(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { "early_card", 1 }, "Early Card", getCardNames(), 0), EarlyCard);
    addFloat(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { "tail_card", 1 }, "Tail Card", getCardNames(), 0), TailCard);
}

PluginProcessor::~PluginProcessor() = default;

const juce::StringArray& PluginProcessor::getCardNames()
{
    static const juce::StringArray names = [] {
        juce::StringArray result;
        for (const char* name : kCardNames)
            result.add(name);
        return result;
    }();
    return names;
}

juce::RangedAudioParameter& PluginProcessor::getParam(ParamIndex index) const
{
    return *params[(size_t) index];
}

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const { return false; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }
double PluginProcessor::getTailLengthSeconds() const { return 10.0; }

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

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }
bool PluginProcessor::hasEditor() const { return true; }

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

//==============================================================================
void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRate = newSampleRate;
    capacitySamples = (int) std::ceil(0.25 * sampleRate) + 8;
    const int allpassCapacity = (int) std::ceil(0.05 * sampleRate) + 8;

    juce::dsp::ProcessSpec stereoSpec { sampleRate, (juce::uint32) kChunk, 2 };
    juce::dsp::ProcessSpec monoSpec { sampleRate, (juce::uint32) kChunk, 1 };
    juce::dsp::ProcessSpec lineSpec { sampleRate, (juce::uint32) kChunk, (juce::uint32) kLines };

    preDelay.prepare(stereoSpec);
    preDelay.setMaximumDelayInSamples(capacitySamples);
    preDelay.reset();

    earlyLine.prepare(stereoSpec);
    earlyLine.setMaximumDelayInSamples(capacitySamples);
    earlyLine.reset();

    for (auto& stage : allpassLines)
    {
        stage.prepare(stereoSpec);
        stage.setMaximumDelayInSamples(allpassCapacity);
        stage.reset();
    }

    for (auto& line : fdnLines)
    {
        line.prepare(monoSpec);
        line.setMaximumDelayInSamples(capacitySamples);
        line.reset();
    }

    midFilter.prepare(lineSpec);
    midFilter.setType(juce::dsp::StateVariableTPTFilterType::bandpass);
    midFilter.setCutoffFrequency(1000.0f);
    midFilter.setResonance(0.71f);
    midFilter.reset(0.0f);
    midBandReciprocalQ = 1.0 / 0.71;

    gDcBlock = onePoleGain(15.0, sampleRate);
    gBandLimit = onePoleGain(12000.0, sampleRate);
    gLowCut = onePoleGain(250.0, sampleRate);
    gHighCut = onePoleGain(4000.0, sampleRate);

    // Distinct primes keep the nominal line lengths mutually coprime at any sample rate.
    int previous = 0;
    for (int line = 0; line < kLines; ++line)
    {
        int candidate = (int) std::lround(kBasePrimeMs[(size_t) line] * 0.001 * sampleRate);
        while (!isPrime(candidate) || candidate <= previous)
            ++candidate;
        primeSamples[(size_t) line] = candidate;
        previous = candidate;
    }

    // Early taps: uneven spacing, decaying amplitude, alternating sign, decorrelated L/R.
    double magnitudeLeft = 0.0, magnitudeRight = 0.0;
    for (int tap = 0; tap < kTaps; ++tap)
    {
        const double left = 2.0 + 2.9 * tap * (1.0 + 0.04 * tap);
        earlyTapMsL[(size_t) tap] = left;
        earlyTapMsR[(size_t) tap] = left + 0.12 + 0.02 * (tap % 3);
        earlyTapGainL[(size_t) tap] = std::pow(0.85, tap) * ((tap % 2) == 0 ? 1.0 : -1.0);
        earlyTapGainR[(size_t) tap] = std::pow(0.85, tap) * ((tap % 2) == 0 ? -1.0 : 1.0);
        magnitudeLeft += std::fabs(earlyTapGainL[(size_t) tap]);
        magnitudeRight += std::fabs(earlyTapGainR[(size_t) tap]);
    }
    // Sum of |gain| = 1: the early cluster can never exceed the peak of its input.
    for (int tap = 0; tap < kTaps; ++tap)
    {
        earlyTapGainL[(size_t) tap] /= magnitudeLeft;
        earlyTapGainR[(size_t) tap] /= magnitudeRight;
    }
    for (int stage = 0; stage < kAllpassStages; ++stage)
        allpassMs[(size_t) stage] = kAllpassDelayMs[(size_t) stage];

    dcState.fill(0.0);
    bandState.fill(0.0);
    lowState.fill(0.0);
    highState.fill(0.0);
    edgeState.fill(0.0);
    lfoPhaseA.fill(0.0);
    lfoPhaseB.fill(0.0);
    for (int line = 0; line < kLines; ++line)
    {
        lfoPhaseA[(size_t) line] = 0.37 * line;
        lfoPhaseB[(size_t) line] = 1.13 * line;
    }
    lineGain.fill(0.0);
    lastEdge = -1.0;
    lastDecay = -1.0;
    lastScale = -1.0;

    // Ramp times in seconds; see DESIGN.md (smoothing record).
    for (int index = 0; index < NumSmooth; ++index)
    {
        double seconds = 0.05;
        if (index == SDecay)
            seconds = 0.1;
        if (index == SPredelay)
            seconds = 0.1;
        if (index == SCardWash || index == SCardEdge || index == SCardDelay || index == SCardCross
            || index == SCardHf || index == SCardMod || index == SCardHarm)
            seconds = 0.3;
        smoothers[(size_t) index].reset(sampleRate, seconds);
    }
    updateBlockTargets();
    for (int index = 0; index < NumSmooth; ++index)
        smoothers[(size_t) index].setCurrentAndTargetValue(smoothers[(size_t) index].getTargetValue());
}

void PluginProcessor::releaseResources()
{
}

//==============================================================================
void PluginProcessor::updateBlockTargets()
{
    const auto rangeValue = [this](ParamIndex index) {
        return (double) static_cast<juce::AudioParameterFloat*>(params[(size_t) index])->get();
    };
    const auto choiceIndex = [this](ParamIndex index) {
        return (int) static_cast<juce::AudioParameterChoice*>(params[(size_t) index])->getIndex();
    };

    smoothers[SPredelay].setTargetValue(rangeValue(Predelay));
    smoothers[SEarlyGain].setTargetValue(juce::Decibels::decibelsToGain(rangeValue(EarlyLevel)));
    smoothers[SEdge].setTargetValue(rangeValue(Edge) * 0.01);
    smoothers[SWash].setTargetValue(rangeValue(Wash) * 0.01);
    smoothers[SDecay].setTargetValue(rangeValue(Decay));
    smoothers[SSize].setTargetValue(rangeValue(Size) * 0.01);
    smoothers[SDampHigh].setTargetValue(rangeValue(DampHigh) * 0.01);
    smoothers[SDampMid].setTargetValue(rangeValue(DampMid) * 0.01);
    smoothers[SDampLow].setTargetValue(rangeValue(DampLow) * 0.01);
    smoothers[SHarmonics].setTargetValue(rangeValue(Harmonics) * 0.01);
    smoothers[SModDepth].setTargetValue(rangeValue(ModDepth) * 0.01);
    smoothers[SModRate].setTargetValue(rangeValue(ModRate));
    smoothers[SDry].setTargetValue(rangeValue(Dry) * 0.01);
    smoothers[SWet].setTargetValue(rangeValue(Wet) * 0.01);

    const CardProfile& early = kCards[(size_t) choiceIndex(EarlyCard)];
    const CardProfile& tail = kCards[(size_t) choiceIndex(TailCard)];
    smoothers[SCardWash].setTargetValue(early.earlyWash);
    smoothers[SCardEdge].setTargetValue(early.earlyEdgePct * 0.01);
    smoothers[SCardDelay].setTargetValue(tail.tailDelay);
    smoothers[SCardCross].setTargetValue(tail.tailCross);
    smoothers[SCardHf].setTargetValue(tail.tailHf);
    smoothers[SCardMod].setTargetValue(tail.tailMod);
    smoothers[SCardHarm].setTargetValue(tail.tailHarmPct * 0.01);
}

void PluginProcessor::refreshCoefficients(double edgeNorm, double decaySeconds, double scale)
{
    if (edgeNorm != lastEdge)
    {
        lastEdge = edgeNorm;
        // Edge 0 = hard (almost no shadowing), 1 = soft (shadowed to 2.5 kHz).
        const double cutoffHz = 18000.0 * std::pow(2500.0 / 18000.0, edgeNorm);
        gEdge = onePoleGain(cutoffHz, sampleRate);
    }

    if (decaySeconds != lastDecay || scale != lastScale)
    {
        lastDecay = decaySeconds;
        lastScale = scale;
        // Per-line loop gain: -60 dB after decaySeconds, always <= 1 (the loop cannot gain energy).
        for (int line = 0; line < kLines; ++line)
        {
            const double seconds = primeSamples[(size_t) line] * scale / sampleRate;
            lineGain[(size_t) line] = std::pow(10.0, -3.0 * seconds / decaySeconds);
        }
    }
}

void PluginProcessor::processCore(float* left, float* right, int numSamples)
{
    const double maxRead = (double) capacitySamples - 4.0;

    for (int sample = 0; sample < numSamples; ++sample)
    {
        const double predelayMs = smoothers[SPredelay].getNextValue();
        const double earlyGain = smoothers[SEarlyGain].getNextValue();
        const double edgeNorm = juce::jlimit(0.0, 1.0, smoothers[SEdge].getNextValue() + smoothers[SCardEdge].getNextValue());
        const double wash = juce::jlimit(0.0, 1.0, smoothers[SWash].getNextValue() * smoothers[SCardWash].getNextValue());
        const double decay = smoothers[SDecay].getNextValue();
        const double scale = (0.5 + smoothers[SSize].getNextValue()) * smoothers[SCardDelay].getNextValue();
        const double cutLow = 0.5 * smoothers[SDampLow].getNextValue();
        const double cutMid = 0.5 * smoothers[SDampMid].getNextValue();
        const double cutHigh = juce::jlimit(0.0, 1.0, 0.5 * smoothers[SDampHigh].getNextValue() * smoothers[SCardHf].getNextValue());
        const double harmonics = juce::jlimit(0.0, 1.0, smoothers[SHarmonics].getNextValue() + smoothers[SCardHarm].getNextValue());
        const double modDepthMs = juce::jlimit(0.0, 2.0 * kModDepthMaxMs,
            kModDepthMaxMs * smoothers[SModDepth].getNextValue() * smoothers[SCardMod].getNextValue());
        const double modRate = smoothers[SModRate].getNextValue();
        const double dryGain = smoothers[SDry].getNextValue();
        const double wetGain = smoothers[SWet].getNextValue();
        const double crossfeed = juce::jlimit(0.0, 1.0, smoothers[SCardCross].getNextValue());

        refreshCoefficients(edgeNorm, decay, scale);

        const float dryL = sanitiseInput(left[sample]);
        const float dryR = sanitiseInput(right[sample]);

        // Pre-delay: only the wet path waits; the dry path keeps the transient.
        const double predelaySamples = juce::jmax(2.0, predelayMs * 0.001 * sampleRate);
        preDelay.pushSample(0, dryL);
        preDelay.pushSample(1, dryR);
        const double preL = preDelay.popSample(0, (float) predelaySamples);
        const double preR = preDelay.popSample(1, (float) predelaySamples);

        // Early reflections: 24 taps on one line; only the last read advances the pointer.
        earlyLine.pushSample(0, (float) preL);
        earlyLine.pushSample(1, (float) preR);
        double erL = 0.0, erR = 0.0;
        for (int tap = 0; tap < kTaps; ++tap)
        {
            const bool last = (tap == kTaps - 1);
            erL += earlyTapGainL[(size_t) tap]
                 * earlyLine.popSample(0, (float) juce::jmax(2.0, earlyTapMsL[(size_t) tap] * 0.001 * sampleRate), last);
            erR += earlyTapGainR[(size_t) tap]
                 * earlyLine.popSample(1, (float) juce::jmax(2.0, earlyTapMsR[(size_t) tap] * 0.001 * sampleRate), last);
        }
        erL = onePoleLowpass(edgeState[0], erL, gEdge) * earlyGain;
        erR = onePoleLowpass(edgeState[1], erR, gEdge) * earlyGain;

        // Diffuser: convex mix of the input and a 4-stage Schroeder all-pass chain (norm <= 1).
        double allL = preL, allR = preR;
        for (int stage = 0; stage < kAllpassStages; ++stage)
        {
            const double delaySamples = juce::jmax(2.0, allpassMs[(size_t) stage] * 0.001 * sampleRate);
            const double wdL = allpassLines[(size_t) stage].popSample(0, (float) delaySamples);
            const double vL = sanitiseState(allL + kAllpassGain * wdL);
            allpassLines[(size_t) stage].pushSample(0, (float) vL);
            allL = -kAllpassGain * vL + wdL;

            const double wdR = allpassLines[(size_t) stage].popSample(1, (float) delaySamples);
            const double vR = sanitiseState(allR + kAllpassGain * wdR);
            allpassLines[(size_t) stage].pushSample(1, (float) vR);
            allR = -kAllpassGain * vR + wdR;
        }
        const double diffL = (1.0 - wash) * preL + wash * allL;
        const double diffR = (1.0 - wash) * preR + wash * allR;

        // Read the 16 FDN lines with wandering (asynchronous) read pointers.
        std::array<double, kLines> delayed {};
        std::array<double, kLines> paired {};
        for (int line = 0; line < kLines; ++line)
        {
            const size_t index = (size_t) line;
            const double rateA = modRate * (0.7 + 0.03 * line) * 2.0 * kPi / sampleRate;
            const double rateB = modRate * (0.31 + 0.017 * line) * 2.0 * kPi / sampleRate;
            lfoPhaseA[index] += rateA;
            lfoPhaseB[index] += rateB;
            if (lfoPhaseA[index] > 2.0 * kPi) lfoPhaseA[index] -= 2.0 * kPi;
            if (lfoPhaseB[index] > 2.0 * kPi) lfoPhaseB[index] -= 2.0 * kPi;
            const double wander = modDepthMs * (std::sin(lfoPhaseA[index]) + 0.5 * std::sin(lfoPhaseB[index])) / 1.5;
            const double readSamples = juce::jlimit(2.0, maxRead, primeSamples[index] * scale + wander * 0.001 * sampleRate);
            delayed[index] = fdnLines[index].popSample(0, (float) readSamples);
        }

        // In-loop order: DC blocker, band-limit, three cut-only damping bands, feedback product, soft clip.
        std::array<double, kLines> product {};
        for (int line = 0; line < kLines; ++line)
        {
            const size_t index = (size_t) line;
            double signal = delayed[index] - onePoleLowpass(dcState[index], delayed[index], gDcBlock);
            signal = onePoleLowpass(bandState[index], signal, gBandLimit);

            const double lowPart = onePoleLowpass(lowState[index], signal, gLowCut);
            signal -= cutLow * lowPart;

            const double midPart = midBandReciprocalQ * (double) midFilter.processSample(line, (float) signal);
            signal -= cutMid * midPart;

            const double highPart = signal - onePoleLowpass(highState[index], signal, gHighCut);
            signal -= cutHigh * highPart;

            product[index] = loopClip(lineGain[index] * signal, harmonics);
        }

        // Cross-feed: each steady-state matrix is orthogonal (energy-preserving). A card change
        // crossfades between the paired and full matrices; the convex blend stays non-expansive.
        std::array<double, kLines> full = product;
        hadamard16(full);
        for (int line = 0; line < kLines / 2; ++line)
        {
            const size_t low = (size_t) line, high = (size_t) (line + kLines / 2);
            const double a = product[low], b = product[high];
            paired[low] = (a + b) * kInvSqrt2;
            paired[high] = (a - b) * kInvSqrt2;
        }

        for (int line = 0; line < kLines; ++line)
        {
            const size_t index = (size_t) line;
            const double mixed = crossfeed * 0.25 * full[index] + (1.0 - crossfeed) * paired[index];
            const double input = 0.25 * (diffL + rightSign(line) * diffR);
            fdnLines[index].pushSample(0, (float) sanitiseState(input + mixed));
        }

        double fdnL = 0.0, fdnR = 0.0;
        for (int line = 0; line < kLines; ++line)
        {
            fdnL += 0.25 * delayed[(size_t) line];
            fdnR += 0.25 * rightSign(line) * delayed[(size_t) line];
        }

        const double wetL = erL + fdnL;
        const double wetR = erR + fdnR;
        left[sample] = sanitiseInput((float) (dryGain * dryL + wetGain * wetL));
        right[sample] = sanitiseInput((float) (dryGain * dryR + wetGain * wetR));
    }
}

//==============================================================================
void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ignoreUnused(midi);
    juce::ScopedNoDenormals noDenormals;

    if (!getBus(false, 0)->isEnabled() || !getBus(true, 0)->isEnabled() || buffer.getNumChannels() < 2)
    {
        buffer.clear();
        return;
    }

    updateBlockTargets();
    const int numSamples = buffer.getNumSamples();
    float* left = buffer.getWritePointer(0);
    float* right = buffer.getWritePointer(1);
    for (int start = 0; start < numSamples; start += kChunk)
        processCore(left + start, right + start, juce::jmin(kChunk, numSamples - start));
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midi)
{
    juce::ignoreUnused(midi);
    juce::ScopedNoDenormals noDenormals;

    if (!getBus(false, 0)->isEnabled() || !getBus(true, 0)->isEnabled() || buffer.getNumChannels() < 2)
    {
        buffer.clear();
        return;
    }

    updateBlockTargets();
    const int numSamples = buffer.getNumSamples();
    double* left = buffer.getWritePointer(0);
    double* right = buffer.getWritePointer(1);
    for (int start = 0; start < numSamples; start += kChunk)
    {
        const int count = juce::jmin(kChunk, numSamples - start);
        for (int i = 0; i < count; ++i)
        {
            scratchL[(size_t) i] = (float) left[start + i];
            scratchR[(size_t) i] = (float) right[start + i];
        }
        processCore(scratchL.data(), scratchR.data(), count);
        for (int i = 0; i < count; ++i)
        {
            left[start + i] = (double) scratchL[(size_t) i];
            right[start + i] = (double) scratchR[(size_t) i];
        }
    }
}

//==============================================================================
void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement state("YoinReverbState");
    for (int index = 0; index < NumParams; ++index)
        state.setAttribute(params[(size_t) index]->getParameterID(),
                           (double) params[(size_t) index]->getValue());
    copyXmlToBinary(state, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml == nullptr || !xml->hasTagName("YoinReverbState"))
        return;

    for (int index = 0; index < NumParams; ++index)
    {
        auto* param = params[(size_t) index];
        const juce::String id = param->getParameterID();
        if (!xml->hasAttribute(id))
            continue;
        const double normalised = xml->getDoubleAttribute(id);
        if (!(normalised >= 0.0 && normalised <= 1.0))
            continue;
        param->setValueNotifyingHost((float) normalised);
    }
}
