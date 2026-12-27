// Headless ASan+UBSan host-style tests for Nereid.

#include "PluginProcessor.h"
#include <juce_dsp/frequency/juce_FFT.cpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace
{
bool allocationTrap = false;
}

void* operator new(std::size_t size)
{
    if (allocationTrap)
        std::abort();
    if (void* memory = std::malloc(size))
        return memory;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
    if (allocationTrap)
        std::abort();
    if (void* memory = std::malloc(size))
        return memory;
    throw std::bad_alloc();
}

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

namespace
{
int failures = 0;

void fail(const std::string& message)
{
    ++failures;
    std::printf("  [FAIL] %s\n", message.c_str());
}

void pass(const std::string& message)
{
    std::printf("  [PASS] %s\n", message.c_str());
}

struct Stats
{
    double rms = 0.0;
    double peak = 0.0;
    double mean = 0.0;
    bool finite = true;
    std::uint64_t count = 0;
};

struct Host
{
    PluginProcessor proc;
    double sampleRate = 44100.0;
    int blockSize = 256;
    int channels = 2;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* parameter : proc.getParameters())
            if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                byId[withID->paramID.toStdString()] = withID;
    }

    void configure(double rate, int block, int channelCount = 2)
    {
        sampleRate = rate;
        blockSize = block;
        channels = channelCount;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channelCount == 1 ? juce::AudioChannelSet::mono()
                                                           : juce::AudioChannelSet::stereo();
        if (!proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(rate, block);
        proc.prepareToPlay(rate, block);
    }

    void setNorm(const std::string& id, float value)
    {
        const auto found = byId.find(id);
        if (found == byId.end())
        {
            fail("missing parameter " + id);
            return;
        }
        found->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, value));
    }

    float norm(const std::string& id) const
    {
        const auto found = byId.find(id);
        return found == byId.end() ? -1.0f : found->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [id, parameter] : byId)
            parameter->setValueNotifyingHost(parameter->getDefaultValue());
    }

    template <typename Sample>
    Stats run(int numSamples, const juce::MidiBuffer* events = nullptr)
    {
        juce::AudioBuffer<Sample> buffer(channels, numSamples);
        buffer.clear();
        juce::MidiBuffer midi;
        if (events != nullptr)
            midi = *events;
        allocationTrap = true;
        proc.processBlock(buffer, midi);
        allocationTrap = false;

        Stats result;
        double sumSquares = 0.0;
        double sum = 0.0;
        for (int channel = 0; channel < channels; ++channel)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const double value = static_cast<double>(buffer.getSample(channel, i));
                if (!std::isfinite(value))
                {
                    result.finite = false;
                    continue;
                }
                result.peak = std::max(result.peak, std::abs(value));
                sumSquares += value * value;
                sum += value;
                ++result.count;
            }
        }
        if (result.count > 0)
        {
            result.rms = std::sqrt(sumSquares / result.count);
            result.mean = sum / result.count;
        }
        return result;
    }

    Stats runFloat(int numSamples, const juce::MidiBuffer* events = nullptr)
    {
        return run<float>(numSamples, events);
    }

    Stats runDouble(int numSamples, const juce::MidiBuffer* events = nullptr)
    {
        return run<double>(numSamples, events);
    }
};

juce::MidiBuffer noteOn(int note = 60, int velocity = 100)
{
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(velocity)), 0);
    return midi;
}

juce::MidiBuffer noteOff(int note = 60)
{
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOff(1, note), 0);
    return midi;
}

void checkStats(const Stats& stats, const char* context, bool requireSound = false)
{
    if (!stats.finite)
        fail(std::string(context) + ": non-finite output");
    if (stats.peak > 2.0)
        fail(std::string(context) + ": output exceeded the final guard");
    if (requireSound && stats.rms < 1.0e-6)
        fail(std::string(context) + ": expected audible output, got silence");
}

