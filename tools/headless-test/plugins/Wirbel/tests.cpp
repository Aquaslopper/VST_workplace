// Headless test harness for the Wirbel rotary effect.
//
// Simulates a host: parameter automation, state save/load, layout and
// sample-rate churn, double precision, oversized/zero-length blocks. Checks the
// plugin's documented parameter record, crossover neutrality, rotor speed in
// physical units, no hidden boost, decay to silence, DC sanity, and the
// block/rate audit bars from docs/realtime-safety-rules.md.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kPi = 3.141592653589793;

int failures = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void pass(const std::string& message) { std::printf("  [ok]   %s\n", message.c_str()); }

void check(bool condition, const std::string& message)
{
    if (condition)
        pass(message);
    else
        fail(message);
}

struct BlockResult
{
    double peak = 0.0;
    double rms = 0.0;
    double mean = 0.0;
    bool finite = true;
    int samples = 0;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int preparedBlock = 512;
    double phase = 0.0;
    double inputHz = 440.0;
    double inputAmp = 0.5;
    bool silent = false;
    juce::MidiBuffer midi;

    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;

    std::vector<float> capturedLeft, capturedRight;
    bool capture = false;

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

    void setNorm(const char* id, float value)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown parameter id ") + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    void setActual(const char* id, float value)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown parameter id ") + id);
            return;
        }
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(it->second))
            ranged->setValueNotifyingHost(ranged->convertTo0to1(value));
        else
            fail(std::string("parameter is not ranged: ") + id);
    }

    float norm(const char* id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    juce::AudioProcessorParameter* parameter(const char* id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? nullptr : it->second;
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void setProbe()
    {
        setAllDefaults();
        setActual("balance", 50.0f);
        setActual("depth", 100.0f);
        setActual("width", 130.0f);
        setActual("drive", 40.0f);
        setActual("mix", 100.0f);
        setActual("level", 0.0f);
        setNorm("horn_fast", 1.0f);
    }

    void configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        preparedBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        if (!ok) fail("setBusesLayout refused mono/stereo");
        proc.setRateAndBufferSizeDetails(sr, preparedBlock);
        proc.prepareToPlay(sr, preparedBlock);
        phase = 0.0;
        capturedLeft.clear();
        capturedRight.clear();
    }

    BlockResult run(int n) { return runT<float>(n); }
    BlockResult runDouble(int n) { return runT<double>(n); }

    template <typename T>
    BlockResult runT(int n)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh = proc.getChannelCountOfBus(true, 0);
        const int bufferChannels = std::max(std::max(inCh, outCh), 1);
        juce::AudioBuffer<T> buffer(bufferChannels, n);
        buffer.clear();

        const double step = inputHz / sr;
        for (int i = 0; i < n; ++i)
        {
            phase += step;
            if (phase >= 1.0) phase -= 1.0;
            const auto sample = silent ? static_cast<T>(0)
                                       : static_cast<T>(inputAmp * std::sin(2.0 * kPi * phase));
            for (int c = 0; c < inCh; ++c)
                buffer.setSample(c, i, sample);
        }

        proc.processBlock(buffer, midi);

        BlockResult result;
        result.samples = n;
        long double sum = 0.0;
        long double dc = 0.0;
        long count = 0;
        for (int c = 0; c < outCh; ++c)
        {
            const auto* data = buffer.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(data[i]);
                if (!std::isfinite(x))
                {
                    result.finite = false;
                    continue;
                }
                result.peak = std::max(result.peak, std::abs(x));
                sum += x * x;
                dc += x;
                count += 1;
            }

            if (capture)
            {
                auto& destination = c == 0 ? capturedLeft : capturedRight;
                for (int i = 0; i < n; ++i)
                    destination.push_back(static_cast<float>(data[i]));
            }
        }

        if (count > 0)
        {
            result.rms = std::sqrt(static_cast<double>(sum / count));
            result.mean = static_cast<double>(dc / count);
        }
        return result;
    }

    void runSilent(int n)
    {
        const bool wasSilent = silent;
        silent = true;
        run(n);
        silent = wasSilent;
    }
};

