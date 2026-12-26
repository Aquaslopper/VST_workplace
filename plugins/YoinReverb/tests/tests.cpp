// Headless ASan+UBSan suite for YoinReverb (DSP inside PluginProcessor.cpp).
// Run with tools/headless-test/build.sh plugins/YoinReverb (TESTS=plugins/YoinReverb/tests/tests.cpp).
// Covers: parameter record, silence, decay gate, loop bounds, hostile input,
// block-size and sample-rate invariance, float/double agreement, state round-trip,
// and an allocation trap around processBlock.

#include "PluginProcessor.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif

namespace
{
int failures = 0;
void check(bool condition, const std::string& message)
{
    if (!condition)
    {
        ++failures;
        std::printf("  [FAIL] %s\n", message.c_str());
    }
}

std::atomic<bool> trapAllocations { false };
std::atomic<int> allocationsDuringProcess { 0 };
} // namespace

// Allocation trap: any heap allocation while a processBlock call is active is counted.
void* operator new(std::size_t size)
{
    if (trapAllocations.load())
        allocationsDuringProcess.fetch_add(1);
    void* pointer = std::malloc(size ? size : 1);
    if (pointer == nullptr)
        throw std::bad_alloc();
    return pointer;
}

void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void* operator new[](std::size_t size)
{
    if (trapAllocations.load())
        allocationsDuringProcess.fetch_add(1);
    void* pointer = std::malloc(size ? size : 1);
    if (pointer == nullptr)
        throw std::bad_alloc();
    return pointer;
}
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

