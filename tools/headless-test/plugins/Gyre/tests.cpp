// Headless test suite for Gyre (barber-pole frequency shifter).
//
// Drives the real PluginProcessor through a simulated VST3 host: parameter
// automation, state reload, bus/rate/block churn, hostile input, and a
// David-vs-Goliath block-size invariance check. Frequency-accurate tests verify
// the single-sideband shift itself (a 1 kHz sine shifted by +100 Hz must come
// out at 1.1 kHz with the 900 Hz sideband >= 30 dB down), which is the direct
// measurement of the quadrature network's accuracy.
//
// Safety assertions mirror docs/audio-safety.md: finite bounded output at every
// endpoint, the +/-2.0 final guard, DC/subsonic suppression, decay to silence
// after excitation, and zero allocations inside processBlock.

#include "PluginProcessor.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kAmp = 0.5;

int failures = 0;
int checks = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void note(const std::string& message)
{
    std::printf("  [note] %s\n", message.c_str());
}

void check(bool condition, const std::string& message)
{
    ++checks;
    if (!condition)
        fail(message);
}

std::string num(double value, int digits = 3)
{
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", digits, value);
    return buffer;
}

// ---------------------------------------------------------------------------
// Allocation trap

std::atomic<bool> trapArmed { false };
std::atomic<int> trapAllocations { 0 };

// ---------------------------------------------------------------------------
// Host mock

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    int channels = 2;

    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;

    Host()
    {
        indexParams();
    }

    void indexParams()
    {
        params.clear();
        byId.clear();
        for (auto* p : proc.getParameters())
        {
            params.push_back(p);
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[withId->paramID.toStdString()] = p;
        }
    }

    juce::AudioProcessorParameter* find(const std::string& id) const
    {
        const auto it = byId.find(id);
        return it == byId.end() ? nullptr : it->second;
    }

    juce::NormalisableRange<float> rangeOf(const std::string& id) const
    {
        auto* parameter = find(id);
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter))
            return ranged->getNormalisableRange();
        return {};
    }

    void setNorm(const std::string& id, float value)
    {
        auto* parameter = find(id);
        if (parameter == nullptr)
        {
            fail("unknown parameter id " + id);
            return;
        }
        parameter->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    void setValue(const std::string& id, float value)
    {
        const auto range = rangeOf(id);
        setNorm(id, range.convertTo0to1(juce::jlimit(range.start, range.end, value)));
    }

    float norm(const std::string& id) const
    {
        auto* parameter = find(id);
        if (parameter == nullptr)
            return -1.0f;
        const auto* base = static_cast<const juce::AudioProcessorParameter*>(parameter);
        return base->getValue();
    }

    float actual(const std::string& id) const
    {
        return rangeOf(id).convertFrom0to1(norm(id));
    }

    std::string text(const std::string& id) const
    {
        auto* parameter = find(id);
        const auto* base = static_cast<const juce::AudioProcessorParameter*>(parameter);
        return base->getText(base->getValue(), 64).toStdString();
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    // Dry/wet probe: defaults, fully wet, static +120 Hz shift, no echo.
    void setShiftProbe()
    {
        setAllDefaults();
        setValue("depth", 0.0f);
        setValue("spread", 0.0f);
        setValue("feedback", 0.0f);
        setValue("mix", 100.0f);
        setValue("output", 0.0f);
        setValue("shift", 120.0f);
    }

    bool configure(double sampleRate, int block, int numChannels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        channels = numChannels;

        auto layout = proc.getBusesLayout();
        const auto set = numChannels == 1 ? juce::AudioChannelSet::mono()
                                          : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        return ok;
    }
};

// ---------------------------------------------------------------------------
// Signal helpers

std::vector<double> makeSine(double frequency, double amplitude, double sampleRate, size_t samples)
{
    std::vector<double> out(samples);
    for (size_t i = 0; i < samples; ++i)
        out[i] = amplitude * std::sin(kTwoPi * frequency * (double) i / sampleRate);
    return out;
}

std::vector<double> makeNoise(double amplitude, size_t samples, std::uint32_t seed)
{
    std::vector<double> out(samples);
    std::uint32_t state = seed | 1u;
    for (size_t i = 0; i < samples; ++i)
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const double white = (double) state / 2147483648.0 - 1.0;
        out[i] = amplitude * white;
    }
    return out;
}

double rmsOf(const std::vector<double>& x, size_t begin = 0, size_t end = 0)
{
    if (end == 0 || end > x.size())
        end = x.size();
    if (end <= begin)
        return 0.0;
    double sum = 0.0;
    for (size_t i = begin; i < end; ++i)
        sum += x[i] * x[i];
    return std::sqrt(sum / (double) (end - begin));
}

double peakOf(const std::vector<double>& x, size_t begin = 0, size_t end = 0)
{
    if (end == 0 || end > x.size())
        end = x.size();
    double peak = 0.0;
    for (size_t i = begin; i < end; ++i)
        peak = std::max(peak, std::fabs(x[i]));
    return peak;
}

double meanOf(const std::vector<double>& x, size_t begin = 0, size_t end = 0)
{
    if (end == 0 || end > x.size())
        end = x.size();
    if (end <= begin)
        return 0.0;
    double sum = 0.0;
    for (size_t i = begin; i < end; ++i)
        sum += x[i];
    return sum / (double) (end - begin);
}

// Hann-windowed single-bin DFT: returns the estimated amplitude of a sinusoid
// at the given frequency over [begin, end).
double toneMagnitude(const std::vector<double>& x, double frequency, double sampleRate,
                     size_t begin, size_t end)
{
    if (end > x.size())
        end = x.size();
    if (end <= begin + 16)
        return 0.0;

    const size_t n = end - begin;
    double real = 0.0;
    double imaginary = 0.0;
    double windowSum = 0.0;

    for (size_t i = 0; i < n; ++i)
    {
        const double window = 0.5 - 0.5 * std::cos(kTwoPi * (double) i / (double) (n - 1));
        const double phase = kTwoPi * frequency * (double) (begin + i) / sampleRate;
        real += window * x[begin + i] * std::cos(phase);
        imaginary += window * x[begin + i] * std::sin(phase);
        windowSum += window;
    }

    return 2.0 * std::sqrt(real * real + imaginary * imaginary) / windowSum;
}

