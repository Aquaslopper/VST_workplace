// Headless ASan+UBSan test suite for Mundwerk.
//
// Simulates a VST3 host: parameter record verification (DESIGN.md §6),
// neutral-point exactness, formant behaviour of the vowel pad, the
// audio-safety gates from DESIGN.md §5 (peak, decay, DC), block/rate
// audit bars B1/B2/B4, state round-trip and corrupt-state handling,
// and hostile-input fuzzing. GUI and host wrapping are not covered
// here (see tools/headless-test/README.md honest limits).

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;
std::mt19937 rng { 0xA11CE5u };

int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void pass(const std::string& msg)
{
    std::printf("  [PASS] %s\n", msg.c_str());
}

bool near(double a, double b, double tol) noexcept
{
    return std::abs(a - b) <= tol;
}

struct Host
{
    PluginProcessor proc;
    juce::MidiBuffer midi;
    double sr = 44100.0;
    int block = 512;
    std::map<std::string, juce::AudioParameterFloat*> byId;

    Host()
    {
        for (auto* p : proc.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                if (auto* floatParam = dynamic_cast<juce::AudioParameterFloat*>(p))
                    byId[withId->paramID.toStdString()] = floatParam;
    }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        if (! proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, block);
        proc.prepareToPlay(sr, block);
    }

    void setRaw(const std::string& id, float raw)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail("missing param: " + id); return; }
        auto& range = it->second->getNormalisableRange();
        it->second->setValueNotifyingHost(range.convertTo0to1(raw));
    }

    float raw(const std::string& id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? std::numeric_limits<float>::quiet_NaN() : it->second->get();
    }

    void setDefaults()
    {
        for (auto& [id, p] : byId)
        {
            juce::ignoreUnused(id);
            auto* base = static_cast<juce::AudioProcessorParameter*>(p);
            base->setValueNotifyingHost(base->getDefaultValue());
        }
    }

    // Renders numBlocks blocks of the generator into channel 0 (identical
    // on both channels when stereo), returns channel 0 samples.
    template <typename Gen>
    std::vector<float> renderWith(Gen&& gen, int numBlocks, int channels = 2)
    {
        std::vector<float> out;
        out.reserve(static_cast<size_t>(numBlocks) * static_cast<size_t>(block));
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> buf(channels, block);
            for (int c = 0; c < channels; ++c)
                for (int n = 0; n < block; ++n)
                    buf.setSample(c, n, static_cast<float>(gen(b * block + n)));

            proc.processBlock(buf, midi);
            for (int n = 0; n < block; ++n)
                out.push_back(buf.getSample(0, n));
        }
        return out;
    }

    std::vector<float> renderSine(double freq, double amp, double seconds, int channels = 2)
    {
        const int total = static_cast<int>(seconds * sr);
        const int numBlocks = (total + block - 1) / block;
        return renderWith([&](int n) { return amp * std::sin(kTwoPi * freq * n / sr); }, numBlocks, channels);
    }
};

double rmsRange(const std::vector<float>& samples, size_t begin, size_t end)
{
    double sum = 0.0;
    for (size_t i = begin; i < end && i < samples.size(); ++i)
        sum += static_cast<double>(samples[i]) * samples[i];

    const size_t count = end > begin ? end - begin : 1;
    return std::sqrt(sum / static_cast<double>(count));
}

double peakOf(const std::vector<float>& samples)
{
    double peak = 0.0;
    for (float s : samples)
        peak = std::max(peak, std::abs(static_cast<double>(s)));
    return peak;
}

bool allWithinGuard(const std::vector<float>& samples)
{
    for (float s : samples)
        if (! (s >= -2.0f && s <= 2.0f))
            return false;

    return true;
}