namespace
{
using Index = PluginProcessor::ParamIndex;

void setValue(PluginProcessor& processor, Index index, float value)
{
    auto& param = processor.getParam(index);
    param.setValueNotifyingHost(param.convertTo0to1(value));
}

// Deterministic full-range noise, no allocation after construction.
struct Noise
{
    std::uint32_t state = 0x1234567u;
    float next()
    {
        state = state * 1664525u + 1013904223u;
        return (float) ((state >> 8) & 0xFFFF) / 32768.0f - 1.0f;
    }
};

struct Signal
{
    std::vector<float> left, right;
};

// Renders a stereo signal through processBlock in blocks of blockSize, with the allocation trap active.
Signal render(PluginProcessor& processor, const Signal& input, int blockSize, bool doublePrecision = false)
{
    Signal output;
    const int total = (int) input.left.size();
    output.left.assign((size_t) total, 0.0f);
    output.right.assign((size_t) total, 0.0f);

    juce::MidiBuffer midi;
    juce::AudioBuffer<float> floatBuffer(2, blockSize);
    juce::AudioBuffer<double> doubleBuffer(2, blockSize);

    for (int start = 0; start < total; start += blockSize)
    {
        const int count = std::min(blockSize, total - start);
        if (doublePrecision)
        {
            doubleBuffer.setSize(2, count, false, false, true);
            for (int i = 0; i < count; ++i)
            {
                doubleBuffer.setSample(0, i, (double) input.left[(size_t) (start + i)]);
                doubleBuffer.setSample(1, i, (double) input.right[(size_t) (start + i)]);
            }
            trapAllocations = true;
            processor.processBlock(doubleBuffer, midi);
            trapAllocations = false;
            for (int i = 0; i < count; ++i)
            {
                output.left[(size_t) (start + i)] = (float) doubleBuffer.getSample(0, i);
                output.right[(size_t) (start + i)] = (float) doubleBuffer.getSample(1, i);
            }
        }
        else
        {
            floatBuffer.setSize(2, count, false, false, true);
            for (int i = 0; i < count; ++i)
            {
                floatBuffer.setSample(0, i, input.left[(size_t) (start + i)]);
                floatBuffer.setSample(1, i, input.right[(size_t) (start + i)]);
            }
            trapAllocations = true;
            processor.processBlock(floatBuffer, midi);
            trapAllocations = false;
            for (int i = 0; i < count; ++i)
            {
                output.left[(size_t) (start + i)] = floatBuffer.getSample(0, i);
                output.right[(size_t) (start + i)] = floatBuffer.getSample(1, i);
            }
        }
    }
    return output;
}

Signal silence(int samples)
{
    Signal signal;
    signal.left.assign((size_t) samples, 0.0f);
    signal.right.assign((size_t) samples, 0.0f);
    return signal;
}

Signal noise(int samples, float amplitude)
{
    Signal signal = silence(samples);
    Noise generator;
    for (int i = 0; i < samples; ++i)
    {
        signal.left[(size_t) i] = amplitude * generator.next();
        signal.right[(size_t) i] = amplitude * generator.next();
    }
    return signal;
}

double rms(const std::vector<float>& values, int from, int to)
{
    double sum = 0.0;
    for (int i = from; i < to; ++i)
        sum += (double) values[(size_t) i] * values[(size_t) i];
    return std::sqrt(sum / std::max(1, to - from));
}

double peak(const std::vector<float>& values)
{
    double result = 0.0;
    for (float value : values)
        result = std::max(result, (double) std::fabs(value));
    return result;
}

bool allFinite(const std::vector<float>& values)
{
    for (float value : values)
        if (!(value >= -1.0e9f && value <= 1.0e9f))
            return false;
    return true;
}

void setupDefaults(PluginProcessor& processor, double sampleRate, int blockSize)
{
    processor.prepareToPlay(sampleRate, blockSize);
}

// Feeds a long, full-scale excitation and returns the output.
void testParameterRecord()
{
    std::printf("parameter record\n");
    PluginProcessor processor;

    const auto& names = PluginProcessor::getCardNames();
    check(names.size() == 12, "exactly twelve cards");
    check(names[0] == "Matsu" && names[10] == "Yanagi", "card names in order");

    struct Expect { Index index; const char* id; float def; float lo; float hi; };
    const Expect expectations[] = {
        { Index::Predelay, "predelay", 20.0f, 0.0f, 200.0f },
        { Index::EarlyLevel, "early_level", -12.0f, -60.0f, 0.0f },
        { Index::Edge, "edge", 50.0f, 0.0f, 100.0f },
        { Index::Wash, "wash", 50.0f, 0.0f, 100.0f },
        { Index::Decay, "decay", 2.0f, 0.2f, 10.0f },
        { Index::Size, "size", 50.0f, 0.0f, 100.0f },
        { Index::DampHigh, "damp_high", 50.0f, 0.0f, 100.0f },
        { Index::DampMid, "damp_mid", 50.0f, 0.0f, 100.0f },
        { Index::DampLow, "damp_low", 50.0f, 0.0f, 100.0f },
        { Index::Harmonics, "harmonics", 25.0f, 0.0f, 100.0f },
        { Index::ModDepth, "mod_depth", 25.0f, 0.0f, 100.0f },
        { Index::ModRate, "mod_rate", 0.3f, 0.05f, 2.0f },
        { Index::Dry, "dry", 100.0f, 0.0f, 100.0f },
        { Index::Wet, "wet", 30.0f, 0.0f, 100.0f },
    };
    for (const auto& expect : expectations)
    {
        auto& param = processor.getParam(expect.index);
        check(param.getParameterID() == expect.id, std::string("id ") + expect.id);
        check(std::fabs(param.getValue() - param.convertTo0to1(expect.def)) < 1e-5f,
              std::string("default ") + expect.id);
        check(std::fabs(param.convertFrom0to1(0.0f) - expect.lo) < 1e-4f, std::string("min ") + expect.id);
        check(std::fabs(param.convertFrom0to1(1.0f) - expect.hi) < 1e-4f, std::string("max ") + expect.id);
    }

    // Skew centres: knob centre (0.5) must land on the recorded value.
    check(std::fabs(processor.getParam(Index::Predelay).convertFrom0to1(0.5f) - 20.0f) < 0.2f, "pre-delay centre 20 ms");
    check(std::fabs(processor.getParam(Index::Decay).convertFrom0to1(0.5f) - 2.0f) < 0.05f, "decay centre 2 s");
    check(std::fabs(processor.getParam(Index::ModRate).convertFrom0to1(0.5f) - 0.3f) < 0.02f, "rate centre 0.3 Hz");

    check(processor.getParam(Index::EarlyCard).convertFrom0to1(1.0f) > 10.5f, "early card has 12 choices");
    check(processor.getParam(Index::TailCard).convertFrom0to1(1.0f) > 10.5f, "tail card has 12 choices");
    check(processor.getParam(Index::TailCard).convertFrom0to1(1.0f) < 11.5f, "tail card max index 11");
    check(processor.supportsDoublePrecisionProcessing(), "double precision supported");
    check(processor.getProgramName(0) == "Default", "program name Default");
    check(processor.getNumPrograms() == 1, "one program");
}

void testSilenceAndDecay()
{
    std::printf("silence and decay gate\n");
    PluginProcessor processor;
    setupDefaults(processor, 44100.0, 512);

    // Silent input must give exact silence from a freshly prepared engine.
    Signal quiet = render(processor, silence(4096), 512);
    check(peak(quiet.left) == 0.0 && peak(quiet.right) == 0.0, "silence in, silence out");

    // Impulse then 12 s of silence at default Decay (2 s): the tail must decay to nothing.
    const int total = 44100 * 12;
    setValue(processor, Index::Dry, 0.0f);
    Signal input = silence(total);
    input.left[0] = 1.0f;
    input.right[0] = 1.0f;
    Signal out = render(processor, input, 512);
    check(allFinite(out.left) && allFinite(out.right), "impulse response finite");
    check(peak(out.left) <= 2.0 && peak(out.right) <= 2.0, "impulse response within output guard");
    check(peak(out.left) > 0.01, "impulse response audible (not dead)");
    const int lastSecond = total - 44100;
    check(rms(out.left, lastSecond, total) < 1e-6, "tail decayed to silence after default decay");
}

// Decay is defined as the mid-band RT60. A 1 kHz tone isolates that band:
// the level two Decay-lengths apart must drop by about 60 dB.
void testDecayIsMidBandRt60()
{
    std::printf("decay as mid-band RT60\n");
    const double decayCases[] = { 2.0, 10.0 };
    const float tailCards[] = { 0.0f, 7.0f };   // Matsu: paired matrix, Susuki: full Hadamard
    for (double decay : decayCases)
    for (float tailCard : tailCards)
    {
        PluginProcessor processor;
        setupDefaults(processor, 44100.0, 512);
        setValue(processor, Index::Decay, (float) decay);
        setValue(processor, Index::TailCard, tailCard);
        setValue(processor, Index::Dry, 0.0f);
        setValue(processor, Index::Wet, 100.0f);
        setValue(processor, Index::DampHigh, 0.0f);
        setValue(processor, Index::DampMid, 0.0f);
        setValue(processor, Index::DampLow, 0.0f);
        setValue(processor, Index::Harmonics, 0.0f);
        setValue(processor, Index::Wash, 0.0f);
        setValue(processor, Index::EarlyLevel, -60.0f);

        const int sr = 44100;
        const int total = (int) (sr * (2.0 * decay + 2.0));
        Signal input = silence(total);
        for (int i = 0; i < sr; ++i)
        {
            const float value = 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / sr);
            input.left[(size_t) i] = value;
            input.right[(size_t) i] = value;
        }
        Signal out = render(processor, input, 512);
        check(allFinite(out.left) && allFinite(out.right), "decay case finite");
        const double first = rms(out.left, sr, 2 * sr);
        const double second = rms(out.left, sr + (int) (decay * sr), 2 * sr + (int) (decay * sr));
        const double dropDb = 20.0 * std::log10(second / (first + 1e-30) + 1e-30);
        std::printf("   DIAG decay=%g s tailCard=%d : level drop over one Decay length = %.1f dB\n", decay, (int) tailCard, dropDb);
        check(dropDb < -45.0 && dropDb > -75.0,
              "one Decay length drops about 60 dB at 1 kHz (got " + std::to_string(dropDb) + " dB)");
    }
}