template <typename SampleType = float>
std::vector<double> renderSignal(Host& host, const std::vector<double>& input, int blockSize,
                                 int outputChannel = 0)
{
    const size_t total = input.size();
    std::vector<double> out(total, 0.0);
    juce::MidiBuffer midi;

    size_t position = 0;
    while (position < total)
    {
        const int n = (int) std::min((size_t) blockSize, total - position);
        juce::AudioBuffer<SampleType> buffer(host.channels, n);
        for (int channel = 0; channel < host.channels; ++channel)
            for (int i = 0; i < n; ++i)
                buffer.setSample(channel, i, (SampleType) input[position + (size_t) i]);

        host.proc.processBlock(buffer, midi);

        for (int i = 0; i < n; ++i)
            out[position + (size_t) i] = (double) buffer.getSample(outputChannel, i);

        position += (size_t) n;
    }

    return out;
}

template <typename SampleType = float>
std::array<std::vector<double>, 2> renderStereo(Host& host, const std::vector<double>& left,
                                               const std::vector<double>& right, int blockSize)
{
    const size_t total = left.size();
    std::array<std::vector<double>, 2> out { std::vector<double>(total, 0.0),
                                             std::vector<double>(total, 0.0) };
    juce::MidiBuffer midi;

    size_t position = 0;
    while (position < total)
    {
        const int n = (int) std::min((size_t) blockSize, total - position);
        juce::AudioBuffer<SampleType> buffer(host.channels, n);
        for (int channel = 0; channel < host.channels; ++channel)
        {
            const auto& source = channel == 0 ? left : right;
            for (int i = 0; i < n; ++i)
                buffer.setSample(channel, i, (SampleType) source[position + (size_t) i]);
        }

        host.proc.processBlock(buffer, midi);

        for (int i = 0; i < n; ++i)
            for (int channel = 0; channel < host.channels; ++channel)
                out[(size_t) channel][position + (size_t) i] = (double) buffer.getSample(channel, i);

        position += (size_t) n;
    }

    return out;
}

// ---------------------------------------------------------------------------
// Parameter record

void testParameterRecord()
{
    std::printf("[test] parameter record: ids, ranges, defaults, skew centres, text\n");
    Host host;

    const std::string ids[] { "shift", "motion", "depth", "spread", "delay", "feedback", "mix", "output" };
    check(host.params.size() == (size_t) 8, "expected exactly 8 parameters, found " + std::to_string(host.params.size()));

    for (const auto& id : ids)
        check(host.find(id) != nullptr, "missing parameter id " + id);

    struct Expected { const char* id; float minimum; float maximum; float defaultValue; };
    const Expected expected[] {
        { "shift", -2000.0f, 2000.0f, 120.0f },
        { "motion", 0.02f, 5.0f, 0.18f },
        { "depth", 0.0f, 100.0f, 35.0f },
        { "spread", 0.0f, 100.0f, 40.0f },
        { "delay", 10.0f, 2000.0f, 320.0f },
        { "feedback", 0.0f, 95.0f, 45.0f },
        { "mix", 0.0f, 100.0f, 40.0f },
        { "output", -12.0f, 12.0f, 0.0f },
    };

    for (const auto& e : expected)
    {
        const auto range = host.rangeOf(e.id);
        check(std::abs(range.start - e.minimum) < 1.0e-4f, std::string(e.id) + ": range start");
        check(std::abs(range.end - e.maximum) < 1.0e-4f, std::string(e.id) + ": range end");
        check(std::abs(host.actual(e.id) - e.defaultValue) < 1.0e-3f,
              std::string(e.id) + ": default is " + num(host.actual(e.id), 4)
                  + ", record says " + num(e.defaultValue, 4));
    }

    // Skew centres: the raw value at half knob travel (DSP_RULES section 7).
    check(std::abs(host.rangeOf("motion").convertFrom0to1(0.5f) - 0.5f) < 1.0e-4f,
          "motion skew centre must be 0.5 Hz");
    check(std::abs(host.rangeOf("delay").convertFrom0to1(0.5f) - 400.0f) < 1.0e-2f,
          "delay skew centre must be 400 ms");
    check(std::abs(host.rangeOf("shift").convertFrom0to1(0.5f)) < 1.0e-4f,
          "shift must be linear with 0 Hz at half travel");

    note("motion knob: 0.25->" + num(host.rangeOf("motion").convertFrom0to1(0.25f), 3)
         + " Hz, 0.75->" + num(host.rangeOf("motion").convertFrom0to1(0.75f), 3) + " Hz");
    note("delay knob: 0.25->" + num(host.rangeOf("delay").convertFrom0to1(0.25f), 1)
         + " ms, 0.75->" + num(host.rangeOf("delay").convertFrom0to1(0.75f), 1) + " ms");

    check(host.text("shift") == "+120 Hz", "shift text should be '+120 Hz', got '" + host.text("shift") + "'");
    check(host.text("motion") == "0.180 Hz", "motion text should be '0.180 Hz', got '" + host.text("motion") + "'");
    check(host.text("delay") == "320 ms", "delay text should be '320 ms', got '" + host.text("delay") + "'");
    check(host.text("mix") == "40.0 %", "mix text should be '40.0 %', got '" + host.text("mix") + "'");
    check(host.text("output") == "0.0 dB", "output text should be '0.0 dB', got '" + host.text("output") + "'");

    host.setValue("shift", 0.0f);
    check(host.text("shift") == "0 Hz", "shift text at 0 should be '0 Hz', got '" + host.text("shift") + "'");
    host.setValue("delay", 1500.0f);
    check(host.text("delay") == "1.50 s", "delay text above 1 s should use s, got '" + host.text("delay") + "'");
    host.setValue("output", 3.0f);
    check(host.text("output") == "+3.0 dB", "positive output text should be signed, got '" + host.text("output") + "'");

    // Root tag is part of saved state (AGENTS.md section 4).
    host.setValue("mix", 77.0f);
    juce::MemoryBlock state;
    host.proc.getStateInformation(state);
    const auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), (int) state.getSize());
    check(xml != nullptr && xml->hasTagName("gyre"), "saved state root tag must be 'gyre'");
}