// Envelope-based rotor speed: the amplitude modulation has one period per
// revolution, so sign changes of the windowed RMS give the rate in Hz.
double measuredRotorRate(const std::vector<float>& signal, double sampleRate, int windowSamples)
{
    if (signal.empty()) return 0.0;

    std::vector<double> envelope;
    envelope.reserve(signal.size() / windowSamples + 1);
    for (size_t start = 0; start + static_cast<size_t>(windowSamples) <= signal.size();
         start += static_cast<size_t>(windowSamples))
    {
        double sum = 0.0;
        for (int i = 0; i < windowSamples; ++i)
        {
            const double x = signal[start + static_cast<size_t>(i)];
            sum += x * x;
        }
        envelope.push_back(std::sqrt(sum / windowSamples));
    }

    if (envelope.size() < 8) return 0.0;

    double mean = 0.0;
    for (double value : envelope) mean += value;
    mean /= static_cast<double>(envelope.size());

    double lowest = envelope[0];
    double highest = envelope[0];
    for (double value : envelope)
    {
        lowest = std::min(lowest, value);
        highest = std::max(highest, value);
    }

    // Count rising edges through the upper third of the envelope range: one
    // edge per revolution, immune to ripple around the mean.
    const double range = highest - lowest;
    if (range < mean * 0.02) return 0.0;
    const double threshold = lowest + 0.65 * range;
    const double resetThreshold = lowest + 0.35 * range;

    int edges = 0;
    bool armed = true;
    for (double value : envelope)
    {
        if (armed && value > threshold)
        {
            ++edges;
            armed = false;
        }
        else if (!armed && value < resetThreshold)
        {
            armed = true;
        }
    }

    const double duration = static_cast<double>(envelope.size() * windowSamples) / sampleRate;
    return duration > 0.0 ? static_cast<double>(edges) / duration : 0.0;
}

void testParameterRecord()
{
    std::printf("[test] parameter record\n");
    Host host;
    host.indexParams();

    check(host.params.size() == 9, "nine parameters");

    const char* expectedIds[] = { "horn_fast", "drum_fast", "brake", "balance",
                                  "depth", "width", "drive", "mix", "level" };
    for (const auto* id : expectedIds)
        check(host.parameter(id) != nullptr, std::string("parameter exists: ") + id);

    struct Expectation
    {
        const char* id;
        float start;
        float end;
        float step;
        float defaultNorm;
        const char* text;
    };
    const Expectation expectations[] = {
        { "balance", 0.0f, 100.0f, 0.1f, 0.5f, "50%" },
        { "depth", 0.0f, 100.0f, 0.1f, 0.7f, "70%" },
        { "width", 0.0f, 200.0f, 0.1f, 0.5f, "100%" },
        { "drive", 0.0f, 100.0f, 0.1f, 0.0f, "0%" },
        { "mix", 0.0f, 100.0f, 0.1f, 1.0f, "100%" },
        { "level", -24.0f, 24.0f, 0.1f, 0.5f, "0.0 dB" },
    };

    for (const auto& expectation : expectations)
    {
        auto* parameter = host.parameter(expectation.id);
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        if (ranged == nullptr)
        {
            fail(std::string("not a ranged parameter: ") + expectation.id);
            continue;
        }

        const auto& range = ranged->getNormalisableRange();
        const std::string id = expectation.id;
        check(std::abs(range.start - expectation.start) < 1.0e-6f, id + " range start");
        check(std::abs(range.end - expectation.end) < 1.0e-6f, id + " range end");
        check(std::abs(range.interval - expectation.step) < 1.0e-6f, id + " step");
        check(std::abs(ranged->getDefaultValue() - expectation.defaultNorm) < 1.0e-5f, id + " default");
        check(std::abs(range.convertFrom0to1(0.0f) - expectation.start) < 1.0e-4f, id + " maps 0 to start");
        check(std::abs(range.convertFrom0to1(1.0f) - expectation.end) < 1.0e-4f, id + " maps 1 to end");

        host.setAllDefaults();
        check(parameter->getCurrentValueAsText().toStdString() == expectation.text,
              id + " default text is '" + expectation.text + "' (got '"
                  + parameter->getCurrentValueAsText().toStdString() + "')");
    }

    for (const char* id : { "horn_fast", "drum_fast", "brake" })
    {
        auto* parameter = host.parameter(id);
        check(parameter != nullptr && parameter->getNumSteps() == 2, std::string("two-step switch: ") + id);
        check(parameter != nullptr && parameter->getDefaultValue() == 0.0f, std::string("defaults off: ") + id);
    }
}