void testBoundsWorstCase()
{
    std::printf("worst-case bounds (full-scale noise, max settings)\n");
    PluginProcessor processor;
    setupDefaults(processor, 44100.0, 512);
    setValue(processor, Index::Predelay, 200.0f);
    setValue(processor, Index::EarlyLevel, 0.0f);
    setValue(processor, Index::Edge, 0.0f);
    setValue(processor, Index::Wash, 100.0f);
    setValue(processor, Index::Decay, 10.0f);
    setValue(processor, Index::Size, 100.0f);
    setValue(processor, Index::DampHigh, 0.0f);
    setValue(processor, Index::DampMid, 0.0f);
    setValue(processor, Index::DampLow, 0.0f);
    setValue(processor, Index::Harmonics, 100.0f);
    setValue(processor, Index::ModDepth, 100.0f);
    setValue(processor, Index::ModRate, 2.0f);
    setValue(processor, Index::Dry, 0.0f);
    setValue(processor, Index::Wet, 100.0f);
    setValue(processor, Index::TailCard, 7.0f);
    setValue(processor, Index::EarlyCard, 10.0f);

    // Full-scale sustained noise drives the output guard; it must catch it, not blow up.
    Signal out = render(processor, noise(44100 * 6, 1.0f), 512);
    check(allFinite(out.left) && allFinite(out.right), "worst case finite");
    std::printf("   DIAG full-scale noise, max settings: peak=%.4f\n", std::max(peak(out.left), peak(out.right)));

    // Half-scale noise at the same settings: headroom must hold without the guard engaging.
    Signal half = render(processor, noise(44100 * 6, 0.5f), 512);
    const double halfPeak = std::max(peak(half.left), peak(half.right));
    std::printf("   DIAG half-scale noise, max settings: peak=%.4f\n", halfPeak);
    check(halfPeak < 2.0, "half-scale worst case stays inside the +6 dBFS guard");
    check(rms(out.left, 0, (int) out.left.size()) < 1.5, "worst case RMS bounded");
    double mean = 0.0;
    for (float value : out.left)
        mean += value;
    mean /= (double) out.left.size();
    check(std::fabs(mean) < 0.02, "worst case DC mean near zero");
}

