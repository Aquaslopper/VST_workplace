#include "PluginProcessor.h"
#include "MateriaEditor.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace
{
using Group = juce::AudioProcessorParameterGroup;

// Physical design constants (see DESIGN.md parameter record).
constexpr double kMaxDelayMs = 1000.0;
constexpr double kMaxDelayFeedback = 0.85;   // DSP_RULES: feedback delay <= unity, loop bounded below
constexpr double kSupportAmtBonus = 1.25;    // blue Support link, clamped at each type's physical max
constexpr double kSupportToneBonus = 1.5;
constexpr double kLimitFillRate = 0.9;       // gauge per second at env = 1.0
constexpr double kLimitLeakRate = 0.02;      // gauge per second, passive
constexpr double kLimitDrainRate = 0.4;      // gauge per second while breaking (~2.5 s full)
constexpr double kFireMaxDb = 24.0;
constexpr double kLimitFireBonusDb = 12.0;
constexpr double kFadeSeconds = 0.005;       // orb-switch crossfade

bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

double sanitizeState(double v) noexcept
{
    // Range check only: false for NaN, safe under /fp:fast (AGENTS.md §7).
    return (v >= -2.0 && v <= 2.0) ? v : 0.0;
}

double sanitizeInput(double v) noexcept
{
    if (v >= -2.0 && v <= 2.0) return v;
    if (v > 2.0) return 2.0;
    if (v < -2.0) return -2.0;
    return 0.0; // NaN / Inf-only residue
}

double readValue(const juce::AudioParameterFloat& p) noexcept
{
    const double value = static_cast<double>(p.get());
    const auto& range = p.getNormalisableRange();
    return finiteValue(value) ? juce::jlimit<double>(range.start, range.end, value) : range.start;
}

juce::AudioParameterFloatAttributes percentAttributes()
{
    return juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 0) + " %"; })
        .withValueFromStringFunction([](const juce::String& t) { return t.getFloatValue(); })
        .withLabel("%");
}

} // namespace

const juce::StringArray& PluginProcessor::orbChoiceNames() noexcept
{
    static const juce::StringArray names { "Empty", "Fire", "Bolt", "Water", "Wind", "Ice", "Earth", "Holy" };
    return names;
}