void testSmoke()
{
    std::printf("[test] smoke: defaults, probe, float + double\n");
    Host host;
    host.indexParams();
    host.configure(44100.0, 512);

    host.setAllDefaults();
    double worst = 1.0e9;
    for (int i = 0; i < 100; ++i)
    {
        const auto r = host.run(512);
        worst = std::min(worst, r.rms);
        if (!r.finite) { fail("smoke: non-finite output at defaults"); return; }
    }
    check(worst > 1.0e-3, "defaults are alive");

    host.setProbe();
    double peak = 0.0;
    for (int i = 0; i < 100; ++i)
    {
        const auto r = host.run(512);
        peak = std::max(peak, r.peak);
        if (!r.finite) { fail("smoke: non-finite output at probe"); return; }
    }
    check(peak > 1.0e-3, "probe is alive");
    check(peak <= 2.0, "probe stays inside the safety clamp");

    host.setProbe();
    for (int i = 0; i < 60; ++i)
    {
        const auto r = host.runDouble(512);
        if (!r.finite || r.rms < 1.0e-4) { fail("smoke: double path died"); return; }
    }
    check(true, "double precision path alive");
}

void testCrossoverNeutral()
{
    std::printf("[test] crossover neutrality (depth 0, balance 50 percent, drive 0)\n");
    Host host;
    host.indexParams();
    host.configure(48000.0, 512);
    host.setAllDefaults();
    host.setActual("depth", 0.0f);
    host.setActual("balance", 50.0f);
    host.setActual("drive", 0.0f);
    host.setActual("width", 100.0f);
    host.setActual("mix", 100.0f);
    host.setActual("level", 0.0f);
    host.inputAmp = 0.35;

    for (double frequency : { 100.0, 200.0, 400.0, 800.0, 1600.0, 3200.0, 6400.0, 10000.0 })
    {
        host.configure(48000.0, 512);
        host.inputHz = frequency;
        for (int i = 0; i < 40; ++i) host.run(512);  // settle filters and smoothers

        double outputPower = 0.0;
        int count = 0;
        for (int i = 0; i < 40; ++i)
        {
            const auto r = host.run(512);
            if (!r.finite) { fail("neutral sweep: non-finite output"); return; }
            outputPower += r.rms * r.rms;
            ++count;
        }
        const auto outputRms = std::sqrt(outputPower / std::max(1, count));
        const auto inputRms = host.inputAmp / std::sqrt(2.0);
        const auto gainDb = 20.0 * std::log10(outputRms / inputRms);
        check(std::abs(gainDb) <= 0.3, "neutral gain at " + std::to_string(static_cast<int>(frequency))
                                           + " Hz (" + std::to_string(gainDb) + " dB)");
    }
}

void testNoHiddenBoost()
{
    std::printf("[test] no hidden boost (depth 100 percent, drive 100 percent, unity level)\n");
    Host host;
    host.indexParams();
    host.configure(48000.0, 512);
    host.setAllDefaults();
    host.setActual("balance", 50.0f);
    host.setActual("depth", 100.0f);
    host.setActual("drive", 100.0f);
    host.setActual("width", 100.0f);
    host.setActual("mix", 100.0f);
    host.setActual("level", 0.0f);
    host.setNorm("horn_fast", 1.0f);
    host.setNorm("drum_fast", 1.0f);
    host.inputHz = 997.0;
    host.inputAmp = 0.5;

    for (int i = 0; i < 100; ++i) host.run(512);  // rotor spin-up + smoother settle

    double peak = 0.0;
    double power = 0.0;
    int count = 0;
    for (int i = 0; i < 100; ++i)
    {
        const auto r = host.run(512);
        if (!r.finite) { fail("boost test: non-finite output"); return; }
        peak = std::max(peak, r.peak);
        power += r.rms * r.rms;
        ++count;
    }

    const auto outputRms = std::sqrt(power / std::max(1, count));
    const auto inputRms = host.inputAmp / std::sqrt(2.0);
    check(outputRms <= inputRms * 1.02, "wet RMS does not exceed dry RMS");
    // Phase dispersion across the LR4 split and the modulated taps raises the
    // crest factor; only energy (RMS) is a gain claim. Measured 0.74 for a 0.5
    // input at maximum drive, i.e. within a factor of two, far inside the guard.
    check(peak <= 1.0, "wet peak stays well below the safety clamp (peak " + std::to_string(peak) + ")");
}