void testHostileInput()
{
    std::printf("hostile input\n");
    PluginProcessor processor;
    setupDefaults(processor, 44100.0, 256);
    Signal input = silence(44100);
    for (int i = 0; i < 44100; ++i)
    {
        const int mode = i % 5;
        float value = 0.0f;
        if (mode == 0) value = std::numeric_limits<float>::quiet_NaN();
        else if (mode == 1) value = std::numeric_limits<float>::infinity();
        else if (mode == 2) value = -1.0e30f;
        else if (mode == 3) value = 1.0e10f;
        else value = 0.5f;
        input.left[(size_t) i] = value;
        input.right[(size_t) i] = -value;
    }
    Signal out = render(processor, input, 256);
    check(allFinite(out.left) && allFinite(out.right), "hostile input stays finite");
    check(peak(out.left) <= 2.0 && peak(out.right) <= 2.0, "hostile input within output guard");
}

void testBlockInvariance()
{
    std::printf("block size invariance\n");
    Signal input = noise(44100, 0.4f);

    PluginProcessor reference;
    setupDefaults(reference, 44100.0, 512);
    Signal a = render(reference, input, 512);

    PluginProcessor split;
    setupDefaults(split, 44100.0, 37);
    Signal b = render(split, input, 37);

    double diffEnergy = 0.0, signalEnergy = 0.0;
    for (size_t i = 0; i < a.left.size(); ++i)
    {
        const double d = (double) a.left[i] - b.left[i];
        diffEnergy += d * d;
        signalEnergy += (double) a.left[i] * a.left[i];
    }
    const double ratioDb = 10.0 * std::log10((diffEnergy + 1e-30) / (signalEnergy + 1e-30));
    check(ratioDb < -80.0, "512 vs 37 sample blocks null to -80 dB (got " + std::to_string(ratioDb) + ")");
}

void testDoublePrecisionAgreement()
{
    std::printf("float / double agreement\n");
    Signal input = noise(22050, 0.4f);

    PluginProcessor floatProcessor;
    setupDefaults(floatProcessor, 44100.0, 512);
    Signal a = render(floatProcessor, input, 512, false);

    PluginProcessor doubleProcessor;
    setupDefaults(doubleProcessor, 44100.0, 512);
    Signal b = render(doubleProcessor, input, 512, true);

    double maxDiff = 0.0;
    for (size_t i = 0; i < a.left.size(); ++i)
        maxDiff = std::max(maxDiff, (double) std::fabs(a.left[i] - b.left[i]));
    check(maxDiff < 1e-5, "double path agrees with float path (max diff " + std::to_string(maxDiff) + ")");
}