double PluginProcessor::timeMsToHz(double timeMs, double minHz, double maxHz) noexcept
{
    const double t = juce::jlimit(1.0, kMaxDelayMs, finiteValue(timeMs) ? timeMs : 1.0);
    const double frac = std::log(t) / std::log(kMaxDelayMs); // 0..1 over the knob range
    return minHz * std::pow(maxHz / minHz, frac);
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto& choices = orbChoiceNames();
    const int defaultOrb[kNumSlots] { 1, 2, 3, 0 }; // Fire, Bolt, Water, Empty
    const float defaultAmt[kNumSlots] { 35.0f, 30.0f, 40.0f, 50.0f };
    const float defaultTime[kNumSlots] { 375.0f, 800.0f, 800.0f, 800.0f };
    const float defaultLvl[kNumSlots] { 90.0f, 35.0f, 70.0f, 80.0f };

    auto timeRange = [] {
        juce::NormalisableRange<float> r(1.0f, 1000.0f, 1.0f);
        r.setSkewForCentre(250.0f); // interior centre: finest travel at musical echo times
        return r;
    }();
    auto toneRange = [] {
        juce::NormalisableRange<float> r(200.0f, 18000.0f, 1.0f);
        r.setSkewForCentre(4000.0f);
        return r;
    }();

    const auto msAttributes = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction([](float v, int) { return juce::String(v, 0) + " ms"; })
                                  .withValueFromStringFunction([](const juce::String& t) { return t.getFloatValue(); })
                                  .withLabel("ms");
    const auto hzAttributes = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction([](float v, int)
                                  {
                                      return v >= 1000.0f ? juce::String(v / 1000.0f, 2) + " kHz"
                                                          : juce::String(v, 0) + " Hz";
                                  })
                                  .withValueFromStringFunction([](const juce::String& t)
                                  {
                                      return t.getFloatValue() * (t.containsIgnoreCase("k") ? 1000.0f : 1.0f);
                                  })
                                  .withLabel("Hz");
    const auto dbAttributes = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " dB"; })
                                  .withValueFromStringFunction([](const juce::String& t) { return t.getFloatValue(); })
                                  .withLabel("dB");

    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto n = juce::String(i + 1);
        auto group = std::make_unique<Group>("materia_" + n, "Materia " + n, "|");

        auto orbParam = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("orb_" + n, 1), "Orb", choices, defaultOrb[i]);
        orb[static_cast<size_t>(i)] = orbParam.get();
        group->addChild(std::move(orbParam));

        auto amtParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("amt_" + n, 1), "Amount",
            juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), defaultAmt[i], percentAttributes());
        amt[static_cast<size_t>(i)] = amtParam.get();
        group->addChild(std::move(amtParam));

        auto timeParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("time_" + n, 1), "Time", timeRange, defaultTime[i], msAttributes);
        tim[static_cast<size_t>(i)] = timeParam.get();
        group->addChild(std::move(timeParam));

        auto toneParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("tone_" + n, 1), "Tone", toneRange, 12000.0f, hzAttributes);
        tone[static_cast<size_t>(i)] = toneParam.get();
        group->addChild(std::move(toneParam));

        auto lvlParam = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lvl_" + n, 1), "Level",
            juce::NormalisableRange<float>(0.0f, 125.0f, 0.1f), defaultLvl[i], percentAttributes());
        lvl[static_cast<size_t>(i)] = lvlParam.get();
        group->addChild(std::move(lvlParam));

        if (i == 0 || i == 2) // Support link for the pair this slot heads
        {
            auto linkParam = std::make_unique<juce::AudioParameterBool>(
                juce::ParameterID(i == 0 ? "link_a" : "link_b", 1), "Support Link", false);
            link[static_cast<size_t>(i / 2)] = linkParam.get();
            group->addChild(std::move(linkParam));
        }

        addParameterGroup(std::move(group));
    }

    auto master = std::make_unique<Group>("master", "Master", "|");
    auto hpfParamPtr = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("hpf", 1), "HPF",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 0.0f, percentAttributes());
    hpfParam = hpfParamPtr.get();
    master->addChild(std::move(hpfParamPtr));

    auto mixParamPtr = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 100.0f, percentAttributes());
    mixParam = mixParamPtr.get();
    master->addChild(std::move(mixParamPtr));

    auto outParamPtr = std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("output", 1), "Output",
        juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes);
    outputParam = outParamPtr.get();
    master->addChild(std::move(outParamPtr));

    auto limitParamPtr = std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("limit_break", 1), "Limit Break", false);
    limitBreakParam = limitParamPtr.get();
    master->addChild(std::move(limitParamPtr));

    addParameterGroup(std::move(master));
}

PluginProcessor::~PluginProcessor() = default;

juce::AudioProcessorParameter* PluginProcessor::findParam(const juce::String& id) const noexcept
{
    for (auto* p : getParameters())
    {
        if (auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return const_cast<juce::AudioProcessorParameter*>(p);
    }
    return nullptr;
}

int PluginProcessor::getOrb(int slot) const noexcept
{
    if (slot < 0 || slot >= kNumSlots || orb[static_cast<size_t>(slot)] == nullptr)
        return 0;
    return juce::jlimit(0, static_cast<int>(Orb::Count) - 1, orb[static_cast<size_t>(slot)]->getIndex());
}

void PluginProcessor::setBoolParam(const juce::String& id, bool on)
{
    if (auto* p = dynamic_cast<juce::AudioParameterBool*>(findParam(id)))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost(on ? 1.0f : 0.0f);
        p->endChangeGesture();
    }
}