void testParameterRecord()
{
    std::printf("[1] Parameter record (DESIGN.md §6)\n");
    Host h;

    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("program name/count mismatch");
    if (! h.proc.supportsDoublePrecisionProcessing())
        fail("double precision not supported");
    if (! near(h.proc.getTailLengthSeconds(), 1.0, 1e-9))
        fail("tail length expected 1.0s");

    struct Expected { const char* id; float lo; float hi; float def; };
    const Expected expected[] = {
        { "front", 0.0f, 1.0f, 0.65f },
        { "open", 0.0f, 1.0f, 0.60f },
        { "shift", -12.0f, 12.0f, 0.0f },
        { "resonance", 0.7071f, 12.0f, 2.5f },
        { "env", 0.0f, 1.0f, 0.25f },
        { "spread", 0.0f, 1.0f, 0.20f },
        { "mix", 0.0f, 1.0f, 0.70f },
        { "level", -24.0f, 12.0f, 0.0f }
    };

    if (h.byId.size() != 8)
        fail("expected 8 float parameters, got " + std::to_string(h.byId.size()));

    for (const auto& e : expected)
    {
        auto it = h.byId.find(e.id);
        if (it == h.byId.end())
        {
            fail(std::string("missing parameter ") + e.id);
            continue;
        }

        const auto& range = it->second->getNormalisableRange();
        if (! near(range.start, e.lo, 1e-4) || ! near(range.end, e.hi, 1e-4))
            fail(std::string("range mismatch for ") + e.id);
        if (! near(it->second->get(), e.def, 1e-4))
            fail(std::string("default mismatch for ") + e.id + ": " + std::to_string(it->second->get()));
    }

    // Resonance skew: centre strictly interior, convertFrom0to1(0.5) == 2.5.
    {
        const auto& range = h.byId.at("resonance")->getNormalisableRange();
        if (! near(range.convertFrom0to1(0.5f), 2.5, 1e-3))
            fail("resonance skew centre != 2.5");
        if (! near(range.convertFrom0to1(0.25f), 0.99, 0.02))
            fail("resonance skew 0.25 point != ~0.99, got " + std::to_string(range.convertFrom0to1(0.25f)));
        if (! near(range.convertFrom0to1(0.75f), 5.97, 0.05))
            fail("resonance skew 0.75 point != ~5.97, got " + std::to_string(range.convertFrom0to1(0.75f)));
    }

    // Corner vowels from the shared definition (Peterson & Barney, DESIGN §2).
    const auto checkCorner = [](double front, double open, double f1, double f2, double f3, const char* name)
    {
        const auto got = PluginProcessor::formantFrequencies(front, open);
        if (! near(got[0], f1, 1.0) || ! near(got[1], f2, 1.0) || ! near(got[2], f3, 1.0))
            fail(std::string("corner formants wrong for ") + name);
    };

    checkCorner(1.0, 0.0, 270.0, 2290.0, 3010.0, "/i/");
    checkCorner(1.0, 1.0, 660.0, 1720.0, 2410.0, "/ae/");
    checkCorner(0.0, 1.0, 730.0, 1090.0, 2440.0, "/a/");
    checkCorner(0.0, 0.0, 300.0, 870.0, 2240.0, "/u/");

    pass("parameter record, skew curve and corner vowels verified");
}

void testNeutralExactness()
{
    std::printf("[2] Neutral points exact (Mix 0 %, Level 0 dB)\n");

    Host h;
    h.setRaw("mix", 0.0f);
    h.setRaw("level", 0.0f);
    h.configure(44100.0, 256);

    std::mt19937 localRng { 7u };
    std::uniform_real_distribution<float> dist(-0.9f, 0.9f);
    for (int blockIdx = 0; blockIdx < 4; ++blockIdx)
    {
        juce::AudioBuffer<float> buf(2, 256);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 256; ++n)
                buf.setSample(c, n, dist(localRng));

        const auto input = buf;
        h.proc.processBlock(buf, h.midi);

        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 256; ++n)
                if (buf.getSample(c, n) != input.getSample(c, n))
                {
                    fail("Mix 0% / Level 0dB is not bit-exact dry");
                    blockIdx = 99;
                    break;
                }
    }

    pass("Mix 100% dry at 0 dB reproduces the input bit-exactly");
}

void testFormantBehaviour()
{
    std::printf("[3] Formant behaviour (wet-only sine probes)\n");

    const auto probeRms = [](double front, double open, double freq)
    {
        Host h;
        h.setRaw("front", static_cast<float>(front));
        h.setRaw("open", static_cast<float>(open));
        h.setRaw("shift", 0.0f);
        h.setRaw("resonance", 6.0f);
        h.setRaw("env", 0.0f);
        h.setRaw("spread", 0.0f);
        h.setRaw("mix", 1.0f);
        h.setRaw("level", 0.0f);
        h.configure(44100.0, 512);

        const auto out = h.renderSine(freq, 0.5, 1.0);
        const size_t total = out.size();
        return rmsRange(out, total / 2, total);
    };

    const double atF1 = probeRms(1.0, 0.0, 270.0);        // /i/ F1
    const double offF1 = probeRms(1.0, 1.0, 270.0);       // /æ/ has F1 at 660: 270 must be weak
    const double offOctave = probeRms(1.0, 0.0, 540.0);   // one octave above /i/ F1

    const double ratioDb = 20.0 * std::log10(atF1 / std::max(offF1, 1e-12));
    const double octaveDb = 20.0 * std::log10(atF1 / std::max(offOctave, 1e-12));

    if (ratioDb < 6.0)
        fail("/i/ F1 probe not >= 6 dB above /æ/ at same probe: " + std::to_string(ratioDb) + " dB");
    if (octaveDb < 6.0)
        fail("/i/ F1 probe not >= 6 dB above octave probe: " + std::to_string(octaveDb) + " dB");

    pass("formant probes peak at the pad's F1 (ratios " + std::to_string(ratioDb) + " dB / "
         + std::to_string(octaveDb) + " dB)");
}