// ---------------------------------------------------------------------------
// The actual frequency shift

struct ShiftCase { double frequency; double shift; };

void testSingleSideband()
{
    std::printf("[test] single-sideband shift accuracy (quadrature network)\n");

    const double rates[] { 44100.0, 48000.0, 96000.0, 192000.0 };
    const ShiftCase cases[] { { 100.0, 100.0 }, { 440.0, 100.0 }, { 1000.0, 100.0 },
                              { 1000.0, -100.0 }, { 5000.0, 100.0 }, { 10000.0, -250.0 } };

    double worstRejection = 1.0e9;
    double worstGainError = 0.0;

    for (double rate : rates)
    {
        for (const auto& c : cases)
        {
            const double shifted = c.frequency + c.shift;
            if (shifted < 30.0 || shifted > 0.45 * rate)
                continue;

            Host host;
            host.configure(rate, 512);
            host.setShiftProbe();
            host.setValue("shift", (float) c.shift);
            host.proc.reset();

            const auto samples = (size_t) (rate * 1.5);
            const auto input = makeSine(c.frequency, kAmp, rate, samples);
            const auto output = renderSignal(host, input, 512);

            const size_t begin = samples / 2;
            const double wanted = toneMagnitude(output, shifted, rate, begin, samples);
            const double unwanted = toneMagnitude(output, c.frequency - c.shift, rate, begin, samples);
            const double rejection = 20.0 * std::log10((wanted + 1.0e-12) / (unwanted + 1.0e-12));
            const double gainError = 20.0 * std::log10((wanted + 1.0e-12) / kAmp);

            worstRejection = std::min(worstRejection, rejection);
            worstGainError = std::max(worstGainError, std::fabs(gainError));

            if (rejection < 30.0)
                fail("shift " + num(c.frequency, 0) + " Hz " + num(c.shift, 0) + " Hz at "
                     + num(rate, 0) + " Hz: sideband only " + num(rejection, 1) + " dB down");
            if (std::fabs(gainError) > 0.5)
                fail("shift " + num(c.frequency, 0) + " Hz at " + num(rate, 0)
                     + " Hz: unity gain violated by " + num(gainError, 2) + " dB");
        }
    }

    note("worst sideband rejection " + num(worstRejection, 1) + " dB, worst gain error "
         + num(worstGainError, 2) + " dB");
    check(worstRejection > 30.0, "quadrature rejection below 30 dB");

    // shift = 0 must preserve amplitude (allpass pair is unity magnitude).
    Host host;
    host.configure(44100.0, 512);
    host.setShiftProbe();
    host.setValue("shift", 0.0f);
    host.proc.reset();
    const auto input = makeSine(700.0, kAmp, 44100.0, 44100);
    const auto output = renderSignal(host, input, 512);
    const double level = rmsOf(output, 22050, 44100);
    check(std::fabs(20.0 * std::log10(level / (kAmp / std::sqrt(2.0)))) < 0.3,
          "shift 0 dB gain: got " + num(20.0 * std::log10(level / (kAmp / std::sqrt(2.0))), 2) + " dB");
}

void testBarberPoleSweep()
{
    std::printf("[test] barber-pole sweep: the shift must travel with the LFO\n");
    Host host;
    host.configure(44100.0, 512);
    host.setShiftProbe();
    host.setValue("shift", 0.0f);
    host.setValue("depth", 100.0f);
    host.setValue("motion", 1.0f);   // 1 Hz: quarter-period windows are 250 ms apart
    host.proc.reset();

    const auto input = makeSine(1000.0, kAmp, 44100.0, 44100 * 2);
    const auto output = renderSignal(host, input, 512);

    // Sample four windows a quarter LFO period apart and find each peak.
    const auto peakFrequency = [&](size_t begin, size_t end)
    {
        double bestFrequency = 0.0;
        double bestMagnitude = 0.0;
        for (double f = 200.0; f <= 1800.0; f += 10.0)
        {
            const double magnitude = toneMagnitude(output, f, 44100.0, begin, end);
            if (magnitude > bestMagnitude)
            {
                bestMagnitude = magnitude;
                bestFrequency = f;
            }
        }
        return bestFrequency;
    };

    const auto window = (size_t) (44100.0 * 0.2);
    const double f0 = peakFrequency(22050, 22050 + window);
    const double f1 = peakFrequency(22050 + 11025, 22050 + 11025 + window);
    const double f2 = peakFrequency(22050 + 22050, 22050 + 22050 + window);

    note("peak shift follows the LFO: " + num(f0, 0) + " Hz -> " + num(f1, 0) + " Hz -> "
         + num(f2, 0) + " Hz");

    const double travel = std::max({ f0, f1, f2 }) - std::min({ f0, f1, f2 });
    check(travel > 400.0, "barber-pole travel only " + num(travel, 0) + " Hz (expected >= 400)");
    check(peakOf(output) < 1.2, "sweep produced excessive level: " + num(peakOf(output), 3));
}