void testMetadataAndState()
{
    std::printf("[1] Metadata, parameter record, and state\n");
    Host host;
    if (!host.proc.acceptsMidi() || host.proc.producesMidi() || host.proc.isMidiEffect())
        fail("MIDI metadata is not an input instrument");
    if (!host.proc.supportsDoublePrecisionProcessing())
        fail("double precision is disabled");
    if (host.proc.getNumPrograms() != 1 || host.proc.getProgramName(0) != "Default")
        fail("default program contract failed");
    if (host.byId.size() != 14)
        fail("expected 14 parameters");
    if (host.proc.getParameterTree().getSubgroups(false).size() != 6)
        fail("expected six hardware columns");

    const struct { const char* id; double centre; } skewed[] {
        { "cutoff", 1200.0 }, { "attack", 100.0 }, { "decay", 100.0 },
        { "release", 500.0 }, { "tide_rate", 0.5 }
    };
    for (const auto& item : skewed)
    {
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(host.byId[item.id]);
        if (parameter == nullptr)
        {
            fail(std::string("missing float parameter ") + item.id);
            continue;
        }
        const double midpoint = parameter->getNormalisableRange().convertFrom0to1(0.5);
        if (std::abs(midpoint - item.centre) > 0.05)
            fail(std::string("skew centre mismatch for ") + item.id);
    }

    host.setNorm("ratio", 0.73f);
    host.setNorm("cutoff", 0.61f);
    host.setNorm("width", 0.42f);
    const float savedRatio = host.norm("ratio");
    const float savedCutoff = host.norm("cutoff");
    const float savedWidth = host.norm("width");
    juce::MemoryBlock saved;
    host.proc.getStateInformation(saved);
    host.setDefaults();
    host.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    if (std::abs(host.norm("ratio") - savedRatio) > 1.0e-4f
        || std::abs(host.norm("cutoff") - savedCutoff) > 1.0e-4f
        || std::abs(host.norm("width") - savedWidth) > 1.0e-4f)
        fail("state round-trip changed parameter values: ratio=" + std::to_string(host.norm("ratio"))
             + " cutoff=" + std::to_string(host.norm("cutoff")) + " width=" + std::to_string(host.norm("width")));
    else
        pass("state round-trip preserved values");

    const char junk[] = "not a Nereid state";
    host.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    host.proc.setStateInformation(nullptr, 0);
    pass("corrupt and empty state handled safely");
}

void testNotesAndTail()
{
    std::printf("[2] MIDI note, float/double rendering, and release tail\n");
    for (int precision = 0; precision < 2; ++precision)
    {
        Host host;
        host.configure(44100.0, 256, 2);
        host.setDefaults();
        const auto on = noteOn();
        Stats first;
        if (precision == 0)
            first = host.runFloat(256, &on);
        else
            first = host.runDouble(256, &on);
        checkStats(first, precision == 0 ? "float note" : "double note", true);
        for (int block = 0; block < 12; ++block)
        {
            const auto stats = precision == 0 ? host.runFloat(256) : host.runDouble(256);
            checkStats(stats, "held note");
        }

        const auto off = noteOff();
        Stats tail;
        for (int block = 0; block < 500; ++block)
            tail = precision == 0 ? host.runFloat(256, block == 0 ? &off : nullptr)
                                  : host.runDouble(256, block == 0 ? &off : nullptr);
        checkStats(tail, "released note");
        if (tail.rms > 1.0e-4)
            fail("release did not decay to silence");
        if (std::abs(tail.mean) > 1.0e-4)
            fail("released output has a DC plateau");
    }
    pass("float and double notes render and release cleanly");

    Host mono;
    mono.configure(48000.0, 128, 1);
    mono.setDefaults();
    const auto on = noteOn(64);
    for (int block = 0; block < 8; ++block)
        checkStats(mono.runFloat(128, block == 0 ? &on : nullptr), "mono note", block == 7);
    pass("mono layout renders");
}

void testParameterEndpoints()
{
    std::printf("[3] Parameter endpoints and combined extremes\n");
    Host host;
    host.configure(44100.0, 128, 2);
    for (auto& [id, parameter] : host.byId)
    {
        for (float extreme : { 0.0f, 1.0f })
        {
            host.setDefaults();
            parameter->setValueNotifyingHost(extreme);
            const auto on = noteOn();
            for (int block = 0; block < 10; ++block)
            {
                const auto stats = host.runFloat(128, block == 0 ? &on : nullptr);
                checkStats(stats, (id + " endpoint").c_str());
            }
        }
    }

    host.setDefaults();
    for (auto& [id, parameter] : host.byId)
        parameter->setValueNotifyingHost(1.0f);
    const auto on = noteOn();
    for (int block = 0; block < 40; ++block)
        checkStats(host.runFloat(256, block == 0 ? &on : nullptr), "all parameters maximum");

    host.setDefaults();
    for (auto& [id, parameter] : host.byId)
        parameter->setValueNotifyingHost(0.0f);
    for (int block = 0; block < 20; ++block)
        checkStats(host.runFloat(256), "all parameters minimum");
    pass("endpoint and combined-extreme renders stayed finite and bounded");
}