void testDecayAndDcGates()
{
    std::printf("[4] Decay gate and DC gate (DESIGN.md §5)\n");

    // Worst-case ring: max Q, min shift, Env/Spread max, wet only.
    {
        Host h;
        h.setRaw("resonance", 12.0f);
        h.setRaw("shift", -12.0f);
        h.setRaw("env", 1.0f);
        h.setRaw("spread", 1.0f);
        h.setRaw("mix", 1.0f);
        h.setRaw("level", 0.0f);
        h.configure(44100.0, 512);

        const int burstSamples = static_cast<int>(0.1 * h.sr);
        const int totalSamples = static_cast<int>(1.6 * h.sr);
        const int numBlocks = (totalSamples + h.block - 1) / h.block;
        const auto out = h.renderWith([&](int n)
        {
            return n < burstSamples
                ? 0.8 * std::sin(kTwoPi * 200.0 * n / h.sr) + 0.2 * std::sin(kTwoPi * 900.0 * n / h.sr)
                : 0.0;
        }, numBlocks);

        const double tailPeak = peakOf(std::vector<float>(out.begin() + static_cast<long>(1.1 * h.sr), out.end()));
        if (! (tailPeak < 1e-3))
            fail("decay gate: tail peak after 1.0 s of silence = " + std::to_string(tailPeak));
        if (! allWithinGuard(out))
            fail("decay render exceeded the ±2 guard");
    }

    // DC: zero-mean input must not create DC at Mix 100 %.
    {
        Host h;
        h.setRaw("mix", 1.0f);
        h.setRaw("level", 0.0f);
        h.configure(44100.0, 512);

        const auto out = h.renderSine(200.0, 0.5, 1.5);
        double mean = 0.0;
        const size_t begin = out.size() / 2;
        for (size_t i = begin; i < out.size(); ++i)
            mean += out[i];
        mean /= static_cast<double>(out.size() - begin);

        if (! (std::abs(mean) < 1e-3))
            fail("DC gate: sine-induced output mean = " + std::to_string(mean));
    }

    // DC step: wet path must block DC and decay back to ~0.
    {
        Host h;
        h.setRaw("mix", 1.0f);
        h.setRaw("level", 0.0f);
        h.configure(44100.0, 512);

        const int stepSamples = static_cast<int>(0.2 * h.sr);
        const int totalSamples = static_cast<int>(1.2 * h.sr);
        const int numBlocks = (totalSamples + h.block - 1) / h.block;
        const auto out = h.renderWith([&](int n) { return n < stepSamples ? 0.5 : 0.0; }, numBlocks);

        const double tailPeak = peakOf(std::vector<float>(out.begin() + static_cast<long>(0.7 * h.sr), out.end()));
        if (! (tailPeak < 1e-3))
            fail("DC gate: wet path did not decay to ~0 after DC step, tail = " + std::to_string(tailPeak));
    }

    pass("decay and DC gates hold");
}