void testSpread()
{
    std::printf("[test] stereo spread law: L/R shift difference\n");
    Host host;
    host.configure(44100.0, 512);
    host.setShiftProbe();
    host.setValue("shift", 120.0f);
    host.setValue("spread", 100.0f);
    host.proc.reset();

    const auto input = makeSine(1000.0, kAmp, 44100.0, 44100);
    const auto output = renderStereo(host, input, input, 512);

    const double leftWanted = toneMagnitude(output[0], 1180.0, 44100.0, 22050, 44100);
    const double leftOther = toneMagnitude(output[0], 1060.0, 44100.0, 22050, 44100);
    const double rightWanted = toneMagnitude(output[1], 1060.0, 44100.0, 22050, 44100);
    const double rightOther = toneMagnitude(output[1], 1180.0, 44100.0, 22050, 44100);

    note("spread 100 %: L peak " + num(leftWanted, 3) + " @1180 Hz (other " + num(leftOther, 3)
         + "), R peak " + num(rightWanted, 3) + " @1060 Hz (other " + num(rightOther, 3) + ")");

    check(leftWanted > 10.0 * leftOther, "left channel does not carry the 1.5x shift");
    check(rightWanted > 10.0 * rightOther, "right channel does not carry the 0.5x shift");
}

// ---------------------------------------------------------------------------
// Echo loop

void testEchoSpacingAndDecay()
{
    std::printf("[test] echo spacing and repeat decay\n");
    Host host;
    host.configure(44100.0, 512);
    host.setAllDefaults();
    host.setValue("shift", 0.0f);
    host.setValue("depth", 0.0f);
    host.setValue("spread", 0.0f);
    host.setValue("delay", 100.0f);
    host.setValue("feedback", 60.0f);
    host.setValue("mix", 100.0f);
    host.setValue("output", 0.0f);
    host.proc.reset();

    const size_t total = (size_t) (44100 * 1.2);
    std::vector<double> input(total, 0.0);
    const auto burst = makeSine(500.0, 0.4, 44100.0, (size_t) (44100 * 0.02));
    for (size_t i = 0; i < burst.size(); ++i)
        input[i] = burst[i];

    const auto output = renderSignal(host, input, 512);

    const auto levelAround = [&](double centreMs)
    {
        const size_t centre = (size_t) (44100.0 * centreMs / 1000.0);
        const size_t half = (size_t) (44100.0 * 0.02);
        const size_t begin = centre > half ? centre - half : 0;
        return rmsOf(output, begin, std::min(output.size(), centre + half));
    };

    const double first = levelAround(5.0);
    const double second = levelAround(105.0);
    const double third = levelAround(205.0);
    const double fourth = levelAround(305.0);
    const double quiet = levelAround(600.0);

    note("repeat levels: " + num(first, 4) + " -> " + num(second, 4) + " -> " + num(third, 4)
         + " -> " + num(fourth, 4) + " (600 ms: " + num(quiet, 5) + ")");

    check(first > 1.0e-3, "dry-first echo region silent");
    check(second < 0.9 * first, "repeat at 100 ms did not decay");
    check(third < second && fourth < third, "repeat train is not decaying");
    check(quiet < 0.2 * first, "echo did not decay after 600 ms");

    // The repeat must sit at the requested delay time, not at whatever the
    // implementation happened to use.
    const auto energyAt = [&](double centreMs, double widthMs)
    {
        const size_t centre = (size_t) (44100.0 * centreMs / 1000.0);
        const size_t half = (size_t) (44100.0 * widthMs / 1000.0);
        const size_t begin = centre > half ? centre - half : 0;
        return rmsOf(output, begin, std::min(output.size(), centre + half));
    };
    check(energyAt(105.0, 30.0) > energyAt(160.0, 30.0) * 2.0,
          "echo repeat is not centred at the 100 ms delay setting");
}

void testDecayToSilence()
{
    std::printf("[test] decay gate: max feedback must still fall to silence\n");
    Host host;
    host.configure(44100.0, 512);
    host.setAllDefaults();
    host.setValue("shift", 0.0f);
    host.setValue("depth", 0.0f);
    host.setValue("spread", 0.0f);
    host.setValue("delay", 50.0f);
    host.setValue("feedback", 95.0f);
    host.setValue("mix", 100.0f);
    host.setValue("output", 0.0f);
    host.proc.reset();

    const size_t excitation = (size_t) (44100 * 0.1);
    const size_t total = (size_t) (44100 * 12.0);
    std::vector<double> input(total, 0.0);
    const auto noise = makeNoise(0.3, excitation, 0x1234u);
    for (size_t i = 0; i < excitation; ++i)
        input[i] = noise[i];

    const auto output = renderSignal(host, input, 512);

    const double early = rmsOf(output, 0, (size_t) (44100 * 0.2));
    const double late = rmsOf(output, (size_t) (44100 * 11.0), total);
    note("decay: early " + num(early, 4) + " -> 11-12 s " + num(late, 7));

    check(late < early * 1.0e-3, "tail at 95 % feedback did not decay (late/early "
                                 + num(late / (early + 1.0e-12), 6) + ")");
    check(late < 2.0e-3, "tail still audible at -54 dBFS after 11 s");

    // No plateau: successive late windows must shrink, never hover.
    double previous = 1.0e9;
    bool monotone = true;
    for (int k = 0; k < 6; ++k)
    {
        const size_t begin = (size_t) (44100.0 * (6.0 + 0.5 * k));
        const double level = rmsOf(output, begin, begin + (size_t) (44100 * 0.25));
        if (!(level <= previous * 1.01 + 1.0e-9))
            monotone = false;
        previous = level;
    }
    check(monotone, "feedback loop plateaued instead of decaying");
}

// ---------------------------------------------------------------------------
// Safety