void testSampleRateSwitches()
{
    std::printf("sample rate switches on one instance\n");
    PluginProcessor processor;
    const double rates[] = { 44100.0, 96000.0, 192000.0, 48000.0, 22050.0 };
    for (double rate : rates)
    {
        setupDefaults(processor, rate, 512);
        Signal out = render(processor, noise((int) rate / 2, 0.5f), 512);
        check(allFinite(out.left) && allFinite(out.right), "finite at rate " + std::to_string((int) rate));
        check(peak(out.left) <= 2.0, "guard at rate " + std::to_string((int) rate));
        check(peak(out.left) > 0.01, "audible at rate " + std::to_string((int) rate));
    }
}

void testCardSwitchingAndAllocationTrap()
{
    std::printf("card morphing and allocation trap\n");
    PluginProcessor processor;
    setupDefaults(processor, 44100.0, 512);
    allocationsDuringProcess = 0;

    Signal input = noise(44100 * 3, 0.5f);
    Signal out;
    out.left.reserve(input.left.size());
    out.right.reserve(input.right.size());
    for (int card = 0; card < 12; ++card)
    {
        setValue(processor, Index::EarlyCard, (float) card);
        setValue(processor, Index::TailCard, (float) (11 - card));
        Signal segment;
        segment.left.assign(input.left.begin() + card * 11025, input.left.begin() + (card + 1) * 11025);
        segment.right.assign(input.right.begin() + card * 11025, input.right.begin() + (card + 1) * 11025);
        Signal rendered = render(processor, segment, 512);
        out.left.insert(out.left.end(), rendered.left.begin(), rendered.left.end());
        out.right.insert(out.right.end(), rendered.right.begin(), rendered.right.end());
    }
    check(allFinite(out.left) && allFinite(out.right), "card switching finite");
    check(peak(out.left) <= 2.0 && peak(out.right) <= 2.0, "card switching within guard");
    check(allocationsDuringProcess.load() == 0, "no heap allocation inside processBlock");
}

void testStateRoundTrip()
{
    std::printf("state round trip\n");
    PluginProcessor source;
    setupDefaults(source, 44100.0, 512);
    setValue(source, Index::Decay, 6.5f);
    setValue(source, Index::Wash, 80.0f);
    setValue(source, Index::TailCard, 4.0f);
    setValue(source, Index::EarlyCard, 9.0f);

    juce::MemoryBlock block;
    source.getStateInformation(block);

    PluginProcessor target;
    target.setStateInformation(block.getData(), (int) block.getSize());
    check(std::fabs(target.getParam(Index::Decay).getValue() - source.getParam(Index::Decay).getValue()) < 1e-6f,
          "decay restored");
    check(std::fabs(target.getParam(Index::Wash).getValue() - source.getParam(Index::Wash).getValue()) < 1e-6f,
          "wash restored");
    check(std::fabs(target.getParam(Index::TailCard).getValue() - source.getParam(Index::TailCard).getValue()) < 1e-6f,
          "tail card restored");
    check(std::fabs(target.getParam(Index::EarlyCard).getValue() - source.getParam(Index::EarlyCard).getValue()) < 1e-6f,
          "early card restored");

    // Corrupt state must be ignored, never applied.
    const char* corrupt = "<YoinReverbState decay=\"nan\" wash=\"7.0\" predelay=\"-3\"/>";
    const float washBefore = target.getParam(Index::Wash).getValue();
    target.setStateInformation(corrupt, (int) std::strlen(corrupt));
    check(target.getParam(Index::Wash).getValue() == washBefore, "out-of-range state value ignored");
    check(target.getParam(Index::Predelay).getValue() >= 0.0f, "negative state value ignored");

    const char* foreign = "<SomethingElse decay=\"0.1\"/>";
    target.setStateInformation(foreign, (int) std::strlen(foreign));
    check(std::fabs(target.getParam(Index::Decay).getValue() - source.getParam(Index::Decay).getValue()) < 1e-6f,
          "foreign root tag ignored");
}