void PluginProcessor::snapSmoothersToParams() noexcept
{
    const auto snap = [this](juce::SmoothedValue<double>& sm, double v, double ramp)
    {
        sm.reset(sampleRate, ramp);
        sm.setCurrentAndTargetValue(v);
    };
    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        snap(amtSm[s], readValue(*amt[s]), 0.02);
        snap(timeSm[s], readValue(*tim[s]), 0.02);
        snap(toneSm[s], readValue(*tone[s]), 0.02);
        snap(lvlSm[s], readValue(*lvl[s]) * 0.01, 0.02);
        resetSlot(i);
    }
    snap(hpfSm, readValue(*hpfParam) * 0.01, 0.02);
    snap(mixSm, readValue(*mixParam) * 0.01, 0.02);
    snap(outDbSm, readValue(*outputParam), 0.02);
    snap(limitBoostSm, 0.0, 0.05);
    currentOrb.fill(-1);
}

void PluginProcessor::resetSlot(int slot) noexcept
{
    auto& st = slots[static_cast<size_t>(slot)];
    for (auto& chRing : st.ring)
        std::fill(chRing.begin(), chRing.end(), 0.0);
    st.writeIdx = 0;
    std::fill(std::begin(st.dcPrevIn), std::end(st.dcPrevIn), 0.0);
    std::fill(std::begin(st.dcPrevOut), std::end(st.dcPrevOut), 0.0);
    std::fill(std::begin(st.loopLp), std::end(st.loopLp), 0.0);
    std::fill(std::begin(st.toneState), std::end(st.toneState), 0.0);
    std::fill(std::begin(st.tiltLp), std::end(st.tiltLp), 0.0);
    for (auto& row : st.allpassState)
        std::fill(std::begin(row), std::end(row), 0.0);
    std::fill(std::begin(st.held), std::end(st.held), 0.0);
    std::fill(std::begin(st.holdCount), std::end(st.holdCount), 0);
    st.delaySmoothedSamples = 1.0;
    st.lfoPhase = 0.0;
    st.fade = 0.0;
}

void PluginProcessor::prepareToPlay(double sampleRateIn, int)
{
    sampleRate = (finiteValue(sampleRateIn) && sampleRateIn >= 8000.0 && sampleRateIn <= 768000.0)
                     ? sampleRateIn
                     : 44100.0;
    ringCapacity = static_cast<int>(std::ceil(sampleRate)) + 8; // 1 s + interpolation margin
    for (auto& slot : slots)
        for (auto& chRing : slot.ring)
            chRing.assign(static_cast<size_t>(ringCapacity), 0.0);

    const double twoPi = juce::MathConstants<double>::twoPi;
    dcBlockCoef = std::exp(-twoPi * 15.0 / sampleRate);
    loopLpCoef = std::exp(-twoPi * 4500.0 / sampleRate);
    delaySmoothCoef = 1.0 - std::exp(-1.0 / (0.025 * sampleRate)); // ~25 Hz glide (DSP_RULES §5)
    envCoef = 1.0 - std::exp(-1.0 / (0.092 * sampleRate));
    tiltLpCoef = std::exp(-twoPi * 200.0 / sampleRate);

    std::fill(std::begin(masterHpfState), std::end(masterHpfState), 0.0);
    std::fill(std::begin(masterHpfPrev), std::end(masterHpfPrev), 0.0);
    limitGauge = 0.0;
    limitEnv = 0.0;
    limitActiveState = false;
    limitMeter.store(0.0f, std::memory_order_relaxed);
    limitActive.store(0.0f, std::memory_order_relaxed);
    snapSmoothersToParams();
}

void PluginProcessor::releaseResources()
{
    for (auto& slot : slots)
        for (auto& chRing : slot.ring)
            chRing.clear();
    ringCapacity = 0;
}

void PluginProcessor::reset()
{
    std::fill(std::begin(masterHpfState), std::end(masterHpfState), 0.0);
    std::fill(std::begin(masterHpfPrev), std::end(masterHpfPrev), 0.0);
    limitGauge = 0.0;
    limitEnv = 0.0;
    limitActiveState = false;
    snapSmoothersToParams();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == layouts.getMainInputChannelSet()
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
}