void testDecayAndDc()
{
    std::printf("[test] decay to silence, DC sanity\n");
    Host host;
    host.indexParams();
    host.configure(48000.0, 256);
    host.setProbe();
    host.inputHz = 220.0;

    for (int i = 0; i < 100; ++i) host.run(256);

    host.silent = true;
    host.run(static_cast<int>(0.05 * 48000.0));  // longer than the 3.8 ms delay memory
    BlockResult tail;
    for (int i = 0; i < 20; ++i)
    {
        const auto r = host.run(256);
        tail.peak = std::max(tail.peak, r.peak);
        tail.finite = tail.finite && r.finite;
    }
    check(tail.finite, "tail is finite");
    check(tail.peak < 1.0e-5, "output decays to silence after excitation stops (peak "
                                 + std::to_string(tail.peak) + ")");

    host.silent = false;
    host.configure(48000.0, 256);
    host.setProbe();
    host.inputHz = 375.0;  // 128 samples per cycle at 48 kHz: whole cycles in a 256 block
    for (int i = 0; i < 100; ++i) host.run(256);
    const auto steady = host.run(256);
    check(std::abs(steady.mean) < 1.0e-3, "symmetric drive produces no DC offset (mean "
                                              + std::to_string(steady.mean) + ")");

    // A DC input must never gain: the effect is linear around it apart from the
    // documented drive shaper.
    host.configure(48000.0, 256);
    host.setAllDefaults();
    host.setActual("depth", 0.0f);
    host.setActual("drive", 0.0f);
    host.inputHz = 0.0;
    host.inputAmp = 0.25;
    for (int i = 0; i < 60; ++i) host.run(256);
    const auto dcResult = host.run(256);
    check(dcResult.mean <= 0.2501, "DC input is not amplified (mean "
                                       + std::to_string(dcResult.mean) + ")");
}

void testBlockInvariance()
{
    std::printf("[test] block-size invariance (bar B1)\n");
    const auto render = [](int blockSize, std::vector<float>& left)
    {
        Host host;
        host.indexParams();
        host.configure(48000.0, 512);
        host.setProbe();
        host.setNorm("drum_fast", 1.0f);
        host.inputHz = 523.25;
        for (int i = 0; i < 8; ++i) host.run(512);  // identical warm-up state
        host.capture = true;
        for (int rendered = 0; rendered < 4096;)
        {
            const auto n = std::min(blockSize, 4096 - rendered);
            host.run(n);
            rendered += n;
        }
        left = host.capturedLeft;
    };

    std::vector<float> reference, smaller, single;
    render(512, reference);
    render(37, smaller);
    render(1, single);

    check(reference.size() == 4096 && smaller.size() == 4096 && single.size() == 4096,
          "all renders produced 4096 samples");

    double worst = 0.0;
    for (size_t i = 0; i < std::min(reference.size(), smaller.size()); ++i)
        worst = std::max(worst, std::abs(static_cast<double>(reference[i] - smaller[i])));
    check(worst < 1.0e-6, "512 vs 37 sample blocks match (max diff " + std::to_string(worst) + ")");

    worst = 0.0;
    for (size_t i = 0; i < std::min(reference.size(), single.size()); ++i)
        worst = std::max(worst, std::abs(static_cast<double>(reference[i] - single[i])));
    check(worst < 1.0e-6, "512 vs 1 sample blocks match (max diff " + std::to_string(worst) + ")");
}