void testHostileAndFuzz()
{
    std::printf("[5] Hostile inputs, endpoints, fuzz, rates (B2/B4)\n");

    const auto exercise = [&](Host& h, const std::string& what)
    {
        std::uniform_real_distribution<float> loud(-10.0f, 10.0f);
        for (int b = 0; b < 8; ++b)
        {
            juce::AudioBuffer<float> buf(2, h.block);
            for (int c = 0; c < 2; ++c)
            {
                for (int n = 0; n < h.block; ++n)
                {
                    const int idx = b * h.block + n;
                    float sample = 0.0f;
                    switch (idx % 5)
                    {
                        case 0: sample = (idx % 2 == 0) ? 1.0f : -1.0f; break;
                        case 1: sample = loud(rng); break;
                        case 2: sample = std::numeric_limits<float>::quiet_NaN(); break;
                        case 3: sample = std::numeric_limits<float>::infinity(); break;
                        default: sample = 0.9f * std::sin(kTwoPi * 440.0 * (idx % h.block) / h.sr); break;
                    }
                    buf.setSample(c, n, sample);
                }
            }

            h.proc.processBlock(buf, h.midi);
            for (int c = 0; c < 2; ++c)
                for (int n = 0; n < h.block; ++n)
                    if (! (buf.getSample(c, n) >= -2.0f && buf.getSample(c, n) <= 2.0f))
                    {
                        fail("guard violated (" + what + ") at ch " + std::to_string(c));
                        return;
                    }
        }
    };

    {
        Host h;
        h.configure(44100.0, 256);
        exercise(h, "defaults");
    }
    {
        Host h;
        h.setRaw("front", 0.0f); h.setRaw("open", 0.0f); h.setRaw("shift", -12.0f);
        h.setRaw("resonance", 0.7071f); h.setRaw("env", 0.0f); h.setRaw("spread", 0.0f);
        h.setRaw("mix", 0.0f); h.setRaw("level", -24.0f);
        h.configure(44100.0, 256);
        exercise(h, "all-min");
    }
    {
        Host h;
        h.setRaw("front", 1.0f); h.setRaw("open", 1.0f); h.setRaw("shift", 12.0f);
        h.setRaw("resonance", 12.0f); h.setRaw("env", 1.0f); h.setRaw("spread", 1.0f);
        h.setRaw("mix", 1.0f); h.setRaw("level", 12.0f);
        h.configure(44100.0, 256);
        exercise(h, "all-max");
    }
    for (double sr : { 44100.0, 96000.0, 192000.0 })
    {
        Host h;
        h.configure(sr, 256);
        exercise(h, "rate " + std::to_string(static_cast<int>(sr)));
    }
    {
        Host h; // mono
        h.configure(48000.0, 256, 1);
        std::uniform_real_distribution<float> loud(-5.0f, 5.0f);
        juce::AudioBuffer<float> buf(1, 256);
        for (int n = 0; n < 256; ++n)
            buf.setSample(0, n, loud(rng));
        h.proc.processBlock(buf, h.midi);
        for (int n = 0; n < 256; ++n)
            if (! (buf.getSample(0, n) >= -2.0f && buf.getSample(0, n) <= 2.0f))
                fail("guard violated (mono)");
    }
    {
        Host h; // double precision path
        h.configure(44100.0, 256);
        juce::AudioBuffer<double> buf(2, 256);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 256; ++n)
                buf.setSample(c, n, 0.8 * std::sin(kTwoPi * 330.0 * n / h.sr));
        h.proc.processBlock(buf, h.midi);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 256; ++n)
                if (! (buf.getSample(c, n) >= -2.0 && buf.getSample(c, n) <= 2.0))
                    fail("guard violated (double path)");
    }
    {
        Host h; // zero-length and oversized blocks
        h.configure(44100.0, 512);
        juce::AudioBuffer<float> empty(2, 0);
        h.proc.processBlock(empty, h.midi);

        juce::AudioBuffer<float> big(2, 8192);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 8192; ++n)
                big.setSample(c, n, 0.5f * std::sin(kTwoPi * 220.0 * n / h.sr));
        h.proc.processBlock(big, h.midi);
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < 8192; ++n)
                if (! (big.getSample(c, n) >= -2.0f && big.getSample(c, n) <= 2.0f))
                    fail("guard violated (oversized block)");
    }
    {
        Host h; // per-block automation fuzz
        h.configure(44100.0, 256);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        std::uniform_real_distribution<float> inDist(-1.0f, 1.0f);
        for (int b = 0; b < 200; ++b)
        {
            h.setRaw("front", unit(rng));
            h.setRaw("open", unit(rng));
            h.setRaw("shift", -12.0f + 24.0f * unit(rng));
            h.setRaw("resonance", 0.7071f + (12.0f - 0.7071f) * unit(rng));
            h.setRaw("env", unit(rng));
            h.setRaw("spread", unit(rng));
            h.setRaw("mix", unit(rng));
            h.setRaw("level", -24.0f + 36.0f * unit(rng));

            juce::AudioBuffer<float> buf(2, h.block);
            for (int c = 0; c < 2; ++c)
                for (int n = 0; n < h.block; ++n)
                    buf.setSample(c, n, inDist(rng));

            h.proc.processBlock(buf, h.midi);
            for (int c = 0; c < 2; ++c)
                for (int n = 0; n < h.block; ++n)
                    if (! (buf.getSample(c, n) >= -2.0f && buf.getSample(c, n) <= 2.0f))
                    {
                        fail("guard violated (automation fuzz block " + std::to_string(b) + ")");
                        b = 1000;
                        break;
                    }
        }
    }

    pass("hostile inputs, endpoints, rates and fuzz stay inside the guard");
}