void testBlockInvariance()
{
    std::printf("[4] Host block-size invariance\n");
    Host small;
    Host large;
    small.configure(44100.0, 128, 2);
    large.configure(44100.0, 512, 2);
    small.setDefaults();
    large.setDefaults();
    const auto on = noteOn(67);
    std::vector<float> a;
    std::vector<float> b;
    a.reserve(8192);
    b.reserve(8192);

    for (int block = 0; block < 64; ++block)
    {
        juce::AudioBuffer<float> buffer(2, 128);
        juce::MidiBuffer midi;
        if (block == 0)
            midi = on;
        allocationTrap = true;
        small.proc.processBlock(buffer, midi);
        allocationTrap = false;
        for (int i = 0; i < 128; ++i)
            a.push_back(buffer.getSample(0, i));
    }
    for (int block = 0; block < 16; ++block)
    {
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        if (block == 0)
            midi = on;
        allocationTrap = true;
        large.proc.processBlock(buffer, midi);
        allocationTrap = false;
        for (int i = 0; i < 512; ++i)
            b.push_back(buffer.getSample(0, i));
    }

    double difference = 0.0;
    double reference = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        const double d = static_cast<double>(a[i]) - b[i];
        difference += d * d;
        reference += static_cast<double>(b[i]) * b[i];
    }
    const double relativeDb = 20.0 * std::log10(std::sqrt(difference / a.size())
                                                / std::max(1.0e-12, std::sqrt(reference / b.size())));
    std::printf("       block-invariance difference %.2f dB\n", relativeDb);
    if (relativeDb > -80.0)
        fail("host block size changed the render by more than -80 dB");
    else
        pass("128 and 512 sample host blocks match");
}

void testTransitionClicks()
{
    std::printf("[5] Automation transition jumps\n");
    Host host;
    host.configure(44100.0, 128, 2);
    host.setDefaults();
    const auto on = noteOn(60, 127);
    double previous = 0.0;
    double maximumJump = 0.0;
    bool havePrevious = false;
    for (int block = 0; block < 240; ++block)
    {
        if (block % 16 == 0)
        {
            const bool high = (block / 16) % 2 == 0;
            host.setNorm("cutoff", high ? 1.0f : 0.0f);
            host.setNorm("master", high ? 1.0f : 0.0f);
            host.setNorm("width", high ? 1.0f : 0.0f);
            host.setNorm("tide_depth", high ? 1.0f : 0.0f);
        }
        juce::AudioBuffer<float> buffer(2, 128);
        juce::MidiBuffer midi;
        if (block == 0)
            midi = on;
        allocationTrap = true;
        host.proc.processBlock(buffer, midi);
        allocationTrap = false;
        for (int i = 0; i < 128; ++i)
        {
            const double value = buffer.getSample(0, i);
            if (!std::isfinite(value) || std::abs(value) > 2.0)
                fail("automation produced an unsafe sample");
            if (havePrevious)
                maximumJump = std::max(maximumJump, std::abs(value - previous));
            previous = value;
            havePrevious = true;
        }
    }
    std::printf("       maximum adjacent-sample jump %.5f\n", maximumJump);
    if (maximumJump > 0.25)
        fail("automation produced a transition click above 0.25 full scale");
    else
        pass("automated filter/output/width/Tide transitions stayed below 0.25 full scale");
}