void testSafetyGuardAndEndpoints()
{
    std::printf("[test] final +/-2 guard, endpoint boundedness, DC/subsonic\n");

    // Guard: mix 0 % is an exact dry path, so the guard is the only thing
    // between the input and the output.
    Host guard;
    guard.configure(44100.0, 512);
    guard.setAllDefaults();
    guard.setValue("mix", 0.0f);
    guard.setValue("output", 0.0f);
    guard.proc.reset();

    const auto runConstant = [&](float level, bool useDouble)
    {
        juce::AudioBuffer<float> floatBuffer(2, 256);
        juce::AudioBuffer<double> doubleBuffer(2, 256);
        for (int i = 0; i < 256; ++i)
        {
            floatBuffer.setSample(0, i, level);
            floatBuffer.setSample(1, i, -level);
            doubleBuffer.setSample(0, i, (double) level);
            doubleBuffer.setSample(1, i, (double) -level);
        }
        juce::MidiBuffer midi;
        if (useDouble)
            guard.proc.processBlock(doubleBuffer, midi);
        else
            guard.proc.processBlock(floatBuffer, midi);
        return useDouble ? (float) doubleBuffer.getSample(0, 200) : floatBuffer.getSample(0, 200);
    };

    for (bool useDouble : { false, true })
    {
        const float unity = runConstant(1.5f, useDouble);
        check(std::fabs(unity - 1.5f) < 1.0e-3f, "signal below the guard was altered: "
              + num(unity, 4) + " (expected 1.5)");
        const float clamped = runConstant(3.0f, useDouble);
        check(std::fabs(clamped - 2.0f) < 1.0e-6f, "final +/-2 guard missing: got " + num(clamped, 4));
    }

    // Endpoint fuzz: every parameter at min / max / default, plus all-max, with
    // a hot but realistic signal. Everything must stay finite and inside the
    // guard, and must keep rendering (no dead parameter combination).
    struct Case { std::string name; std::function<void(Host&)> setup; };
    std::vector<Case> cases;
    for (const auto& id : { "shift", "motion", "depth", "spread", "delay", "feedback", "mix", "output" })
    {
        for (float extreme : { 0.0f, 1.0f })
        {
            const std::string idCopy = id;
            cases.push_back({ idCopy, [idCopy, extreme](Host& h) { h.setNorm(idCopy, extreme); } });
        }
    }
    cases.push_back({ "all-max", [](Host& h) { for (auto* p : h.params) p->setValueNotifyingHost(1.0f); } });
    cases.push_back({ "all-min", [](Host& h) { for (auto* p : h.params) p->setValueNotifyingHost(0.0f); } });

    for (const auto& c : cases)
    {
        Host host;
        host.configure(44100.0, 256);
        host.setAllDefaults();
        c.setup(host);
        host.proc.reset();

        const auto input = makeNoise(0.25, (size_t) (44100 * 1.0), 0xbeefu);
        const auto output = renderSignal(host, input, 256);
        const double peak = peakOf(output);
        const double level = rmsOf(output, output.size() / 2, output.size());

        if (!std::isfinite(level) || !std::isfinite(peak))
            fail(std::string("endpoint ") + c.name + ": non-finite output");
        if (peak > 2.0 + 1.0e-6)
            fail(std::string("endpoint ") + c.name + ": peak " + num(peak, 4) + " exceeds guard");
        if (level < 1.0e-6)
            fail(std::string("endpoint ") + c.name + ": output died");

        if (c.name == "all-max" || c.name == "all-min")
            note(std::string("endpoint ") + c.name + ": peak " + num(peak, 4) + ", RMS "
                 + num(level, 4));
    }

    // DC and subsonic: a 100 Hz tone with a -100 Hz shift lands on DC and must
    // be removed by the wet high-pass, not left as a rumble plateau.
    Host dcHost;
    dcHost.configure(44100.0, 512);
    dcHost.setShiftProbe();
    dcHost.setValue("shift", -100.0f);
    dcHost.proc.reset();
    const auto dcInput = makeSine(100.0, kAmp, 44100.0, 44100);
    const auto dcOutput = renderSignal(dcHost, dcInput, 512);
    const double dcMean = std::fabs(meanOf(dcOutput, 22050, 44100));
    const double dcLevel = rmsOf(dcOutput, 22050, 44100);
    note("shift -100 Hz on 100 Hz: mean DC " + num(dcMean, 6) + ", RMS " + num(dcLevel, 6));
    check(dcMean < 1.0e-3, "DC offset escaped the wet high-pass: " + num(dcMean, 5));
    check(dcLevel < 0.01, "subsonic content escaped the wet high-pass: RMS " + num(dcLevel, 5));

    // DC input through the wet path.
    Host dcStep;
    dcStep.configure(44100.0, 512);
    dcStep.setShiftProbe();
    dcStep.setValue("shift", 0.0f);
    dcStep.proc.reset();
    const std::vector<double> step(44100, 0.5);
    const auto stepOutput = renderSignal(dcStep, step, 512);
    const double stepMean = std::fabs(meanOf(stepOutput, 22050, 44100));
    check(stepMean < 1.0e-3, "DC step leaked through the wet path: " + num(stepMean, 5));
}

// ---------------------------------------------------------------------------
// Host behaviour