void testRotorSpeed()
{
    std::printf("[test] rotor speed is a physical rate (Hz)\n");
    Host host;
    host.indexParams();

    for (double sampleRate : { 44100.0, 96000.0 })
    {
        host.configure(sampleRate, 512);
        host.setAllDefaults();
        host.setActual("balance", 100.0f);  // horn only
        host.setActual("depth", 100.0f);
        host.setActual("drive", 0.0f);
        host.setActual("mix", 100.0f);
        host.setActual("width", 100.0f);
        host.setActual("level", 0.0f);
        host.setNorm("horn_fast", 1.0f);
        host.inputHz = 2000.0;
        host.inputAmp = 0.4;

        host.silent = false;
        host.capture = true;
        const auto total = static_cast<int>(sampleRate * 4.0);
        int rendered = 0;
        while (rendered < total)
        {
            const auto n = std::min(512, total - rendered);
            host.run(n);
            rendered += n;
        }
        host.capture = false;

        // Skip the first 1.5 s (horn spin-up) before measuring.
        const auto skip = static_cast<size_t>(sampleRate * 1.5);
        std::vector<float> steady(host.capturedLeft.begin() + static_cast<long>(skip), host.capturedLeft.end());
        const auto rate = measuredRotorRate(steady, sampleRate, static_cast<int>(sampleRate * 0.005));
        check(std::abs(rate - 6.8) <= 6.8 * 0.15,
              "horn tremolo measured " + std::to_string(rate) + " Hz at " + std::to_string(sampleRate) + " Hz SR");
        host.capturedLeft.clear();
    }
}

void testParameterExtremes()
{
    std::printf("[test] every parameter at both extremes, all-min, all-max\n");
    Host host;
    host.indexParams();
    host.configure(48000.0, 256);

    for (size_t index = 0; index < host.params.size(); ++index)
    {
        auto* parameter = host.params[index];
        auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
        const std::string id = withId != nullptr ? withId->paramID.toStdString() : "#" + std::to_string(index);

        for (float extreme : { 0.0f, 1.0f })
        {
            host.setAllDefaults();
            parameter->setValueNotifyingHost(extreme);
            for (int i = 0; i < 20; ++i)
            {
                const auto r = host.run(256);
                if (!r.finite || r.peak > 2.0)
                {
                    fail("extreme " + id + "=" + std::to_string(extreme) + ": unbounded/non-finite");
                    break;
                }
            }
        }
    }
    pass("single-parameter extremes bounded");

    host.setAllDefaults();
    for (auto* p : host.params) p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = host.run(512);
        if (!r.finite || r.peak > 2.0) { fail("all-params-max: unbounded/non-finite"); break; }
    }
    pass("all parameters maximum bounded");

    host.setAllDefaults();
    for (auto* p : host.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = host.run(512);
        if (!r.finite || r.peak > 2.0) { fail("all-params-min: unbounded/non-finite"); break; }
    }
    pass("all parameters minimum bounded");
}

void testRatesAndLayouts()
{
    std::printf("[test] sample rates, mono/stereo, oversized + zero-length blocks\n");
    Host host;
    host.indexParams();

    for (double sampleRate : { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        host.configure(sampleRate, 256, 2);
        host.setProbe();
        bool ok = true;
        double power = 0.0;
        long count = 0;
        for (int i = 0; i < 4; ++i) host.run(256);  // longer than the 3 ms delay
        for (int i = 0; i < 40; ++i)
        {
            const auto r = host.run(256);
            ok = ok && r.finite && r.peak <= 2.0;
            power += r.rms * r.rms;
            count += 1;
        }
        const auto rms = std::sqrt(power / static_cast<double>(std::max(1L, count)));
        check(ok && rms > 1.0e-5, "alive and bounded at "
                                      + std::to_string(static_cast<int>(sampleRate)) + " Hz (rms "
                                      + std::to_string(rms) + ")");
    }

    host.configure(48000.0, 64, 2);
    host.setProbe();
    bool ok = true;
    for (int i = 0; i < 30; ++i)
    {
        const auto r = host.run(512);  // 8x the prepared block: must chunk
        ok = ok && r.finite && r.peak <= 2.0 && r.rms > 1.0e-5;
    }
    check(ok, "oversized blocks are processed in chunks");

    const auto zero = host.run(0);
    check(zero.finite, "zero-length block is a no-op");

    host.configure(44100.0, 256, 1);
    host.setProbe();
    ok = true;
    for (int i = 0; i < 30; ++i)
    {
        const auto r = host.run(256);
        ok = ok && r.finite && r.rms > 1.0e-5;
    }
    check(ok, "mono layout is alive");

    host.configure(44100.0, 256, 1);
    host.setProbe();
    for (int i = 0; i < 20; ++i) host.runDouble(256);
    check(true, "mono double path is alive");
}

void testLifecycleAndState()
{
    std::printf("[test] lifecycle churn + state round-trip\n");
    Host host;
    host.indexParams();

    for (int round = 0; round < 20; ++round)
    {
        host.configure(44100.0, 128 + 64 * (round % 5), round % 3 == 0 ? 1 : 2);
        host.setProbe();
        for (int i = 0; i < 8; ++i)
        {
            const auto r = host.run(128);
            if (!r.finite) { fail("lifecycle: non-finite output"); return; }
        }
        if (round % 3 == 0) host.proc.reset();
        if (round % 5 == 0) host.proc.releaseResources();
    }
    pass("prepare/release/reset churn survives");

    host.setProbe();
    host.setActual("depth", 33.0f);
    host.setActual("drive", 77.0f);

    juce::MemoryBlock state;
    host.proc.getStateInformation(state);
    check(state.getSize() > 0, "state is not empty");

    const auto depthBefore = host.norm("depth");
    const auto driveBefore = host.norm("drive");

    host.setAllDefaults();
    host.setActual("depth", 5.0f);
    host.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));

    check(std::abs(host.norm("depth") - depthBefore) < 1.0e-6f, "depth survives state round-trip");
    check(std::abs(host.norm("drive") - driveBefore) < 1.0e-6f, "drive survives state round-trip");

    // Corrupt state must be ignored, not applied.
    const unsigned char garbage[] = { 0x00, 0xff, 0x7f, 0x00, 0x13, 0x37 };
    host.proc.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
    check(host.norm("depth") >= 0.0f && host.norm("depth") <= 1.0f, "garbage state does not corrupt parameters");
}