void testPartitionInvariance()
{
    std::printf("[6] Partition invariance (B1)\n");

    const auto renderOnce = [](int blockSize)
    {
        Host h;
        h.setRaw("front", 0.4f);
        h.setRaw("open", 0.7f);
        h.setRaw("resonance", 4.0f);
        h.setRaw("env", 0.8f);
        h.setRaw("spread", 0.6f);
        h.setRaw("mix", 0.85f);
        h.configure(44100.0, blockSize);

        const int total = 44100;
        const int numBlocks = (total + blockSize - 1) / blockSize;
        return h.renderWith([](int n)
        {
            return 0.4 * std::sin(kTwoPi * 180.0 * n / 44100.0)
                 + 0.3 * std::sin(kTwoPi * 1240.0 * n / 44100.0);
        }, numBlocks);
    };

    const auto coarse = renderOnce(512);
    const auto fine = renderOnce(64);

    double maxDiff = 0.0;
    const size_t common = std::min(coarse.size(), fine.size());
    for (size_t i = 0; i < common; ++i)
        maxDiff = std::max(maxDiff, std::abs(static_cast<double>(coarse[i]) - fine[i]));

    if (! (maxDiff < 1e-4))
        fail("partition mismatch: max diff " + std::to_string(maxDiff));

    pass("512 vs 64 block renders agree (max diff " + std::to_string(maxDiff) + ")");
}

void testEnvAndSpread()
{
    std::printf("[7] Env follow and Spread are audible, exact at 0 %\n");

    const auto renderSineStereo = [](float envAmt, float spreadAmt, std::vector<float>& left, std::vector<float>& right)
    {
        Host h;
        h.setRaw("env", envAmt);
        h.setRaw("spread", spreadAmt);
        h.setRaw("mix", 1.0f);
        h.setRaw("level", 0.0f);
        h.configure(44100.0, 512);

        left.clear();
        right.clear();
        const int numBlocks = 44;
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> buf(2, 512);
            for (int c = 0; c < 2; ++c)
                for (int n = 0; n < 512; ++n)
                    buf.setSample(c, n, static_cast<float>(0.9 * std::sin(kTwoPi * 500.0 * (b * 512 + n) / 44100.0)));

            h.proc.processBlock(buf, h.midi);
            for (int n = 0; n < 512; ++n)
            {
                left.push_back(buf.getSample(0, n));
                right.push_back(buf.getSample(1, n));
            }
        }
    };

    std::vector<float> l0, r0, l1, r1;
    renderSineStereo(0.0f, 0.0f, l0, r0);
    renderSineStereo(1.0f, 0.0f, l1, r1);

    bool channelsIdenticalAtZero = l0.size() == r0.size();
    for (size_t i = 0; i < l0.size() && channelsIdenticalAtZero; ++i)
        channelsIdenticalAtZero = l0[i] == r0[i];

    if (! channelsIdenticalAtZero)
        fail("Spread 0% must keep channels identical");

    double envDiff = 0.0;
    for (size_t i = 0; i < std::min(l0.size(), l1.size()); ++i)
        envDiff = std::max(envDiff, std::abs(static_cast<double>(l0[i]) - l1[i]));

    if (! (envDiff > 0.01))
        fail("Env 100% does not audibly move the formants (diff " + std::to_string(envDiff) + ")");

    std::vector<float> ls, rs;
    renderSineStereo(0.0f, 1.0f, ls, rs);
    double spreadDiff = 0.0;
    for (size_t i = 0; i < std::min(ls.size(), rs.size()); ++i)
        spreadDiff = std::max(spreadDiff, std::abs(static_cast<double>(ls[i]) - rs[i]));

    if (! (spreadDiff > 0.01))
        fail("Spread 100% does not decorrelate channels (diff " + std::to_string(spreadDiff) + ")");

    pass("Env and Spread move the sound; Spread 0 % is exact");
}