template <typename T>
void PluginProcessor::render(juce::AudioBuffer<T>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());
    if (numChannels <= 0 || numSamples <= 0)
        return;

    const int chCount = juce::jmin(numChannels, kChannels);
    const double dt = 1.0 / sampleRate;
    const double twoPi = juce::MathConstants<double>::twoPi;

    // ---- per-block parameter snapshot (raw atomic reads, once) ----
    std::array<int, kNumSlots> types {};
    std::array<bool, kNumSlots> linked {};
    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        types[s] = getOrb(i);
        if (types[s] != currentOrb[s])
        {
            resetSlot(i);
            currentOrb[s] = types[s];
        }
        linked[s] = false;
    }
    for (int pair = 0; pair < 2; ++pair)
    {
        const auto first = static_cast<size_t>(pair * 2);
        const auto second = first + 1;
        linked[second] = link[static_cast<size_t>(pair)]->get() && types[first] != 0 && types[second] != 0;
    }

    for (int i = 0; i < kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        double amtTarget = readValue(*amt[s]) * 0.01;
        // Support bonus: clamped per type; Bolt's feedback is never raised
        // (its bonus goes to wet level in the sample loop instead).
        if (linked[s] && types[s] != static_cast<int>(Orb::Bolt))
            amtTarget = juce::jlimit(0.0, 1.0, amtTarget * kSupportAmtBonus);
        amtSm[s].setTargetValue(amtTarget);

        double toneTarget = readValue(*tone[s]);
        if (linked[s])
            toneTarget = juce::jlimit(200.0, 18000.0, toneTarget * kSupportToneBonus);
        toneSm[s].setTargetValue(toneTarget);

        timeSm[s].setTargetValue(readValue(*tim[s]));
        lvlSm[s].setTargetValue(readValue(*lvl[s]) * 0.01);
    }

    hpfSm.setTargetValue(readValue(*hpfParam) * 0.01);
    mixSm.setTargetValue(readValue(*mixParam) * 0.01);
    outDbSm.setTargetValue(readValue(*outputParam));

    const bool limitRequested = limitBreakParam->get();
    limitActiveState = limitRequested && limitGauge > 0.02;
    limitBoostSm.setTargetValue(limitActiveState ? 1.0 : 0.0);

    // ---- per-sample loop ----
    const bool hasRings = ringCapacity >= 8;
    std::array<double, kNumSlots> ctlAmt {}, ctlTime {}, ctlLvl {}, toneCoef {};
    std::array<double, kNumSlots> fireGain {}, fireNormInv {}, lfoSin {}, apCoef {}, holdSamples {};
    std::array<double, kNumSlots> wetBonus { 1.0, 1.0, 1.0, 1.0 };

    const double fadeStep = dt / kFadeSeconds;

    for (int n = 0; n < numSamples; ++n)
    {
        const double boost = limitBoostSm.getNextValue();
        const double lvlMul = 1.0 + 0.2 * boost;
        const double mixV = juce::jlimit(0.0, 1.0, mixSm.getNextValue());
        const double outGain = juce::Decibels::decibelsToGain(outDbSm.getNextValue());
        const double hpf01 = juce::jlimit(0.0, 1.0, hpfSm.getNextValue());
        const bool hpfOn = hpf01 > 1.0e-4;
        double hpfCoef = 0.0;
        if (hpfOn)
        {
            const double hz = 10.0 * std::exp(std::log(25.0) * hpf01); // 10..250 Hz
            hpfCoef = std::exp(-twoPi * hz * dt);
        }

        for (int i = 0; i < kNumSlots; ++i)
        {
            const auto s = static_cast<size_t>(i);
            ctlAmt[s] = juce::jlimit(0.0, 1.0, amtSm[s].getNextValue());
            ctlTime[s] = timeSm[s].getNextValue();
            ctlLvl[s] = juce::jlimit(0.0, 1.25, lvlSm[s].getNextValue());
            toneCoef[s] = std::exp(-twoPi * toneSm[s].getNextValue() * dt);
            wetBonus[s] = (linked[s] && types[s] == static_cast<int>(Orb::Bolt)) ? kSupportAmtBonus : 1.0;

            auto& st = slots[s];
            if (st.fade < 1.0)
                st.fade = juce::jmin(1.0, st.fade + fadeStep);

            switch (static_cast<Orb>(types[s]))
            {
                case Orb::Fire:
                {
                    const double db = ctlAmt[s] * kFireMaxDb + boost * kLimitFireBonusDb;
                    fireGain[s] = juce::Decibels::decibelsToGain(db);
                    const double norm = std::tanh(fireGain[s]);
                    fireNormInv[s] = norm > 1.0e-9 ? 1.0 / norm : 1.0;
                    break;
                }
                case Orb::Bolt:
                {
                    if (hasRings)
                    {
                        const double target = juce::jlimit(2.0, static_cast<double>(ringCapacity - 2),
                                                           ctlTime[s] * 0.001 * sampleRate);
                        st.delaySmoothedSamples += (target - st.delaySmoothedSamples) * delaySmoothCoef;
                        st.delaySmoothedSamples = juce::jlimit(1.0, static_cast<double>(ringCapacity - 2),
                                                                st.delaySmoothedSamples);
                    }
                    break;
                }
                case Orb::Water:
                case Orb::Wind:
                case Orb::Ice:
                {
                    const double rateHz = types[s] == static_cast<int>(Orb::Water)
                                              ? timeMsToHz(ctlTime[s], 0.05, 8.0)
                                              : types[s] == static_cast<int>(Orb::Wind)
                                                    ? timeMsToHz(ctlTime[s], 0.05, 6.0)
                                                    : timeMsToHz(ctlTime[s], 0.1, 20.0);
                    st.lfoPhase += twoPi * rateHz * dt;
                    if (st.lfoPhase >= twoPi) st.lfoPhase -= twoPi;
                    lfoSin[s] = std::sin(st.lfoPhase);
                    if (types[s] == static_cast<int>(Orb::Wind))
                    {
                        double f = 350.0 * std::exp2(ctlAmt[s] * 1.5 * lfoSin[s]);
                        f = juce::jlimit(20.0, 0.4 * sampleRate, f);
                        const double c = std::tan(juce::MathConstants<double>::pi * f * dt);
                        apCoef[s] = (1.0 - c) / (1.0 + c);
                    }
                    break;
                }
                case Orb::Earth:
                    holdSamples[s] = sampleRate / timeMsToHz(ctlTime[s], 200.0, 20000.0);
                    break;
                case Orb::Empty:
                case Orb::Holy:
                case Orb::Count:
                    break;
            }
        }

        double envAccum = 0.0;

        for (int ch = 0; ch < chCount; ++ch)
        {
            const double x0 = sanitizeInput(static_cast<double>(mainInput.getReadPointer(ch)[n]));

            double dry = x0;
            if (hpfOn)
            {
                const double y = hpfCoef * (masterHpfState[ch] + x0 - masterHpfPrev[ch]);
                masterHpfState[ch] = sanitizeState(y);
                masterHpfPrev[ch] = sanitizeState(x0);
                dry = masterHpfState[ch];
            }

            envAccum += std::abs(dry);
            double sig = dry;

            for (int i = 0; i < kNumSlots; ++i)
            {
                const auto s = static_cast<size_t>(i);
                const auto type = static_cast<Orb>(types[s]);
                if (type == Orb::Empty || type == Orb::Count)
                    continue;

                auto& st = slots[s];
                const double lvlGain = ctlLvl[s] * lvlMul;
                double y = sig;

                switch (type)
                {
                    case Orb::Fire:
                    {
                        if (ctlAmt[s] < 1.0e-4 && boost < 1.0e-4)
                            y = sig; // exactly linear at 0 amount
                        else
                            y = std::tanh(sig * fireGain[s]) * fireNormInv[s];
                        y *= lvlGain;
                        break;
                    }
                    case Orb::Bolt:
                    {
                        if (hasRings)
                        {
                            const double d = st.delaySmoothedSamples;
                            const int whole = static_cast<int>(d);
                            const double frac = d - static_cast<double>(whole);
                            int i0 = st.writeIdx - whole;
                            i0 %= ringCapacity;
                            if (i0 < 0) i0 += ringCapacity;
                            const int i1 = (i0 + 1 >= ringCapacity) ? 0 : i0 + 1;
                            const auto& ring = st.ring[ch];
                            const double delayedRaw = ring[static_cast<size_t>(i0)] * (1.0 - frac)
                                                    + ring[static_cast<size_t>(i1)] * frac;

                            // Canonical loop (DSP_RULES §1): DC block -> band-limit
                            // -> soft-clip the feedback PRODUCT -> sum -> write.
                            const double loopIn = sanitizeState(delayedRaw);
                            const double dcY = loopIn - st.dcPrevIn[ch] + dcBlockCoef * st.dcPrevOut[ch];
                            st.dcPrevIn[ch] = loopIn;
                            st.dcPrevOut[ch] = sanitizeState(dcY);
                            const double lp = st.loopLp[ch] + (1.0 - loopLpCoef) * (dcY - st.loopLp[ch]);
                            st.loopLp[ch] = sanitizeState(lp);
                            const double clipped = 0.5 * std::tanh(lp * (ctlAmt[s] * kMaxDelayFeedback) * 2.0);
                            st.ring[ch][static_cast<size_t>(st.writeIdx)] = sanitizeState(sig + clipped);

                            y = sig + delayedRaw * (wetBonus[s] * lvlGain);
                        }
                        break;
                    }
                    case Orb::Water:
                    {
                        double mod = sig;
                        if (hasRings)
                        {
                            const double dlyMs = 15.0 + ctlAmt[s] * 25.0 * lfoSin[s];
                            const double d = juce::jlimit(2.0, static_cast<double>(ringCapacity - 2),
                                                          dlyMs * 0.001 * sampleRate);
                            const int whole = static_cast<int>(d);
                            const double frac = d - static_cast<double>(whole);
                            int i0 = st.writeIdx - whole;
                            i0 %= ringCapacity;
                            if (i0 < 0) i0 += ringCapacity;
                            const int i1 = (i0 + 1 >= ringCapacity) ? 0 : i0 + 1;
                            const auto& ring = st.ring[ch];
                            mod = ring[static_cast<size_t>(i0)] * (1.0 - frac)
                                + ring[static_cast<size_t>(i1)] * frac;
                            st.ring[ch][static_cast<size_t>(st.writeIdx)] = sanitizeState(sig);
                        }
                        const double wet = juce::jlimit(0.0, 1.0, lvlGain);
                        y = wet <= 0.0 ? sig : wet >= 1.0 ? mod : sig * (1.0 - wet) + mod * wet;
                        break;
                    }
                    case Orb::Wind:
                    {
                        double phased = sig;
                        const double a = apCoef[s];
                        for (int k = 0; k < 4; ++k)
                        {
                            const double outAp = a * phased + st.allpassState[ch][k];
                            st.allpassState[ch][k] = sanitizeState(phased - a * outAp);
                            phased = outAp;
                        }
                        const double wet = juce::jlimit(0.0, 1.0, lvlGain);
                        y = wet <= 0.0 ? sig : wet >= 1.0 ? phased : sig * (1.0 - wet) + phased * wet;
                        break;
                    }
                    case Orb::Ice:
                    {
                        const double sq = (std::tanh(3.0 * lfoSin[s]) + 1.0) * 0.5;
                        const double g = (1.0 - ctlAmt[s]) + ctlAmt[s] * sq;
                        y = sig * g * lvlGain;
                        break;
                    }
                    case Orb::Earth:
                    {
                        if (ctlAmt[s] < 1.0e-3)
                        {
                            y = sig * lvlGain; // exactly clean at 0 amount
                        }
                        else
                        {
                            if (--st.holdCount[ch] <= 0)
                            {
                                const double bits = 16.0 - ctlAmt[s] * 14.0;
                                const double step = 2.0 / std::exp2(bits);
                                const double q = std::round(sig / step) * step;
                                st.held[ch] = sanitizeState(q);
                                st.holdCount[ch] = juce::jmax(1, static_cast<int>(holdSamples[s]));
                            }
                            y = st.held[ch] * lvlGain;
                        }
                        break;
                    }
                    case Orb::Holy:
                    {
                        const double tilt = ctlAmt[s] * 2.0 - 1.0; // 50% = flat
                        const double lp = st.tiltLp[ch] + (1.0 - tiltLpCoef) * (sig - st.tiltLp[ch]);
                        st.tiltLp[ch] = sanitizeState(lp);
                        y = (std::abs(tilt) < 1.0e-4 ? sig : sig + tilt * 1.5 * (sig - lp)) * lvlGain;
                        break;
                    }
                    case Orb::Empty:
                    case Orb::Count:
                        break;
                }

                // Slot Tone: one-pole lowpass after the effect.
                {
                    const double ts = st.toneState[ch] + (1.0 - toneCoef[s]) * (y - st.toneState[ch]);
                    st.toneState[ch] = sanitizeState(ts);
                    y = st.toneState[ch];
                }

                if (st.fade < 1.0)
                    y = sig * (1.0 - st.fade) + y * st.fade;

                sig = sanitizeState(y);
            }

            double out = mixV <= 0.0 ? dry : mixV >= 1.0 ? sig : dry * (1.0 - mixV) + sig * mixV;
            out *= outGain;
            if (!(out >= -2.0 && out <= 2.0))
                out = (out > 2.0) ? 2.0 : (out < -2.0) ? -2.0 : 0.0; // mandatory final guard

            mainOutput.getWritePointer(ch)[n] = static_cast<T>(out);
        }

        // Shared timelines advance once per sample, once for all channels.
        if (hasRings)
        {
            for (auto& st : slots)
            {
                if (++st.writeIdx >= ringCapacity)
                    st.writeIdx = 0;
            }
        }

        // Limit gauge: fills from post-HPF input level, leaks slowly,
        // drains fast while breaking. Excitation-bound by construction.
        limitEnv += (envAccum / static_cast<double>(chCount) - limitEnv) * envCoef;
        if (!(limitEnv >= 0.0 && limitEnv <= 2.0))
            limitEnv = 0.0;
        if (limitActiveState)
            limitGauge -= dt * kLimitDrainRate;
        else
            limitGauge += limitEnv * dt * kLimitFillRate;
        limitGauge -= dt * kLimitLeakRate;
        if (!(limitGauge >= 0.0 && limitGauge <= 1.0))
            limitGauge = (limitGauge > 1.0) ? 1.0 : 0.0;
    }

    limitMeter.store(static_cast<float>(limitGauge), std::memory_order_relaxed);
    limitActive.store(limitActiveState ? 1.0f : 0.0f, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    render(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer&)
{
    render(buffer);
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new MateriaEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::XmlElement xml("materiachain");
    for (auto* p : getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            xml.setAttribute(withId->paramID, static_cast<double>(p->getValue()));
    copyXmlToBinary(xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("materiachain"))
        return;
    for (auto* p : getParameters())
    {
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        if (withId == nullptr || !xml->hasAttribute(withId->paramID))
            continue;
        const double value = xml->getDoubleAttribute(withId->paramID);
        if (finiteValue(value))
            p->setValueNotifyingHost(static_cast<float>(juce::jlimit(0.0, 1.0, value)));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