void testBlockAndRateInvariance()
{
    std::printf("[test] block-size and sample-rate invariance\n");

    const auto makeInput = []()
    {
        auto noise = makeNoise(0.25, 11025, 0xc0ffeeu);
        const auto tone = makeSine(440.0, 0.2, 44100.0, 11025);
        for (size_t i = 0; i < noise.size(); ++i)
            noise[i] += tone[i];
        return noise;
    };

    const auto reference = [&](int blockSize)
    {
        Host host;
        host.configure(44100.0, 4096);
        host.setAllDefaults();
        host.setValue("shift", 137.0f);
        host.setValue("depth", 60.0f);
        host.setValue("motion", 2.0f);
        host.setValue("spread", 70.0f);
        host.setValue("feedback", 50.0f);
        host.setValue("delay", 90.0f);
        host.setValue("mix", 65.0f);
        host.proc.reset();
        return renderSignal(host, makeInput(), blockSize);
    };

    const auto base = reference(512);
    for (int blockSize : { 64, 17, 1, 2048 })
    {
        const auto other = reference(blockSize);
        double worst = 0.0;
        for (size_t i = 0; i < base.size(); ++i)
            worst = std::max(worst, std::fabs(base[i] - other[i]));
        check(worst < 1.0e-7, "block size " + std::to_string(blockSize)
              + " changes the render (max diff " + num(worst, 9) + ")");
    }

    // Rate invariance in physical units: the same shift must land on the same
    // frequency at every supported rate.
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
    {
        Host host;
        host.configure(rate, 512);
        host.setShiftProbe();
        host.setValue("shift", 100.0f);
        host.proc.reset();
        const size_t total = (size_t) (rate * 1.0);
        const auto input = makeSine(1000.0, kAmp, rate, total);
        const auto output = renderSignal(host, input, 512);
        const double wanted = toneMagnitude(output, 1100.0, rate, total / 2, total);
        const double unwanted = toneMagnitude(output, 900.0, rate, total / 2, total);
        const double rejection = 20.0 * std::log10((wanted + 1.0e-12) / (unwanted + 1.0e-12));
        check(rejection > 30.0, "rate " + num(rate, 0) + ": rejection " + num(rejection, 1) + " dB");
        check(std::fabs(20.0 * std::log10(wanted / kAmp)) < 0.5,
              "rate " + num(rate, 0) + ": unity gain violated");
    }

    // Low-rate sanity (8 kHz is outside the musical target but must not break).
    {
        Host host;
        host.configure(8000.0, 256);
        host.setShiftProbe();
        host.setValue("shift", 100.0f);
        host.proc.reset();
        const auto input = makeSine(300.0, kAmp, 8000.0, 8000);
        const auto output = renderSignal(host, input, 256);
        const double wanted = toneMagnitude(output, 400.0, 8000.0, 4000, 8000);
        const double unwanted = toneMagnitude(output, 200.0, 8000.0, 4000, 8000);
        check(20.0 * std::log10((wanted + 1.0e-12) / (unwanted + 1.0e-12)) > 30.0,
              "8 kHz: quadrature accuracy collapsed");
        note("8 kHz: 300 Hz + 100 Hz -> 400 Hz, rejection "
             + num(20.0 * std::log10((wanted + 1.0e-12) / (unwanted + 1.0e-12)), 1) + " dB");
    }
}

void testLayouts()
{
    std::printf("[test] bus layouts: mono, stereo, layout switch\n");
    for (int channels : { 1, 2 })
    {
        Host host;
        host.configure(48000.0, 256, channels);
        host.setShiftProbe();
        host.setValue("shift", 100.0f);
        host.proc.reset();
        const auto input = makeSine(1000.0, kAmp, 48000.0, 48000);
        const auto output = renderSignal(host, input, 256);
        const double wanted = toneMagnitude(output, 1100.0, 48000.0, 24000, 48000);
        check(wanted > 0.3, std::to_string(channels) + "-channel layout went silent");
    }

    Host host;
    host.configure(48000.0, 256, 2);
    host.setShiftProbe();
    host.proc.reset();
    auto input = makeSine(1000.0, kAmp, 48000.0, 24000);
    (void) renderSignal(host, input, 256);
    host.configure(48000.0, 128, 1);
    (void) renderSignal(host, input, 128);
    host.configure(96000.0, 1024, 2);
    input = makeSine(1000.0, kAmp, 96000.0, 48000);
    const auto output = renderSignal(host, input, 1024);
    check(peakOf(output) > 0.1, "plugin died after a layout/rate switch");

    // Disabled main bus must be a no-op, not a crash.
    auto layout = host.proc.getBusesLayout();
    layout.getChannelSet(false, 0) = juce::AudioChannelSet::disabled();
    host.proc.setBusesLayout(layout);
    juce::AudioBuffer<float> buffer(2, 64);
    buffer.clear();
    juce::MidiBuffer midi;
    host.proc.processBlock(buffer, midi);
    check(std::isfinite(buffer.getSample(0, 0)), "disabled bus produced non-finite output");
}

void testHostWeirdness()
{
    std::printf("[test] hostile input: NaN/Inf, hot, denormal, zero-length, oversized\n");
    Host host;
    host.configure(44100.0, 512);
    host.setAllDefaults();
    host.proc.reset();

    {
        juce::AudioBuffer<float> buffer(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            buffer.setSample(0, i, (i % 97) == 0 ? std::nanf("") : 0.3f * std::sin(0.1f * (float) i));
            buffer.setSample(1, i, (i % 89) == 0 ? std::numeric_limits<float>::infinity()
                                                 : 0.3f * std::cos(0.1f * (float) i));
        }
        juce::MidiBuffer midi;
        host.proc.processBlock(buffer, midi);
        bool finite = true;
        for (int i = 0; i < 512; ++i)
            finite = finite && std::isfinite(buffer.getSample(0, i))
                            && std::isfinite(buffer.getSample(1, i));
        check(finite, "non-finite output leaked from hostile input");
    }

    for (double level : { 1000.0, 1.0e9, 1.0e30 })
    {
        juce::AudioBuffer<float> buffer(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buffer.setSample(0, s, (float) (level * std::sin(0.11 * s)));
            buffer.setSample(1, s, (float) (-level * std::sin(0.13 * s)));
        }
        juce::MidiBuffer midi;
        host.proc.processBlock(buffer, midi);
        bool ok = true;
        for (int s = 0; s < 512; ++s)
            ok = ok && std::isfinite(buffer.getSample(0, s))
                    && std::fabs(buffer.getSample(0, s)) <= 2.0f;
        check(ok, "hot finite input " + num(level, 0) + " broke the guard");
    }

    {
        juce::AudioBuffer<float> buffer(2, 4096);
        for (int s = 0; s < 4096; ++s)
        {
            buffer.setSample(0, s, 0.2f * std::sin(0.05f * (float) s));
            buffer.setSample(1, s, 0.2f * std::cos(0.05f * (float) s));
        }
        juce::MidiBuffer midi;
        host.proc.processBlock(buffer, midi);
        check(std::isfinite(buffer.getSample(0, 4000)), "oversized block produced non-finite output");
    }

    {
        juce::AudioBuffer<float> empty(2, 0);
        juce::MidiBuffer midi;
        host.proc.processBlock(empty, midi);
    }

    host.setShiftProbe();
    host.proc.reset();
    const auto input = makeSine(1000.0, kAmp, 44100.0, 22050);
    const auto output = renderSignal(host, input, 512);
    check(rmsOf(output, 11025, 22050) > 0.2, "plugin died after hostile input");
}