void testStateAndReset()
{
    std::printf("[8] State round-trip, corrupt state, reset-equals-fresh\n");

    Host h;
    h.setRaw("front", 0.25f);
    h.setRaw("open", 0.8f);
    h.setRaw("shift", 3.5f);
    h.setRaw("resonance", 5.0f);
    h.setRaw("env", 0.6f);
    h.setRaw("spread", 0.9f);
    h.setRaw("mix", 0.4f);
    h.setRaw("level", -3.0f);
    h.configure(44100.0, 256);

    const auto renderPattern = [&h]()
    {
        return h.renderWith([](int n) { return 0.5 * std::sin(kTwoPi * 300.0 * n / 44100.0); }, 8);
    };

    const auto before = renderPattern();

    juce::MemoryBlock saved;
    h.proc.getStateInformation(saved);

    h.setDefaults();
    h.setRaw("level", 6.0f);
    h.proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));

    if (! near(h.raw("front"), 0.25, 1e-4) || ! near(h.raw("shift"), 3.5, 1e-3)
        || ! near(h.raw("resonance"), 5.0, 1e-2) || ! near(h.raw("level"), -3.0, 1e-3))
        fail("state round-trip changed parameter values");

    h.proc.prepareToPlay(44100.0, 256);
    const auto after = renderPattern();
    double maxDiff = 0.0;
    for (size_t i = 0; i < std::min(before.size(), after.size()); ++i)
        maxDiff = std::max(maxDiff, std::abs(static_cast<double>(before[i]) - after[i]));

    if (! (maxDiff < 1e-6))
        fail("state round-trip render differs: " + std::to_string(maxDiff));

    // Corrupt state must degrade safely, never blast.
    juce::MemoryBlock garbage(64);
    for (size_t i = 0; i < garbage.getSize(); ++i)
        garbage[i] = static_cast<juce::uint8>(rng());

    h.proc.setStateInformation(garbage.getData(), static_cast<int>(garbage.getSize()));
    const auto afterGarbage = h.renderSine(440.0, 0.8, 0.25);
    if (! allWithinGuard(afterGarbage) || peakOf(afterGarbage) < 1e-6)
        fail("corrupt state left the plugin dead or unsafe");

    // Old-form state: subset of attributes loads, the rest keep values.
    Host h2;
    h2.setDefaults();
    juce::XmlElement oldXml("mundwerk");
    oldXml.setAttribute("mix", 1.0);
    juce::MemoryBlock oldBlock;
    juce::AudioProcessor::copyXmlToBinary(oldXml, oldBlock);
    h2.proc.setStateInformation(oldBlock.getData(), static_cast<int>(oldBlock.getSize()));
    if (! near(h2.raw("mix"), 1.0, 1e-4) || ! near(h2.raw("front"), 0.65, 1e-4))
        fail("partial (old-form) state did not load cleanly");

    // Reset-equals-fresh.
    Host fresh;
    fresh.setRaw("mix", 0.85f);
    fresh.setRaw("resonance", 7.0f);
    fresh.configure(44100.0, 256);
    const auto freshOut = fresh.renderSine(240.0, 0.7, 0.5);

    Host reused;
    reused.setRaw("mix", 0.85f);
    reused.setRaw("resonance", 7.0f);
    reused.configure(44100.0, 256);
    (void) reused.renderSine(240.0, 0.7, 0.5); // dirty the state
    reused.proc.reset();
    reused.proc.prepareToPlay(44100.0, 256);
    const auto reusedOut = reused.renderSine(240.0, 0.7, 0.5);

    double resetDiff = 0.0;
    for (size_t i = 0; i < std::min(freshOut.size(), reusedOut.size()); ++i)
        resetDiff = std::max(resetDiff, std::abs(static_cast<double>(freshOut[i]) - reusedOut[i]));

    if (! (resetDiff < 1e-7))
        fail("reset does not reproduce a fresh instance: " + std::to_string(resetDiff));

    pass("state round-trip, corrupt state and reset behave");
}
} // namespace

int main()
{
    std::printf("=== Mundwerk headless ASan+UBSan suite ===\n");
    testParameterRecord();
    testNeutralExactness();
    testFormantBehaviour();
    testDecayAndDcGates();
    testHostileAndFuzz();
    testPartitionInvariance();
    testEnvAndSpread();
    testStateAndReset();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
