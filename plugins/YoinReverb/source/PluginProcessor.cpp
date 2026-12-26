#include "PluginProcessor.h"
#include "YoinReverbEditor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace
{
constexpr double kTau = 6.283185307179586476925286766559;

double clamp01(double v) noexcept { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
double clamp2(double v) noexcept { return v < -2.0 ? -2.0 : (v > 2.0 ? 2.0 : v); }

// Range check, never isnan/isinf: under /fp:fast those are unreliable, and a
// NaN fails both comparisons so it (and any huge finite value) becomes 0
// after the ±2 clamp. Hostile-input sanitiser for every state entry point.
double sanitise(double v) noexcept
{
    return (v >= -100.0 && v <= 100.0) ? clamp2(v) : 0.0;
}

int wrapIndex(long long index, int capacity) noexcept
{
    long long r = index % capacity;
    if (r < 0)
        r += capacity;
    return static_cast<int>(r);
}

// Linear interpolation: weights in [0,1] summing to 1, so the readout can
// never exceed the stored neighbours (DSP_RULES §5).
double readLinear(const std::vector<float>& buf, double readPos) noexcept
{
    const int cap = static_cast<int>(buf.size());
    const double fl = std::floor(readPos);
    const double frac = readPos - fl;
    const long long base = static_cast<long long>(fl);
    const double a = buf[static_cast<size_t>(wrapIndex(base, cap))];
    const double b = buf[static_cast<size_t>(wrapIndex(base + 1, cap))];
    return a + (b - a) * frac;
}

// Cubic Lagrange readout clamped to the neighbour range: the interpolation
// itself never boosts amplitude above the stored samples (DSP_RULES §5).
double readCubic(const std::vector<float>& buf, double readPos) noexcept
{
    const int cap = static_cast<int>(buf.size());
    const double fl = std::floor(readPos);
    const double x = readPos - fl;
    const long long base = static_cast<long long>(fl);
    const double p0 = buf[static_cast<size_t>(wrapIndex(base - 1, cap))];
    const double p1 = buf[static_cast<size_t>(wrapIndex(base, cap))];
    const double p2 = buf[static_cast<size_t>(wrapIndex(base + 1, cap))];
    const double p3 = buf[static_cast<size_t>(wrapIndex(base + 2, cap))];
    const double l0 = x * (x - 1.0) * (x - 2.0) / -6.0;
    const double l1 = (x + 1.0) * (x - 1.0) * (x - 2.0) / 2.0;
    const double l2 = (x + 1.0) * x * (x - 2.0) / -2.0;
    const double l3 = (x + 1.0) * x * (x - 1.0) / 6.0;
    const double y = l0 * p0 + l1 * p1 + l2 * p2 + l3 * p3;
    const double lo = std::min(std::min(p0, p1), std::min(p2, p3));
    const double hi = std::max(std::max(p0, p1), std::max(p2, p3));
    return y < lo ? lo : (y > hi ? hi : y);
}

// Sylvester Hadamard sign for the 16×16 matrix: +1 when popcount(row&col)
// is even, −1 otherwise.
int hadamardSign(int row, int col) noexcept
{
    unsigned v = static_cast<unsigned>(row & col);
    int bits = 0;
    while (v != 0)
    {
        bits += static_cast<int>(v & 1u);
        v >>= 1;
    }
    return (bits % 2 == 0) ? 1 : -1;
}

juce::String formatValue(double value, const juce::String& unit)
{
    if (unit == "%")
        return juce::String(static_cast<int>(std::lround(value))) + " %";
    if (unit == "ms")
        return juce::String(value, 1) + " ms";
    return juce::String(value, 2) + " " + unit;
}

double parseValue(const juce::String& text) noexcept
{
    return text.getDoubleValue();
}

juce::AudioParameterFloat* makeFloatParam(juce::AudioProcessor& owner, const char* id, const char* name,
                                          double start, double end, double interval,
                                          double defaultValue, const char* unit, double skewCentre)
{
    juce::NormalisableRange<float> range(static_cast<float>(start), static_cast<float>(end), static_cast<float>(interval));
    if (skewCentre > start && skewCentre < end)
        range.setSkewForCentre(static_cast<float>(skewCentre));

    auto* param = new juce::AudioParameterFloat(
        juce::ParameterID{ id, 1 },
        name,
        range,
        static_cast<float>(defaultValue),
        juce::AudioParameterFloatAttributes()
            .withLabel(unit)
            .withStringFromValueFunction([unit](float v, int) { return formatValue(v, unit); })
            .withValueFromStringFunction([](const juce::String& text) { return static_cast<float>(parseValue(text)); }));
    owner.addParameter(param);
    return param;
}
} // namespace

const std::array<PluginProcessor::Card, PluginProcessor::kNumCards>& PluginProcessor::cardTable() noexcept
{
    // sizeScale, washΔ, earlyScale, edgeΔ, dampHΔ, dampMΔ, dampLΔ, modScale, decayScale, harmonicsΔ
    static const std::array<Card, kNumCards> cards {{
        { 0.85, -5.0, 1.10, -20.0, -20.0, -5.0, 0.0, 0.80, 0.90, 0.0 },   // Jan Matsu
        { 0.80, -10.0, 1.15, -25.0, -25.0, -10.0, 0.0, 0.70, 0.80, 0.0 }, // Feb Ume
        { 1.00, 5.0, 1.00, -5.0, -10.0, 0.0, 0.0, 1.00, 1.00, 5.0 },      // Mar Sakura
        { 1.05, 10.0, 0.95, 5.0, -5.0, 5.0, 5.0, 1.10, 1.05, 5.0 },       // Apr Fuji
        { 0.95, 0.0, 1.05, -10.0, -5.0, 0.0, 5.0, 0.90, 0.95, 0.0 },      // May Ayame
        { 1.15, 10.0, 0.90, 10.0, 5.0, 5.0, 10.0, 1.20, 1.10, 10.0 },     // Jun Botan
        { 1.10, 15.0, 0.85, 15.0, 10.0, 10.0, 5.0, 1.30, 1.05, 5.0 },     // Jul Hagi
        { 1.30, 20.0, 0.80, 20.0, 15.0, 10.0, 10.0, 1.40, 1.25, 15.0 },   // Aug Susuki
        { 1.00, 5.0, 1.00, 0.0, -10.0, -5.0, 0.0, 1.00, 1.00, 10.0 },     // Sep Kiku
        { 0.90, -5.0, 1.10, -10.0, 0.0, 5.0, 5.0, 0.90, 0.95, 5.0 },      // Oct Momiji
        { 1.10, 25.0, 0.90, 25.0, 25.0, 15.0, 10.0, 1.80, 1.15, 5.0 },    // Nov Yanagi
        { 1.20, 10.0, 0.95, 5.0, 5.0, 15.0, 15.0, 1.10, 1.20, 10.0 },     // Dec Kiri
    }};
    return cards;
}

const char* PluginProcessor::cardName(int index) noexcept
{
    static const char* const names[kNumCards] = {
        "Jan Matsu", "Feb Ume", "Mar Sakura", "Apr Fuji", "May Ayame", "Jun Botan",
        "Jul Hagi", "Aug Susuki", "Sep Kiku", "Oct Momiji", "Nov Yanagi", "Dec Kiri"
    };
    const int i = juce::jlimit(0, kNumCards - 1, index);
    return names[static_cast<size_t>(i)];
}

PluginProcessor::Card PluginProcessor::cardTarget(int indexA, int indexB, double morph) const noexcept
{
    const auto& table = cardTable();
    const Card& a = table[static_cast<size_t>(juce::jlimit(0, kNumCards - 1, indexA))];
    const Card& b = table[static_cast<size_t>(juce::jlimit(0, kNumCards - 1, indexB))];
    const double m = clamp01(morph);
    if (m <= 0.0)
        return a; // exact Card A neutral (parameter-rules §2.1)
    if (m >= 1.0)
        return b; // exact Card B neutral
    const auto blend = [m](double x, double y) { return x + (y - x) * m; };
    return Card { blend(a.sizeScale, b.sizeScale), blend(a.washDelta, b.washDelta),
                  blend(a.earlyScale, b.earlyScale), blend(a.edgeDelta, b.edgeDelta),
                  blend(a.dampHighDelta, b.dampHighDelta), blend(a.dampMidDelta, b.dampMidDelta),
                  blend(a.dampLowDelta, b.dampLowDelta), blend(a.modScale, b.modScale),
                  blend(a.decayScale, b.decayScale), blend(a.harmonicsDelta, b.harmonicsDelta) };
}

void PluginProcessor::setSmoothedCard(const Card& card) noexcept
{
    cardSm = card;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    preDelayParam = makeFloatParam(*this, "pre_delay", "Pre-Delay", 0.0, 200.0, 0.1, 10.0, "ms", 25.0);
    earlyLevelParam = makeFloatParam(*this, "early_level", "Early Level", 0.0, 100.0, 0.0, 40.0, "%", 0.0);
    edgeParam = makeFloatParam(*this, "edge", "Edge", 0.0, 100.0, 0.0, 30.0, "%", 0.0);
    washParam = makeFloatParam(*this, "wash", "Wash", 0.0, 100.0, 0.0, 55.0, "%", 0.0);
    decayParam = makeFloatParam(*this, "decay", "Decay", 0.2, 8.0, 0.01, 2.8, "s", 2.0);
    sizeParam = makeFloatParam(*this, "size", "Size", 50.0, 150.0, 0.0, 100.0, "%", 0.0);
    dampHighParam = makeFloatParam(*this, "damp_high", "Damping High", 0.0, 100.0, 0.0, 45.0, "%", 0.0);
    dampMidParam = makeFloatParam(*this, "damp_mid", "Damping Mid", 0.0, 100.0, 0.0, 25.0, "%", 0.0);
    dampLowParam = makeFloatParam(*this, "damp_low", "Damping Low", 0.0, 100.0, 0.0, 15.0, "%", 0.0);
    harmonicsParam = makeFloatParam(*this, "harmonics", "Harmonics", 0.0, 100.0, 0.0, 0.0, "%", 0.0);
    modDepthParam = makeFloatParam(*this, "mod_depth", "Depth", 0.0, 100.0, 0.0, 35.0, "%", 0.0);
    modRateParam = makeFloatParam(*this, "mod_rate", "Rate", 0.05, 2.5, 0.01, 0.35, "Hz", 0.4);
    dryParam = makeFloatParam(*this, "dry", "Dry", 0.0, 100.0, 0.0, 100.0, "%", 0.0);
    wetParam = makeFloatParam(*this, "wet", "Wet", 0.0, 100.0, 0.0, 80.0, "%", 0.0);

    juce::StringArray cardChoices;
    for (int i = 0; i < kNumCards; ++i)
        cardChoices.add(cardName(i));

    cardAParam = new juce::AudioParameterChoice(juce::ParameterID{ "card_a", 1 }, "Card A", cardChoices, 0,
                                                 juce::AudioParameterChoiceAttributes().withLabel("Card A"));
    addParameter(cardAParam);
    cardBParam = new juce::AudioParameterChoice(juce::ParameterID{ "card_b", 1 }, "Card B", cardChoices, 10,
                                                 juce::AudioParameterChoiceAttributes().withLabel("Card B"));
    addParameter(cardBParam);
    morphParam = makeFloatParam(*this, "card_morph", "Morph", 0.0, 100.0, 0.0, 0.0, "%", 0.0);
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const { return false; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }

double PluginProcessor::getTailLengthSeconds() const
{
    const double rt = (decayParam != nullptr) ? static_cast<double>(*decayParam) : 2.8;
    return juce::jlimit(0.2, 12.0, rt * 1.25);
}

int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }

const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return "Default"; // Steinberg's VST3 validator requires a named default program
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
    return true;
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const { return true; }

bool PluginProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

juce::AudioProcessorParameter* PluginProcessor::findParameter(const char* id) noexcept
{
    for (auto* p : getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;
    }
    return nullptr;
}

void PluginProcessor::resetState() noexcept
{
    for (auto& buf : { &preBufL, &preBufR, &earlyBuf })
        std::fill(buf->begin(), buf->end(), 0.0f);
    for (auto& line : fdnBuf)
        std::fill(line.begin(), line.end(), 0.0f);
    for (auto& ch : diffuserXBuf)
        for (auto& stage : ch)
            std::fill(stage.begin(), stage.end(), 0.0f);
    for (auto& ch : diffuserYBuf)
        for (auto& stage : ch)
            std::fill(stage.begin(), stage.end(), 0.0f);

    preWrite = 0;
    earlyWrite = 0;
    fdnWrite = 0;
    for (auto& ch : diffuserWrite)
        ch.fill(0);
    dcInPrev.fill(0.0);
    dcOutPrev.fill(0.0);
    dampLp1State.fill(0.0);
    dampLp2State.fill(0.0);
    modPhase.fill(0.0);
    earlyLpState.fill(0.0);
}

void PluginProcessor::snapSmoothersToParameters() noexcept
{
    const auto init = [this](Smoothed& smoother, const juce::AudioParameterFloat* param, double rampSeconds)
    {
        smoother.reset(sampleRate, rampSeconds);
        smoother.setCurrentAndTargetValue(param != nullptr ? static_cast<double>(*param) : 0.0);
    };

    init(preDelayMs, preDelayParam, 0.05);
    init(earlyLevel, earlyLevelParam, 0.02);
    init(edge, edgeParam, 0.05);
    init(wash, washParam, 0.02);
    init(decaySec, decayParam, 0.05);
    init(sizePct, sizeParam, 0.05);
    init(dampHigh, dampHighParam, 0.02);
    init(dampMid, dampMidParam, 0.02);
    init(dampLow, dampLowParam, 0.02);
    init(harmonics, harmonicsParam, 0.02);
    init(modDepth, modDepthParam, 0.05);
    init(modRate, modRateParam, 0.05);
    init(dryGainSmooth, dryParam, 0.02);
    init(wetGainSmooth, wetParam, 0.02);

    const int idxA = cardAParam != nullptr ? juce::jlimit(0, kNumCards - 1, static_cast<int>(*cardAParam)) : 0;
    const int idxB = cardBParam != nullptr ? juce::jlimit(0, kNumCards - 1, static_cast<int>(*cardBParam)) : 10;
    const double morph = morphParam != nullptr ? clamp01(static_cast<double>(*morphParam) / 100.0) : 0.0;
    setSmoothedCard(cardTarget(idxA, idxB, morph));
}

void PluginProcessor::prepareToPlay(double newSampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRate = (newSampleRate >= 8000.0 && newSampleRate <= 768000.0) ? newSampleRate : 44100.0;
    const double sr = sampleRate;

    // Reference prime lengths (samples at 44.1 kHz) as physical seconds.
    static const std::array<int, kNumFdnLines> primes {{
        1163, 1249, 1321, 1361, 1423, 1493, 1543, 1613,
        1693, 1741, 1801, 1871, 1933, 1993, 2069, 2111
    }};
    double mean = 0.0;
    for (int i = 0; i < kNumFdnLines; ++i)
    {
        baseDelaySec[static_cast<size_t>(i)] = static_cast<double>(primes[static_cast<size_t>(i)]) / 44100.0;
        mean += baseDelaySec[static_cast<size_t>(i)];
        const double frac = std::fmod(static_cast<double>(i + 1) * 0.6180339887498949, 1.0);
        modRateFactor[static_cast<size_t>(i)] = 0.71 + 0.37 * frac;
    }
    meanBaseDelaySec = mean / static_cast<double>(kNumFdnLines);

    const int preCap = static_cast<int>(std::ceil(sr * 0.25)) + 8;
    preBufL.assign(static_cast<size_t>(preCap), 0.0f);
    preBufR.assign(static_cast<size_t>(preCap), 0.0f);

    const int earlyCap = static_cast<int>(std::ceil(sr * 0.10)) + 8;
    earlyBuf.assign(static_cast<size_t>(earlyCap), 0.0f);

    // Max FDN length: longest prime × Size 150 % × largest card scale (1.30),
    // with interpolation/modulation margin.
    const int fdnCap = static_cast<int>(std::ceil((2111.0 / 44100.0) * sr * 1.5 * 1.35)) + 64;
    for (auto& line : fdnBuf)
        line.assign(static_cast<size_t>(fdnCap), 0.0f);

    static const std::array<double, kNumDiffuserStages> diffuserMs {{ 3.1, 5.7, 11.3, 23.9 }};
    for (int s = 0; s < kNumDiffuserStages; ++s)
    {
        const int len = std::max(1, static_cast<int>(std::lround(diffuserMs[static_cast<size_t>(s)] * 0.001 * sr)));
        diffuserLenSamples[static_cast<size_t>(s)] = len;
        for (int ch = 0; ch < 2; ++ch)
        {
            diffuserXBuf[static_cast<size_t>(ch)][static_cast<size_t>(s)].assign(static_cast<size_t>(len + 2), 0.0f);
            diffuserYBuf[static_cast<size_t>(ch)][static_cast<size_t>(s)].assign(static_cast<size_t>(len + 2), 0.0f);
        }
    }

    // Early taps: deterministic uneven spacing/gains/pans (DESIGN.md).
    double gainSum = 0.0;
    std::array<double, kNumEarlyTaps> rawGain {};
    for (int i = 0; i < kNumEarlyTaps; ++i)
    {
        const double tMs = 2.0 + 3.1 * static_cast<double>(i) + 0.9 * static_cast<double>((7 * i) % 4);
        earlyLenSamples[static_cast<size_t>(i)] = tMs * 0.001 * sr;
        rawGain[static_cast<size_t>(i)] = std::exp(-tMs / 28.0);
        gainSum += rawGain[static_cast<size_t>(i)];
    }
    for (int i = 0; i < kNumEarlyTaps; ++i)
    {
        const double pan = 0.85 * std::sin(2.399963229728653 * static_cast<double>(i));
        const double angle = (pan + 1.0) * kTau / 8.0; // equal-power law, 0..π/2
        const double g = rawGain[static_cast<size_t>(i)] / gainSum;
        earlyGainL[static_cast<size_t>(i)] = g * std::cos(angle);
        earlyGainR[static_cast<size_t>(i)] = g * std::sin(angle);
    }

    dcBlockerCoef = std::exp(-kTau * 15.0 / sr);
    dampLp1Coef = 1.0 - std::exp(-kTau * 700.0 / sr);
    dampLp2Coef = 1.0 - std::exp(-kTau * 6000.0 / sr);

    {
        const double fMax = std::min(20000.0, sr * 0.45);
        const auto onePole = [](double a, double w, double& re, double& im)
        {
            const double denRe = 1.0 - (1.0 - a) * std::cos(w);
            const double denIm = (1.0 - a) * std::sin(w);
            const double denom = denRe * denRe + denIm * denIm;
            re = a * denRe / denom;
            im = -a * denIm / denom;
        };
        for (int i = 0; i < kDampGridSize; ++i)
        {
            const double f = 20.0 * std::pow(fMax / 20.0, static_cast<double>(i) / static_cast<double>(kDampGridSize - 1));
            const double w = kTau * f / sr;
            double h1Re = 0.0, h1Im = 0.0, hpRe = 0.0, hpIm = 0.0;
            onePole(dampLp1Coef, w, h1Re, h1Im);
            onePole(dampLp2Coef, w, hpRe, hpIm);
            const double h2Re = h1Re * hpRe - h1Im * hpIm;
            const double h2Im = h1Re * hpIm + h1Im * hpRe;
            const size_t gi = static_cast<size_t>(i);
            dampGridLowRe[gi] = h2Re;
            dampGridLowIm[gi] = h2Im;
            dampGridMidRe[gi] = h1Re - h2Re;
            dampGridMidIm[gi] = h1Im - h2Im;
            dampGridHighRe[gi] = 1.0 - h1Re;
            dampGridHighIm[gi] = -h1Im;
        }
    }
    cardCoef = 1.0 - std::exp(-1.0 / (0.1 * sr));

    resetState();
    snapSmoothersToParameters();
    prepared = true;
}

void PluginProcessor::releaseResources()
{
    prepared = false;
}

template <typename Sample>
void PluginProcessor::processAudio(juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0)
        return;
    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numOutCh = mainOutput.getNumChannels();
    const int numInCh = mainInput.getNumChannels();
    if (numOutCh <= 0 || numInCh <= 0)
        return;

    const bool stereo = (numOutCh >= 2 && numInCh >= 2);
    Sample* outL = mainOutput.getWritePointer(0);
    Sample* outR = stereo ? mainOutput.getWritePointer(1) : nullptr;
    const Sample* inL = mainInput.getReadPointer(0);
    const Sample* inR = stereo ? mainInput.getReadPointer(1) : inL;

    if (!prepared)
    {
        // Never-prepared hosts still get a sanitised, clamped dry path.
        const double dry = dryParam != nullptr ? clamp01(static_cast<double>(*dryParam) / 100.0) : 1.0;
        for (int n = 0; n < numSamples; ++n)
        {
            const double v = sanitise(static_cast<double>(inL[n]) * dry);
            outL[n] = static_cast<Sample>(v);
            if (outR != nullptr)
                outR[n] = static_cast<Sample>(sanitise(static_cast<double>(inR[n]) * dry));
        }
        return;
    }

    // Snapshot parameters once per block (realtime-safety hoisting rule).
    preDelayMs.setTargetValue(static_cast<double>(*preDelayParam));
    earlyLevel.setTargetValue(static_cast<double>(*earlyLevelParam));
    edge.setTargetValue(static_cast<double>(*edgeParam));
    wash.setTargetValue(static_cast<double>(*washParam));
    decaySec.setTargetValue(static_cast<double>(*decayParam));
    sizePct.setTargetValue(static_cast<double>(*sizeParam));
    dampHigh.setTargetValue(static_cast<double>(*dampHighParam));
    dampMid.setTargetValue(static_cast<double>(*dampMidParam));
    dampLow.setTargetValue(static_cast<double>(*dampLowParam));
    harmonics.setTargetValue(static_cast<double>(*harmonicsParam));
    modDepth.setTargetValue(static_cast<double>(*modDepthParam));
    modRate.setTargetValue(static_cast<double>(*modRateParam));
    dryGainSmooth.setTargetValue(static_cast<double>(*dryParam));
    wetGainSmooth.setTargetValue(static_cast<double>(*wetParam));

    const int cardIdxA = juce::jlimit(0, kNumCards - 1, static_cast<int>(*cardAParam));
    const int cardIdxB = juce::jlimit(0, kNumCards - 1, static_cast<int>(*cardBParam));
    const Card targetCard = cardTarget(cardIdxA, cardIdxB, static_cast<double>(*morphParam) / 100.0);

    // RT60 → feedback gain, hoisted per block (DESIGN.md safety case).
    // Decay is the RT60 of the least-damped band: the formula gain is
    // divided by the largest damping band gain, then capped by the
    // measured worst-case |H_damp| over the prepare-time grid so the
    // effective loop gain (pre-gain × |H_damp| × clip slope ≤ 1) stays
    // ≤ 0.99 at every frequency. Pre-gain > 1 only occurs together with
    // damping gains < 1 whose product is bounded by that cap.
    const double tMean = std::max(1.0e-6, meanBaseDelaySec * (sizePct.getCurrentValue() / 100.0) * cardSm.sizeScale);
    const double rtEff = juce::jlimit(0.1, 12.0, decaySec.getCurrentValue() * cardSm.decayScale);
    const double formulaGain = std::pow(10.0, -3.0 * tMean / rtEff);
    const double blockGainLow = 1.0 - 0.50 * clamp01(dampLow.getCurrentValue() / 100.0 + cardSm.dampLowDelta / 100.0);
    const double blockGainMid = 1.0 - 0.60 * clamp01(dampMid.getCurrentValue() / 100.0 + cardSm.dampMidDelta / 100.0);
    const double blockGainHigh = 1.0 - 0.55 * clamp01(dampHigh.getCurrentValue() / 100.0 + cardSm.dampHighDelta / 100.0);
    const double maxBandGain = std::max({ blockGainLow, blockGainMid, blockGainHigh });
    double worstDamp = 0.0;
    for (int i = 0; i < kDampGridSize; ++i)
    {
        const size_t gi = static_cast<size_t>(i);
        const double re = blockGainLow * dampGridLowRe[gi] + blockGainMid * dampGridMidRe[gi] + blockGainHigh * dampGridHighRe[gi];
        const double im = blockGainLow * dampGridLowIm[gi] + blockGainMid * dampGridMidIm[gi] + blockGainHigh * dampGridHighIm[gi];
        worstDamp = std::max(worstDamp, std::sqrt(re * re + im * im));
    }
    const double feedbackGain = std::min(formulaGain / std::max(maxBandGain, 1.0e-6),
                                         0.99 / std::max(worstDamp, 1.0e-6));

    const double sr = sampleRate;
    const int fdnCap = static_cast<int>(fdnBuf[0].size());
    const int preCap = static_cast<int>(preBufL.size());
    const int earlyCap = static_cast<int>(earlyBuf.size());

    for (int n = 0; n < numSamples; ++n)
    {
        const double inLs = sanitise(static_cast<double>(inL[n]));
        const double inRs = stereo ? sanitise(static_cast<double>(inR[n])) : inLs;

        // Advance every shared smoother exactly once per sample (B1).
        const double preMs = preDelayMs.getNextValue();
        const double earlyPct = earlyLevel.getNextValue();
        const double edgePct = edge.getNextValue();
        const double washPct = wash.getNextValue();
        const double sizePctNow = sizePct.getNextValue();
        // decaySec advances for caller-visible glide even though gRT is per-block.
        (void) decaySec.getNextValue();
        const double dampHPct = dampHigh.getNextValue();
        const double dampMPct = dampMid.getNextValue();
        const double dampLPct = dampLow.getNextValue();
        const double harmPct = harmonics.getNextValue();
        const double depthPct = modDepth.getNextValue();
        const double rateHz = modRate.getNextValue();
        const double dryGain = dryGainSmooth.getNextValue() / 100.0;
        const double wetGain = wetGainSmooth.getNextValue() / 100.0;

        // Card vector crossfade (100 ms), then clamp to parameter domains.
        const double cc = cardCoef;
        cardSm.sizeScale += (targetCard.sizeScale - cardSm.sizeScale) * cc;
        cardSm.washDelta += (targetCard.washDelta - cardSm.washDelta) * cc;
        cardSm.earlyScale += (targetCard.earlyScale - cardSm.earlyScale) * cc;
        cardSm.edgeDelta += (targetCard.edgeDelta - cardSm.edgeDelta) * cc;
        cardSm.dampHighDelta += (targetCard.dampHighDelta - cardSm.dampHighDelta) * cc;
        cardSm.dampMidDelta += (targetCard.dampMidDelta - cardSm.dampMidDelta) * cc;
        cardSm.dampLowDelta += (targetCard.dampLowDelta - cardSm.dampLowDelta) * cc;
        cardSm.modScale += (targetCard.modScale - cardSm.modScale) * cc;
        cardSm.decayScale += (targetCard.decayScale - cardSm.decayScale) * cc;
        cardSm.harmonicsDelta += (targetCard.harmonicsDelta - cardSm.harmonicsDelta) * cc;

        const double sizeScaleEff = (sizePctNow / 100.0) * cardSm.sizeScale;
        const double washEff = clamp01(washPct / 100.0 + cardSm.washDelta / 100.0);
        const double earlyGain = juce::jlimit(0.0, 1.2, (earlyPct / 100.0) * cardSm.earlyScale);
        const double edgeEff = clamp01(edgePct / 100.0 + cardSm.edgeDelta / 100.0);
        const double dampHEff = clamp01(dampHPct / 100.0 + cardSm.dampHighDelta / 100.0);
        const double dampMEff = clamp01(dampMPct / 100.0 + cardSm.dampMidDelta / 100.0);
        const double dampLEff = clamp01(dampLPct / 100.0 + cardSm.dampLowDelta / 100.0);
        const double harmEff = clamp01(harmPct / 100.0 + cardSm.harmonicsDelta / 100.0);
        const double depth01 = clamp01(depthPct / 100.0);

        const double gainLow = 1.0 - 0.50 * dampLEff;
        const double gainMid = 1.0 - 0.60 * dampMEff;
        const double gainHigh = 1.0 - 0.55 * dampHEff;
        const double drive = 1.0 + 3.0 * harmEff;
        const double edgeFc = 16000.0 * std::pow(900.0 / 16000.0, edgeEff);
        const double edgeCoef = 1.0 - std::exp(-kTau * edgeFc / sr);

        // Modulation phases: once per sample, absolute time (B1).
        std::array<double, kNumFdnLines> lfoSignal {};
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            double& phase = modPhase[static_cast<size_t>(i)];
            phase += kTau * rateHz * modRateFactor[static_cast<size_t>(i)] / sr;
            if (phase >= kTau)
                phase -= kTau;
            lfoSignal[static_cast<size_t>(i)] = 0.7 * std::sin(phase)
                + 0.3 * std::sin(2.13 * phase + static_cast<double>(i + 1) * 1.7);
        }

        // Pre-delay (wet path only): write current, read behind write, advance.
        preBufL[static_cast<size_t>(preWrite)] = static_cast<float>(inLs);
        preBufR[static_cast<size_t>(preWrite)] = static_cast<float>(inRs);
        const double preLen = juce::jlimit(0.0, static_cast<double>(preCap - 2), preMs * 0.001 * sr);
        const double pdL = readLinear(preBufL, static_cast<double>(preWrite) - preLen);
        const double pdR = readLinear(preBufR, static_cast<double>(preWrite) - preLen);
        preWrite = (preWrite + 1 >= preCap) ? 0 : preWrite + 1;

        // Early reflections: 24 feedforward taps off the pre-delayed mono sum.
        earlyBuf[static_cast<size_t>(earlyWrite)] = static_cast<float>((pdL + pdR) * 0.5);
        double earlyOutL = 0.0;
        double earlyOutR = 0.0;
        for (int t = 0; t < kNumEarlyTaps; ++t)
        {
            const double tap = readLinear(earlyBuf, static_cast<double>(earlyWrite) - earlyLenSamples[static_cast<size_t>(t)]);
            double& st = earlyLpState[static_cast<size_t>(t)];
            st = clamp2(st + edgeCoef * (tap - st));
            earlyOutL += st * earlyGainL[static_cast<size_t>(t)];
            earlyOutR += st * earlyGainR[static_cast<size_t>(t)];
        }
        earlyWrite = (earlyWrite + 1 >= earlyCap) ? 0 : earlyWrite + 1;

        // Input diffusers: 4 nested Schroeder allpasses per channel,
        // y = -g·x + x[n−D] + g·y[n−D], |H| = 1.
        double diffIn[2] = { pdL, pdR };
        double diffOut[2] = { pdL, pdR };
        for (int ch = 0; ch < 2; ++ch)
        {
            double x = diffIn[ch];
            for (int s = 0; s < kNumDiffuserStages; ++s)
            {
                const int len = diffuserLenSamples[static_cast<size_t>(s)];
                auto& xBuf = diffuserXBuf[static_cast<size_t>(ch)][static_cast<size_t>(s)];
                auto& yBuf = diffuserYBuf[static_cast<size_t>(ch)][static_cast<size_t>(s)];
                const int w = diffuserWrite[static_cast<size_t>(ch)][static_cast<size_t>(s)];
                const double xDel = xBuf[static_cast<size_t>(wrapIndex(w - len, static_cast<int>(xBuf.size())))];
                const double yDel = yBuf[static_cast<size_t>(wrapIndex(w - len, static_cast<int>(yBuf.size())))];
                const double y = sanitise(-0.55 * x + xDel + 0.55 * yDel);
                xBuf[static_cast<size_t>(w)] = static_cast<float>(sanitise(x));
                yBuf[static_cast<size_t>(w)] = static_cast<float>(y);
                const int cap = static_cast<int>(xBuf.size());
                diffuserWrite[static_cast<size_t>(ch)][static_cast<size_t>(s)] = (w + 1 >= cap) ? 0 : w + 1;
                x = y;
            }
            diffOut[ch] = x;
        }
        const double fdnInL = (1.0 - washEff) * pdL + washEff * diffOut[0];
        // Mono is a centre source: feed only Hadamard column 0. Duplicating
        // mono into the R column would cancel every odd injection sign and
        // make the mono output sum read only the even lines (a near-null
        // Hadamard mode whose tail decays far too fast).
        const double fdnInR = stereo ? ((1.0 - washEff) * pdR + washEff * diffOut[1]) : 0.0;

        // FDN lines: read → sanitise → DC block → 3-band damping.
        std::array<double, kNumFdnLines> damped {};
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            const size_t li = static_cast<size_t>(i);
            const double nominalLen = baseDelaySec[li] * sr * sizeScaleEff;
            const double dev = depth01 * cardSm.modScale * 0.004 * nominalLen * lfoSignal[li];
            double len = nominalLen + dev;
            len = juce::jlimit(4.0, static_cast<double>(fdnCap - 8), len);
            double x = sanitise(readCubic(fdnBuf[li], static_cast<double>(fdnWrite) - len));

            const double dc = x - dcInPrev[li] + dcBlockerCoef * dcOutPrev[li];
            dcInPrev[li] = x;
            const double dcv = sanitise(dc);
            dcOutPrev[li] = dcv;

            double lp1 = dampLp1State[li] + dampLp1Coef * (dcv - dampLp1State[li]);
            lp1 = clamp2(lp1);
            dampLp1State[li] = lp1;
            double lp2 = dampLp2State[li] + dampLp2Coef * (lp1 - dampLp2State[li]);
            lp2 = clamp2(lp2);
            dampLp2State[li] = lp2;

            const double low = lp2;
            const double mid = lp1 - lp2;
            const double high = dcv - lp1;
            damped[li] = sanitise(gainLow * low + gainMid * mid + gainHigh * high);
        }

        // Hadamard scattering → RT gain → mineral/safety soft-clip on the
        // feedback product → + input injection → write (canonical order).
        for (int i = 0; i < kNumFdnLines; ++i)
        {
            double mix = 0.0;
            for (int j = 0; j < kNumFdnLines; ++j)
                mix += hadamardSign(i, j) * damped[static_cast<size_t>(j)];
            mix *= 0.25;
            const double product = mix * feedbackGain;
            const double clipped = (0.5 / drive) * std::tanh(drive * product / 0.5);
            const double inj = 0.25 * (fdnInL + ((i & 1) != 0 ? -fdnInR : fdnInR));
            fdnBuf[static_cast<size_t>(i)][static_cast<size_t>(fdnWrite)] = static_cast<float>(sanitise(clipped + inj));
        }
        fdnWrite = (fdnWrite + 1 >= fdnCap) ? 0 : fdnWrite + 1;

        // Wet output rows of the Hadamard matrix over the damped lines.
        double wetFdL = 0.0;
        double wetFdR = 0.0;
        for (int j = 0; j < kNumFdnLines; ++j)
        {
            wetFdL += damped[static_cast<size_t>(j)];
            wetFdR += ((j & 1) != 0 ? -damped[static_cast<size_t>(j)] : damped[static_cast<size_t>(j)]);
        }
        wetFdL *= 0.25;
        wetFdR *= 0.25;

        const double wetL = earlyGain * earlyOutL + wetFdL;
        const double wetR = earlyGain * earlyOutR + wetFdR;
        const double outLfinal = dryGain * inLs + wetGain * wetL;
        const double outRfinal = dryGain * inRs + wetGain * wetR;

        if (outR != nullptr)
        {
            outL[n] = static_cast<Sample>(clamp2(outLfinal));
            outR[n] = static_cast<Sample>(clamp2(outRfinal));
        }
        else
        {
            // Mono reads Hadamard row 0 (the matching centre-source tap).
            const double monoWet = earlyGain * (earlyOutL + earlyOutR) * 0.5 + wetFdL;
            outL[n] = static_cast<Sample>(clamp2(dryGain * inLs + wetGain * monoWet));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("yoinreverb");
    for (auto* p : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (withId == nullptr)
            continue;
        if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(p))
            xml.setAttribute(withId->paramID, static_cast<double>(*f));
        else if (auto* c = dynamic_cast<juce::AudioParameterChoice*>(p))
            xml.setAttribute(withId->paramID, static_cast<int>(c->getIndex()));
        else if (auto* b = dynamic_cast<juce::AudioParameterBool*>(p))
            xml.setAttribute(withId->paramID, b->get() ? 1 : 0);
        else if (auto* i = dynamic_cast<juce::AudioParameterInt*>(p))
            xml.setAttribute(withId->paramID, static_cast<int>(*i));
    }
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    // Corrupt/foreign state must degrade to the current (default) values,
    // never to a blast: every loaded value is clamped to its legal range.
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName("yoinreverb"))
        return;

    for (auto* p : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (withId == nullptr || !xmlState->hasAttribute(withId->paramID))
            continue;

        p->beginChangeGesture();
        if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(p))
        {
            const auto range = f->getNormalisableRange();
            const double raw = xmlState->getDoubleAttribute(withId->paramID, static_cast<double>(*f));
            const double clamped = juce::jlimit(static_cast<double>(range.start), static_cast<double>(range.end), raw);
            p->setValueNotifyingHost(range.convertTo0to1(static_cast<float>(clamped)));
        }
        else if (auto* c = dynamic_cast<juce::AudioParameterChoice*>(p))
        {
            const int count = c->choices.size();
            const int idx = juce::jlimit(0, count - 1, xmlState->getIntAttribute(withId->paramID, c->getIndex()));
            const float normalised = (count > 1) ? static_cast<float>(idx) / static_cast<float>(count - 1) : 0.0f;
            p->setValueNotifyingHost(normalised);
        }
        else if (auto* b = dynamic_cast<juce::AudioParameterBool*>(p))
        {
            p->setValueNotifyingHost(xmlState->getIntAttribute(withId->paramID, b->get() ? 1 : 0) != 0 ? 1.0f : 0.0f);
        }
        else if (auto* i = dynamic_cast<juce::AudioParameterInt*>(p))
        {
            const auto range = i->getNormalisableRange();
            const int raw = xmlState->getIntAttribute(withId->paramID, static_cast<int>(*i));
            const int clamped = juce::jlimit(static_cast<int>(range.start), static_cast<int>(range.end), raw);
            p->setValueNotifyingHost(range.convertTo0to1(clamped));
        }
        p->endChangeGesture();
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