void testDoublePrecisionAndState()
{
    std::printf("[test] double precision, state round trip, corrupt state\n");

    const auto input = makeNoise(0.2, 22050, 0x5eedu);

    const auto renderWith = [&](bool useDouble)
    {
        Host host;
        host.configure(44100.0, 512);
        host.setAllDefaults();
        host.setValue("shift", 80.0f);
        host.setValue("depth", 20.0f);
        host.setValue("feedback", 55.0f);
        host.setValue("delay", 70.0f);
        host.setValue("mix", 80.0f);
        host.proc.reset();
        return useDouble ? renderSignal<double>(host, input, 512)
                         : renderSignal<float>(host, input, 512);
    };

    const auto floatOut = renderWith(false);
    const auto doubleOut = renderWith(true);
    double worstDifference = 0.0;
    for (size_t i = 0; i < floatOut.size(); ++i)
        worstDifference = std::max(worstDifference, std::fabs(floatOut[i] - doubleOut[i]));
    check(worstDifference < 2.0e-4, "double path differs from float by " + num(worstDifference, 7));

    // State round trip reproduces both values and sound.
    Host source;
    source.configure(44100.0, 512);
    source.setAllDefaults();
    source.setValue("shift", -333.0f);
    source.setValue("motion", 2.5f);
    source.setValue("depth", 80.0f);
    source.setValue("spread", 25.0f);
    source.setValue("delay", 777.0f);
    source.setValue("feedback", 12.0f);
    source.setValue("mix", 90.0f);
    source.setValue("output", -6.0f);

    juce::MemoryBlock state;
    source.proc.getStateInformation(state);

    Host restored;
    restored.configure(44100.0, 512);
    restored.proc.setStateInformation(state.getData(), (int) state.getSize());

    for (const auto& id : { "shift", "motion", "depth", "spread", "delay", "feedback", "mix", "output" })
        check(std::fabs(restored.norm(id) - source.norm(id)) < 1.0e-6f, "state lost parameter " + std::string(id));

    source.proc.reset();
    restored.proc.reset();
    const auto a = renderSignal(source, input, 512);
    const auto b = renderSignal(restored, input, 512);
    double worstState = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        worstState = std::max(worstState, std::fabs(a[i] - b[i]));
    check(worstState < 1.0e-7, "restored session does not sound the same (diff " + num(worstState, 9) + ")");

    // Corrupt state: random bytes, wrong root tag, truncated data.
    Host victim;
    victim.configure(44100.0, 512);
    victim.setAllDefaults();
    std::vector<char> garbage(512);
    std::uint32_t state32 = 0xdeadbeefu;
    for (auto& byte : garbage)
    {
        state32 = state32 * 1664525u + 1013904223u;
        byte = (char) (state32 >> 24);
    }
    victim.proc.setStateInformation(garbage.data(), (int) garbage.size());
    victim.proc.setStateInformation(nullptr, 0);
    victim.proc.setStateInformation(state.getData(), 3);
    victim.proc.reset();
    const auto output = renderSignal(victim, input, 512);
    check(peakOf(output) > 0.01 && peakOf(output) <= 2.0, "corrupt state produced silence or a blast");
    check(std::isfinite(peakOf(output)), "corrupt state produced non-finite output");
}

void testNoAllocations()
{
    std::printf("[test] no heap allocation inside processBlock\n");
    Host host;
    host.configure(44100.0, 512);
    host.setAllDefaults();
    host.proc.reset();

    juce::AudioBuffer<float> buffer(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        buffer.setSample(0, i, 0.3f * std::sin(0.05f * (float) i));
        buffer.setSample(1, i, 0.3f * std::sin(0.07f * (float) i));
    }
    juce::MidiBuffer midi;

    host.proc.processBlock(buffer, midi);   // warm up any lazy init

    trapArmed.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 64; ++i)
    {
        host.proc.processBlock(buffer, midi);
        host.proc.processBlock(buffer, midi);
    }
    trapArmed.store(false, std::memory_order_relaxed);

    check(trapAllocations.load() == 0,
          "processBlock allocated " + std::to_string(trapAllocations.load()) + " times");
}

// ---------------------------------------------------------------------------
// Parameter liveness (a knob that does nothing is a bug)