void testSpectralSafety()
{
    std::printf("[6] Subsonic and ultrasonic band energy\n");
    constexpr int fftSize = 16384;
    for (bool maximumFM : { false, true })
    {
        Host host;
        host.configure(44100.0, 256, 2);
        host.setDefaults();
        if (maximumFM)
        {
            host.setNorm("index", 1.0f);
            host.setNorm("ratio", 1.0f);
            host.setNorm("tide_depth", 1.0f);
            host.setNorm("cutoff", 1.0f);
            host.setNorm("q", 1.0f);
        }
        const auto on = noteOn(60, 127);
        std::vector<float> samples(fftSize, 0.0f);
        for (int position = 0; position < fftSize; position += 256)
        {
            juce::AudioBuffer<float> buffer(2, 256);
            juce::MidiBuffer midi;
            if (position == 0)
                midi = on;
            allocationTrap = true;
            host.proc.processBlock(buffer, midi);
            allocationTrap = false;
            for (int i = 0; i < 256; ++i)
                samples[static_cast<std::size_t>(position + i)] = buffer.getSample(0, i);
        }

        std::vector<float> spectrum(2 * fftSize, 0.0f);
        for (int i = 0; i < fftSize; ++i)
        {
            const float window = 0.5f - 0.5f * std::cos(6.28318530717958647692 * i / (fftSize - 1));
            spectrum[static_cast<std::size_t>(i)] = samples[static_cast<std::size_t>(i)] * window;
        }
        juce::dsp::FFT fft(14);
        fft.performFrequencyOnlyForwardTransform(spectrum.data(), true);

        double subsonic = 0.0;
        double audible = 0.0;
        double ultrasonic = 0.0;
        const int nyquist = fftSize / 2;
        for (int bin = 1; bin <= nyquist; ++bin)
        {
            const double frequency = static_cast<double>(bin) * 44100.0 / fftSize;
            const double magnitude = spectrum[static_cast<std::size_t>(bin)];
            const double energy = magnitude * magnitude;
            if (frequency < 20.0)
                subsonic += energy;
            else if (frequency > 18000.0)
                ultrasonic += energy;
            else
                audible += energy;
        }
        const double total = subsonic + audible + ultrasonic;
        const double subsonicRatio = subsonic / std::max(1.0e-20, total);
        const double ultrasonicRatio = ultrasonic / std::max(1.0e-20, total);
        std::printf("       %s: subsonic %.3e, ultrasonic %.3e\n",
                    maximumFM ? "max-FM" : "default", subsonicRatio, ultrasonicRatio);
        if (total <= 1.0e-20 || subsonicRatio > 0.01 || ultrasonicRatio > 0.01)
            fail("unexpected subsonic/ultrasonic band concentration");
    }
    pass("sustained default and max-FM notes kept both out-of-band ratios below 1%");
}

void testHostBoundaries()
{
    std::printf("[7] Zero-length and oversized blocks\n");
    Host host;
    host.configure(44100.0, 64, 2);
    host.setDefaults();
    checkStats(host.runFloat(0), "zero-length float block");
    checkStats(host.runDouble(0), "zero-length double block");
    const auto on = noteOn();
    checkStats(host.runFloat(4096, &on), "oversized float block", true);
    const auto off = noteOff();
    checkStats(host.runDouble(4096, &off), "oversized double block");

    host.configure(192000.0, 64, 1);
    host.setDefaults();
    checkStats(host.runFloat(2048, &on), "oversized mono block at 192 kHz", true);
    pass("zero-length and oversized blocks stayed safe without allocation");
}

void testPolyphonySafety()
{
    std::printf("[8] Eight-voice worst-case gain and DC\n");
    Host host;
    host.configure(44100.0, 441, 2);
    host.setDefaults();
    for (auto& [id, parameter] : host.byId)
        parameter->setValueNotifyingHost(1.0f);
    // Excite the resonant/filter path immediately; all other controls remain max.
    host.setNorm("attack", 0.0f);
    host.setNorm("decay", 0.0f);

    juce::MidiBuffer chord;
    constexpr int notes[] { 48, 55, 60, 64, 67, 72, 76, 79 };
    for (int note : notes)
        chord.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(127)), 0);

    double rmsSum = 0.0;
    double peak = 0.0;
    double mean = 0.0;
    int measuredBlocks = 0;
    for (int block = 0; block < 300; ++block)
    {
        const auto stats = host.runFloat(441, block == 0 ? &chord : nullptr);
        checkStats(stats, "eight-voice maximum");
        if (block >= 100)
        {
            rmsSum += stats.rms * stats.rms;
            peak = std::max(peak, stats.peak);
            mean += stats.mean;
            ++measuredBlocks;
        }
    }
    const double rms = std::sqrt(rmsSum / measuredBlocks);
    mean /= measuredBlocks;
    std::printf("       max-poly peak %.5f, sustained RMS %.5f, mean %.3e\n", peak, rms, mean);
    if (peak > 2.0 || rms > 0.5)
        fail("eight-voice maximum has unsafe sustained output");
    if (std::abs(mean) > 1.0e-4)
        fail("eight-voice maximum has a DC plateau");
    else
        pass("eight-voice maximum remains bounded with no DC plateau");
}