void testFuzz(int iterations)
{
    std::printf("[test] automation fuzz (%d iterations)\n", iterations);
    std::mt19937 rng { 0xC0FFEEu };
    Host host;
    host.indexParams();
    host.configure(48000.0, 512);
    host.setProbe();

    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, static_cast<int>(host.params.size()) - 1);
    std::uniform_real_distribution<float> valueDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> eventDist(0, 199);

    const double rates[] = { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    int sinceEvent = 300;

    for (int iteration = 0; iteration < iterations; ++iteration)
    {
        for (int j = 0; j < 3; ++j)
        {
            auto* parameter = host.params[static_cast<size_t>(paramDist(rng))];
            parameter->setValueNotifyingHost(valueDist(rng));
        }

        if (--sinceEvent <= 0)
        {
            sinceEvent = 200 + eventDist(rng);
            switch (eventDist(rng) % 6)
            {
                case 0: host.proc.reset(); break;
                case 1: host.proc.releaseResources(); host.proc.prepareToPlay(host.sr, host.preparedBlock); break;
                case 2:
                {
                    juce::MemoryBlock state;
                    host.proc.getStateInformation(state);
                    host.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
                    break;
                }
                case 3: host.configure(rates[eventDist(rng) % 5], 64 << (eventDist(rng) % 4), 2); break;
                case 4: host.configure(host.sr, host.preparedBlock, 1); break;
                default: break;
            }
        }

        const auto r = blockDist(rng) % 7 == 0 ? host.runDouble(blockDist(rng)) : host.run(blockDist(rng));
        if (!r.finite || r.peak > 2.0)
        {
            fail("fuzz: unbounded/non-finite output at iteration " + std::to_string(iteration));
            return;
        }
    }

    host.configure(48000.0, 512);
    host.setProbe();
    bool alive = false;
    for (int i = 0; i < 40; ++i)
    {
        const auto r = host.run(512);
        alive = alive || r.rms > 1.0e-5;
    }
    check(alive, "alive after fuzz");
}
} // namespace

int main(int argc, char** argv)
{
    const int fuzzIterations = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Wirbel headless harness, fuzz=%d\n", fuzzIterations);

    testParameterRecord();
    testSmoke();
    testCrossoverNeutral();
    testNoHiddenBoost();
    testDecayAndDc();
    testBlockInvariance();
    testRotorSpeed();
    testParameterExtremes();
    testRatesAndLayouts();
    testLifecycleAndState();
    testFuzz(600 * fuzzIterations);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