void testParametersAreLive()
{
    std::printf("[test] every parameter changes the sound\n");

    const auto renderWith = [](const std::function<void(Host&)>& setup)
    {
        Host host;
        host.configure(44100.0, 512);
        host.setAllDefaults();
        setup(host);
        host.proc.reset();
        const auto input = makeNoise(0.2, 22050, 0xabcdefu);
        return renderSignal(host, input, 512);
    };

    struct Case { const char* id; const char* extra; float low; float high; };
    const Case cases[] {
        { "shift", nullptr, -2000.0f, 2000.0f },
        { "motion", "depth", 0.02f, 5.0f },
        { "depth", nullptr, 0.0f, 100.0f },
        { "spread", nullptr, 0.0f, 100.0f },
        { "delay", "feedback", 10.0f, 2000.0f },
        { "feedback", "delay", 0.0f, 95.0f },
        { "mix", nullptr, 0.0f, 100.0f },
        { "output", nullptr, -12.0f, 12.0f },
    };

    for (const auto& c : cases)
    {
        const auto low = renderWith([&](Host& h)
        {
            if (c.extra != nullptr)
                h.setValue(c.extra, c.id == std::string("motion") ? 100.0f : 300.0f);
            h.setValue(c.id, c.low);
        });
        const auto high = renderWith([&](Host& h)
        {
            if (c.extra != nullptr)
                h.setValue(c.extra, c.id == std::string("motion") ? 100.0f : 300.0f);
            h.setValue(c.id, c.high);
        });

        double difference = 0.0;
        for (size_t i = 0; i < low.size(); ++i)
            difference += (low[i] - high[i]) * (low[i] - high[i]);
        difference = std::sqrt(difference / (double) low.size());
        check(difference > 1.0e-4, std::string("parameter '") + c.id + "' does nothing (difference "
                                     + num(difference, 7) + ")");
    }

    // Feedback really feeds back: at 0 % the tail dies quickly, at 95 % it rings.
    const auto tail = [](Host& host)
    {
        const auto noise = makeNoise(0.3, (size_t) (44100 * 0.05), 0x99u);
        std::vector<double> input((size_t) (44100 * 1.0), 0.0);
        std::copy(noise.begin(), noise.end(), input.begin());
        host.proc.reset();
        const auto out = renderSignal(host, input, 512);
        return rmsOf(out, (size_t) (44100 * 0.5), input.size());
    };

    Host noFeedback;
    noFeedback.configure(44100.0, 512);
    noFeedback.setAllDefaults();
    noFeedback.setValue("shift", 0.0f);
    noFeedback.setValue("feedback", 0.0f);
    noFeedback.setValue("mix", 100.0f);
    noFeedback.setValue("delay", 100.0f);

    Host heavyFeedback;
    heavyFeedback.configure(44100.0, 512);
    heavyFeedback.setAllDefaults();
    heavyFeedback.setValue("shift", 0.0f);
    heavyFeedback.setValue("feedback", 95.0f);
    heavyFeedback.setValue("mix", 100.0f);
    heavyFeedback.setValue("delay", 100.0f);

    const double dryTail = tail(noFeedback);
    const double wetTail = tail(heavyFeedback);
    note("tail at 0 % feedback " + num(dryTail, 7) + ", at 95 % " + num(wetTail, 7));
    check(wetTail > dryTail * 20.0, "feedback does not extend the tail");
}

void testFuzz(int iterations)
{
    std::printf("[test] fuzz: %d random automation blocks\n", iterations);
    Host host;
    host.configure(44100.0, 512);
    host.setAllDefaults();
    host.proc.reset();

    std::mt19937 rng { 0x5eed1234u };
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<size_t> paramDist(0, host.params.size() - 1);
    std::uniform_real_distribution<float> valueDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> eventDist(0, 99);

    int eventCountdown = 500;

    for (int iteration = 0; iteration < iterations; ++iteration)
    {
        for (int k = 0; k < 3; ++k)
        {
            auto* parameter = host.params[paramDist(rng)];
            float value = valueDist(rng);
            const int roll = eventDist(rng);
            if (roll < 20) value = 0.0f;
            else if (roll < 40) value = 1.0f;
            parameter->setValueNotifyingHost(value);
        }

        if (--eventCountdown <= 0)
        {
            eventCountdown = 200 + eventDist(rng) * 10;
            switch (eventDist(rng) % 5)
            {
                case 0:
                {
                    juce::MemoryBlock state;
                    host.proc.getStateInformation(state);
                    host.proc.setStateInformation(state.getData(), (int) state.getSize());
                    break;
                }
                case 1:
                    host.proc.reset();
                    break;
                case 2:
                    host.configure(44100.0 + 44100.0 * (double) (eventDist(rng) % 3), 64 << (eventDist(rng) % 4), 2);
                    break;
                case 3:
                    host.configure(96000.0, 512, 1);
                    break;
                default:
                    break;
            }
        }

        const int n = blockDist(rng);
        juce::AudioBuffer<float> buffer(host.channels, n);
        for (int channel = 0; channel < host.channels; ++channel)
            for (int i = 0; i < n; ++i)
                buffer.setSample(channel, i, 0.3f * std::sin(0.02f * (float) (iteration + i)));
        juce::MidiBuffer midi;
        host.proc.processBlock(buffer, midi);

        bool ok = true;
        for (int channel = 0; channel < host.channels && ok; ++channel)
            for (int i = 0; i < n; ++i)
            {
                const float sample = buffer.getSample(channel, i);
                ok = ok && std::isfinite(sample) && std::fabs(sample) <= 2.0f;
            }

        if (!ok)
        {
            fail("fuzz: non-finite or over-guard output at iteration " + std::to_string(iteration));
            host.setAllDefaults();
            host.proc.reset();
        }
    }

    host.setShiftProbe();
    host.proc.reset();
    const auto input = makeSine(1000.0, kAmp, host.sr, (size_t) (host.sr * 0.5));
    const auto output = renderSignal(host, input, 512);
    check(rmsOf(output, output.size() / 2, output.size()) > 0.1, "plugin died after the fuzz run");
}

} // namespace

void* operator new(std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        ++trapAllocations;
    if (void* pointer = std::malloc(size == 0 ? 1 : size))
        return pointer;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        ++trapAllocations;
    if (void* pointer = std::malloc(size == 0 ? 1 : size))
        return pointer;
    throw std::bad_alloc();
}

void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals;

    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Gyre headless harness, rounds=%d\n", rounds);

    testParameterRecord();
    testSingleSideband();
    testBarberPoleSweep();
    testSpread();
    testEchoSpacingAndDecay();
    testDecayToSilence();
    testSafetyGuardAndEndpoints();
    testBlockAndRateInvariance();
    testLayouts();
    testHostWeirdness();
    testDoublePrecisionAndState();
    testNoAllocations();
    testParametersAreLive();
    for (int round = 0; round < rounds; ++round)
        testFuzz(3000 + 500 * round);

    std::printf("\nRESULT: checks=%d failures=%d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