void testRatesAndAutomation()
{
    std::printf("[9] Rates, lifecycle, and deterministic automation fuzz\n");
    std::mt19937 random(0x4e657265u);
    const double rates[] { 44100.0, 48000.0, 96000.0, 192000.0 };
    for (double rate : rates)
    {
        Host host;
        host.configure(rate, 128 + static_cast<int>(rate) % 256, 2);
        host.setDefaults();
        const auto on = noteOn();
        for (int block = 0; block < 24; ++block)
        {
            if (block % 4 == 0)
                host.setNorm("tide_depth", static_cast<float>(random() & 1));
            if (block % 7 == 0)
                host.setNorm("cutoff", static_cast<float>(random() % 1000) / 999.0f);
            const auto stats = block % 2 == 0 ? host.runFloat(128) : host.runDouble(128);
            checkStats(stats, "sample-rate automation");
            if (block == 0)
            {
                // The first block above intentionally has no event; send a fresh note.
                host.proc.reset();
                host.runFloat(128, &on);
            }
        }
        host.proc.releaseResources();
        host.proc.prepareToPlay(rate, 128);
        host.setDefaults();
        checkStats(host.runFloat(128, &on), "reprepared note", true);
    }
    pass("44.1–192 kHz, float/double, reset, and release/prepare paths stayed safe");
}

void testResetEqualsFresh()
{
    std::printf("[10] Reset equals a freshly prepared engine\n");
    const auto renderSequence = [](Host& host)
    {
        std::vector<float> result;
        const auto on = noteOn(60, 127);
        for (int block = 0; block < 16; ++block)
        {
            juce::AudioBuffer<float> buffer(2, 128);
            juce::MidiBuffer midi;
            if (block == 0)
                midi = on;
            allocationTrap = true;
            host.proc.processBlock(buffer, midi);
            allocationTrap = false;
            for (int i = 0; i < 128; ++i)
                result.push_back(buffer.getSample(0, i));
        }
        return result;
    };

    auto setPreset = [](Host& host)
    {
        host.setNorm("fine", 0.73f);
        host.setNorm("level", 0.61f);
        host.setNorm("ratio", 0.42f);
        host.setNorm("index", 0.81f);
        host.setNorm("cutoff", 0.67f);
        host.setNorm("q", 0.83f);
        host.setNorm("attack", 0.22f);
        host.setNorm("decay", 0.37f);
        host.setNorm("sustain", 0.48f);
        host.setNorm("release", 0.59f);
        host.setNorm("tide_rate", 0.71f);
        host.setNorm("tide_depth", 0.62f);
        host.setNorm("master", 0.73f);
        host.setNorm("width", 0.41f);
    };

    // Reset from defaults to a preset and compare with an engine prepared
    // directly with that preset.
    Host resetHost;
    resetHost.setDefaults();
    resetHost.configure(44100.0, 128, 2);
    const auto on = noteOn();
    resetHost.runFloat(128, &on);
    for (int block = 0; block < 7; ++block)
        resetHost.runFloat(128);
    setPreset(resetHost);
    resetHost.proc.reset();
    const auto resetRender = renderSequence(resetHost);

    Host freshHost;
    setPreset(freshHost);
    freshHost.configure(44100.0, 128, 2);
    const auto freshRender = renderSequence(freshHost);

    bool identical = resetRender.size() == freshRender.size();
    for (std::size_t i = 0; identical && i < resetRender.size(); ++i)
        identical = resetRender[i] == freshRender[i];
    if (!identical)
    {
        std::size_t firstDifference = 0;
        while (firstDifference < resetRender.size() && firstDifference < freshRender.size()
               && resetRender[firstDifference] == freshRender[firstDifference])
            ++firstDifference;
        if (firstDifference < resetRender.size() && firstDifference < freshRender.size())
            std::printf("       reset sample %.17g, fresh sample %.17g, delta %.17g\n",
                        static_cast<double>(resetRender[firstDifference]),
                        static_cast<double>(freshRender[firstDifference]),
                        static_cast<double>(resetRender[firstDifference]) - freshRender[firstDifference]);
        fail("reset did not reproduce a freshly prepared engine at sample "
             + std::to_string(firstDifference));
    }
    else
        pass("reset and fresh preparation produce identical renders");
}
} // namespace

int main()
{
    juce::ScopedNoDenormals noDenormals;
    std::printf("=== Nereid headless ASan+UBSan suite ===\n");
    testMetadataAndState();
    testNotesAndTail();
    testParameterEndpoints();
    testBlockInvariance();
    testTransitionClicks();
    testSpectralSafety();
    testHostBoundaries();
    testPolyphonySafety();
    testRatesAndAutomation();
    testResetEqualsFresh();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