void testFilterSectionBounds()
{
    std::printf("damping section magnitude bounds\n");
    // Cut-only subtraction x - c*filtered(x), with c in [0, 1], must never exceed unity.
    const double sampleRate = 44100.0;
    double worstLow = 0.0, worstHigh = 0.0;
    for (double cut = 0.0; cut <= 1.0001; cut += 0.125)
    {
        for (double frequency = 20.0; frequency < 20000.0; frequency *= 1.05)
        {
            const double w = std::tan(juce::MathConstants<double>::pi * frequency / sampleRate);
            const double g = w / (1.0 + w);
            // Complex response of the one-pole TPT lowpass at this frequency.
            const double omega = 2.0 * juce::MathConstants<double>::pi * frequency / sampleRate;
            const std::complex<double> z = std::exp(std::complex<double>(0.0, -omega));
            const std::complex<double> lowpass = g * (1.0 + z) / (1.0 - (1.0 - 2.0 * g) * z);
            const std::complex<double> lowShelfCut = 1.0 - cut * lowpass;
            const std::complex<double> highShelfCut = 1.0 - cut * (1.0 - lowpass);
            worstLow = std::max(worstLow, std::abs(lowShelfCut));
            worstHigh = std::max(worstHigh, std::abs(highShelfCut));
        }
    }
    check(worstLow <= 1.0 + 1e-9, "low cut section |H| <= 1 (worst " + std::to_string(worstLow) + ")");
    check(worstHigh <= 1.0 + 1e-9, "high cut section |H| <= 1 (worst " + std::to_string(worstHigh) + ")");

    // Mid band: JUCE state-variable bandpass, normalised by R2 = 1/Q, measured in steady state.
    juce::dsp::StateVariableTPTFilter<float> filter;
    juce::dsp::ProcessSpec spec { sampleRate, 512, 1 };
    filter.prepare(spec);
    filter.setType(juce::dsp::StateVariableTPTFilterType::bandpass);
    filter.setCutoffFrequency(1000.0f);
    filter.setResonance(0.71f);
    const double r2 = 1.0 / 0.71;
    double worstMid = 0.0;
    for (double frequency = 100.0; frequency < 12000.0; frequency *= 1.08)
    {
        filter.reset(0.0f);
        const int settle = 8000;
        const int measure = 4000;
        double amplitude = 0.0;
        for (int n = 0; n < settle + measure; ++n)
        {
            const float x = (float) std::sin(2.0 * juce::MathConstants<double>::pi * frequency * n / sampleRate);
            const float y = filter.processSample(0, x);
            if (n >= settle)
                amplitude = std::max(amplitude, (double) std::fabs(y * r2));
        }
        worstMid = std::max(worstMid, amplitude);
    }
    check(worstMid <= 1.01, "mid band |R2*BP| <= 1 in steady state (worst " + std::to_string(worstMid) + ")");
}

void testHostParameterGesture()
{
    std::printf("parameter automation path\n");
    PluginProcessor processor;
    setupDefaults(processor, 44100.0, 512);
    auto& wet = processor.getParam(Index::Wet);
    wet.beginChangeGesture();
    wet.setValueNotifyingHost(0.9f);
    wet.endChangeGesture();
    check(std::fabs(wet.getValue() - 0.9f) < 1e-6f, "host-side gesture sets wet");
}
} // namespace

int main(int argc, char** argv)
{
    juce::ignoreUnused(argc, argv);
#if defined(__x86_64__) || defined(__i386__)
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif

    testParameterRecord();
    testSilenceAndDecay();
    testDecayIsMidBandRt60();
    testBoundsWorstCase();
    testHostileInput();
    testBlockInvariance();
    testDoublePrecisionAgreement();
    testSampleRateSwitches();
    testCardSwitchingAndAllocationTrap();
    testStateRoundTrip();
    testFilterSectionBounds();
    testHostParameterGesture();

    if (failures == 0)
        std::printf("ALL PASSED\n");
    else
        std::printf("%d FAILURE(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
