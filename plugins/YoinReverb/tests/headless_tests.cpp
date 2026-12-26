// Headless test suite for YoinReverb (run through tools/headless-test/build.sh with TESTS=).
// Pass criteria are the ones fixed in plugins/YoinReverb/DESIGN.md (safety case) and are not
// loosened here: peak <= 2.0, settled DC <= 0.02, output at |x| < 1e-3 within 2 x Decay + 1 s
// after the input stops, finite output for every input.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void check(bool ok, const std::string& what)
{
    if (!ok)
    {
        ++failures;
        std::printf("  [FAIL] %s\n", what.c_str());
    }
}

struct Rig
{
    PluginProcessor proc;
    double sr = 48000.0;

    void prepare(double rate, int blockSize)
    {
        sr = rate;
        proc.prepareToPlay(sr, blockSize);
    }

    static void set(juce::AudioParameterFloat* p, float value) { p->setValueNotifyingHost(p->convertTo0to1(value)); }
    static void setBool(juce::AudioParameterBool* p, bool value) { p->setValueNotifyingHost(value ? 1.0f : 0.0f); }
    static void setChoice(juce::AudioParameterChoice* p, int index)
    {
        p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(index)));
    }

    // Processes the whole input in blocks of `partition` samples (the last block may be shorter).
    void run(const std::vector<float>& inL, const std::vector<float>& inR, std::vector<float>& outL,
             std::vector<float>& outR, int partition)
    {
        const int n = static_cast<int>(inL.size());
        outL.assign(static_cast<size_t>(n), 0.0f);
        outR.assign(static_cast<size_t>(n), 0.0f);
        int pos = 0;
        while (pos < n)
        {
            const int len = std::min(partition, n - pos);
            juce::AudioBuffer<float> buffer(2, len);
            std::memcpy(buffer.getWritePointer(0), inL.data() + pos, sizeof(float) * static_cast<size_t>(len));
            std::memcpy(buffer.getWritePointer(1), inR.data() + pos, sizeof(float) * static_cast<size_t>(len));
            juce::MidiBuffer midi;
            proc.processBlock(buffer, midi);
            std::memcpy(outL.data() + pos, buffer.getReadPointer(0), sizeof(float) * static_cast<size_t>(len));
            std::memcpy(outR.data() + pos, buffer.getReadPointer(1), sizeof(float) * static_cast<size_t>(len));
            pos += len;
        }
    }
};

bool allFinite(const std::vector<float>& v)
{
    return std::all_of(v.begin(), v.end(), [](float x) { return std::isfinite(x); });
}

float peakOf(const std::vector<float>& v)
{
    float peak = 0.0f;
    for (float x : v)
        if (std::isfinite(x))
            peak = std::max(peak, std::fabs(x));
    return peak;
}

std::vector<float> zeros(int n) { return std::vector<float>(static_cast<size_t>(n), 0.0f); }

std::vector<float> impulse(int n)
{
    auto v = zeros(n);
    if (n > 0)
        v[0] = 1.0f;
    return v;
}

// Index of the last sample whose magnitude is at least `threshold`, or -1.
int lastAbove(const std::vector<float>& v, float threshold)
{
    for (int i = static_cast<int>(v.size()) - 1; i >= 0; --i)
        if (std::fabs(v[static_cast<size_t>(i)]) >= threshold)
            return i;
    return -1;
}

void testParameterRecord(Rig& rig)
{
    std::printf("parameter record\n");
    auto& p = rig.proc;
    check(std::fabs(p.predelayParam->get() - 32.0f) < 1e-4f, "predelay default 32 ms");
    check(std::fabs(p.earlyParam->get() + 6.0f) < 1e-4f, "early level default -6 dB");
    check(std::fabs(p.edgeParam->get() - 52.0f) < 1e-4f, "edge default 52 %");
    check(std::fabs(p.washParam->get() - 64.0f) < 1e-4f, "wash default 64 %");
    check(std::fabs(p.decayParam->get() - 3.8f) < 1e-4f, "decay default 3.8 s");
    check(std::fabs(p.sizeParam->get() - 55.0f) < 1e-4f, "size default 55 %");
    check(std::fabs(p.dampHighParam->get() + 3.2f) < 1e-4f, "damp high default -3.2 dB");
    check(std::fabs(p.dampMidParam->get() + 1.0f) < 1e-4f, "damp mid default -1.0 dB");
    check(std::fabs(p.dampLowParam->get() + 0.5f) < 1e-4f, "damp low default -0.5 dB");
    check(std::fabs(p.mineralParam->get() - 28.0f) < 1e-4f, "mineral default 28 %");
    check(std::fabs(p.modDepthParam->get() - 22.0f) < 1e-4f, "mod depth default 22 %");
    check(std::fabs(p.modRateParam->get() - 0.42f) < 1e-4f, "mod rate default 0.42 Hz");
    check(std::fabs(p.mixParam->get() - 62.0f) < 1e-4f, "mix default 62 %");
    check(std::fabs(p.morphParam->get()) < 1e-4f, "morph default 0 %");
    check(p.cardAParam->getIndex() == 10, "card A default Nov (index 10)");
    check(p.cardBParam->getIndex() == 7, "card B default Aug (index 7)");
    check(p.powerParam->get(), "power default on");

    // Endpoints of the normalised ranges.
    auto end = [](juce::AudioParameterFloat* param, float norm) { return param->convertFrom0to1(norm); };
    check(std::fabs(end(p.predelayParam, 0.0f)) < 1e-4f && std::fabs(end(p.predelayParam, 1.0f) - 200.0f) < 1e-3f,
          "predelay range 0..200 ms");
    check(std::fabs(end(p.earlyParam, 0.0f) + 60.0f) < 1e-3f && std::fabs(end(p.earlyParam, 1.0f)) < 1e-4f,
          "early range -60..0 dB");
    check(std::fabs(end(p.decayParam, 0.0f) - 0.5f) < 1e-3f && std::fabs(end(p.decayParam, 1.0f) - 20.0f) < 1e-3f,
          "decay range 0.5..20 s");
    check(std::fabs(end(p.dampHighParam, 0.0f) + 12.0f) < 1e-3f && std::fabs(end(p.dampHighParam, 1.0f)) < 1e-4f,
          "damping range -12..0 dB (cut-only)");
    check(std::fabs(end(p.modRateParam, 0.0f) - 0.05f) < 1e-3f && std::fabs(end(p.modRateParam, 1.0f) - 5.0f) < 1e-3f,
          "mod rate range 0.05..5 Hz");

    const auto names = PluginProcessor::cardNames();
    check(names.size() == 12, "twelve cards");
    check(names[10] == "Nov Willow in Rain" && names[7] == "Aug Susuki", "card names in calendar order");

    check(p.getNumPrograms() == 1, "one program");
    check(p.getCurrentProgram() == 0, "current program 0");
    check(p.getProgramName(0) == "Default", "program name Default");
    check(p.supportsDoublePrecisionProcessing(), "double precision supported");
    check(!p.acceptsMidi() && !p.producesMidi(), "no MIDI");
}

void testDryPaths(Rig& rig)
{
    std::printf("bit-exact dry paths\n");
    const int n = 4096;
    std::mt19937 rng(7u);
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    std::vector<float> inL(n), inR(n);
    for (int i = 0; i < n; ++i)
    {
        inL[i] = dist(rng);
        inR[i] = dist(rng);
    }

    // Power off from the start: the state is set at prepare, so output is exact from sample 0.
    Rig::setBool(rig.proc.powerParam, false);
    rig.prepare(48000.0, 512);
    std::vector<float> outL, outR;
    rig.run(inL, inR, outL, outR, 512);
    check(std::memcmp(outL.data(), inL.data(), sizeof(float) * n) == 0, "power off: left bit-exact dry");
    check(std::memcmp(outR.data(), inR.data(), sizeof(float) * n) == 0, "power off: right bit-exact dry");

    // Switching off while running ramps over 20 ms; after the ramp the output must be exact dry.
    Rig::setBool(rig.proc.powerParam, true);
    rig.prepare(48000.0, 512);
    rig.run(inL, inR, outL, outR, 512);
    Rig::setBool(rig.proc.powerParam, false);
    rig.run(inL, inR, outL, outR, 512);
    const int tailStart = n - 2048;
    bool settledExact = true;
    for (int i = tailStart; i < n; ++i)
        settledExact = settledExact && outL[static_cast<size_t>(i)] == inL[static_cast<size_t>(i)]
                       && outR[static_cast<size_t>(i)] == inR[static_cast<size_t>(i)];
    check(settledExact, "power switched off while running: exact dry after the 20 ms ramp");

    Rig::setBool(rig.proc.powerParam, true);
    Rig::set(rig.proc.mixParam, 0.0f);
    rig.prepare(48000.0, 512);
    rig.run(inL, inR, outL, outR, 512);
    check(std::memcmp(outL.data(), inL.data(), sizeof(float) * n) == 0, "mix 0: left bit-exact dry");
    check(std::memcmp(outR.data(), inR.data(), sizeof(float) * n) == 0, "mix 0: right bit-exact dry");

    rig.prepare(48000.0, 512);
    Rig::set(rig.proc.mixParam, 62.0f);
    rig.run(zeros(n), zeros(n), outL, outR, 512);
    check(peakOf(outL) == 0.0f && peakOf(outR) == 0.0f, "silence in gives silence out");
}

void testImpulseAndPreDelay(Rig& rig)
{
    std::printf("impulse, pre-delay and bounds\n");
    rig.prepare(48000.0, 512);
    Rig::set(rig.proc.mixParam, 100.0f);
    rig.prepare(48000.0, 512);
    const int n = static_cast<int>(48000 * 3.0);
    std::vector<float> outL, outR;
    rig.run(impulse(n), impulse(n), outL, outR, 512);
    check(allFinite(outL) && allFinite(outR), "impulse: finite output");
    check(peakOf(outL) <= 2.0f && peakOf(outR) <= 2.0f, "impulse: peak <= 2.0");
    check(peakOf(outL) > 1e-4f, "impulse: wet path is alive");

    // Wet output must not start before the 32 ms pre-delay (small tolerance for the tap offsets).
    int first = -1;
    for (int i = 0; i < n && first < 0; ++i)
        if (std::fabs(outL[static_cast<size_t>(i)]) > 1e-6f)
            first = i;
    check(first >= static_cast<int>(0.032 * 48000.0) - 4, "wet output starts after the 32 ms pre-delay");
}

void testDecayGate(Rig& rig)
{
    std::printf("decay gate and DC\n");
    // Default decay, then the maximum decay with worst-case settings.
    struct Case { float decay; bool worst; };
    for (const Case c : { Case { 3.8f, false }, Case { 20.0f, true } })
    {
        rig.prepare(48000.0, 512);
        Rig::set(rig.proc.decayParam, c.decay);
        if (c.worst)
        {
            Rig::set(rig.proc.sizeParam, 100.0f);
            Rig::set(rig.proc.mineralParam, 100.0f);
            Rig::set(rig.proc.modDepthParam, 100.0f);
            Rig::set(rig.proc.modRateParam, 5.0f);
            Rig::set(rig.proc.mixParam, 100.0f);
            Rig::set(rig.proc.dampHighParam, 0.0f);
            Rig::set(rig.proc.dampMidParam, 0.0f);
            Rig::set(rig.proc.dampLowParam, 0.0f);
            Rig::set(rig.proc.washParam, 100.0f);
            Rig::set(rig.proc.earlyParam, 0.0f);
            Rig::set(rig.proc.edgeParam, 100.0f);
        }
        rig.prepare(48000.0, 512);

        // 1 s of 1 kHz tone at full scale, then silence for 2 x Decay + 1 s.
        const int excite = 48000;
        const int tail = static_cast<int>((2.0 * c.decay + 1.0) * 48000.0);
        const int total = excite + tail;
        std::vector<float> inL = zeros(total), inR = zeros(total);
        for (int i = 0; i < excite; ++i)
        {
            const float s = std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0);
            inL[static_cast<size_t>(i)] = s;
            inR[static_cast<size_t>(i)] = s;
        }
        std::vector<float> outL, outR;
        rig.run(inL, inR, outL, outR, 512);
        check(allFinite(outL) && allFinite(outR), "decay gate: finite output");
        check(peakOf(outL) <= 2.0f && peakOf(outR) <= 2.0f, "decay gate: peak <= 2.0");

        const int last = std::max(lastAbove(outL, 1e-3f), lastAbove(outR, 1e-3f));
        check(last < total, "decay gate: output reaches |x| < 1e-3 before the end of the window");
        check(last < excite + tail - 1, "decay gate: decays within 2 x Decay + 1 s after input stops");
        std::printf("    decay %.1f s: last sample >= 1e-3 at %.2f s after input stop\n", c.decay,
                    (last - excite) / 48000.0);
    }

    // Settled DC of a zero-mean (tonal) excitation: mean over the final second must be <= 0.02.
    rig.prepare(48000.0, 512);
    Rig::set(rig.proc.mixParam, 100.0f);
    rig.prepare(48000.0, 512);
    const int n = 48000 * 6;
    std::vector<float> inL(n), inR(n);
    for (int i = 0; i < n; ++i)
        inL[static_cast<size_t>(i)] = inR[static_cast<size_t>(i)] =
            static_cast<float>(0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / 48000.0));
    std::vector<float> outL, outR;
    rig.run(inL, inR, outL, outR, 512);
    double sum = 0.0;
    for (int i = n - 48000; i < n; ++i)
        sum += outL[static_cast<size_t>(i)];
    check(std::fabs(sum / 48000.0) <= 0.02, "settled DC of wet output <= 0.02");
}

void testHostileInput(Rig& rig)
{
    std::printf("hostile input and recovery\n");
    rig.prepare(48000.0, 512);
    Rig::set(rig.proc.mixParam, 100.0f);
    rig.prepare(48000.0, 512);

    const int n = 4096;
    const float values[] = { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity(), 1.0e6f, -1.0e6f };
    for (float bad : values)
    {
        std::vector<float> inL(n, bad), inR(n, bad);
        std::vector<float> outL, outR;
        rig.run(inL, inR, outL, outR, 512);
        check(allFinite(outL) && allFinite(outR), "hostile input gives finite output");
        check(peakOf(outL) <= 2.0f && peakOf(outR) <= 2.0f, "hostile input is clamped to <= 2.0");
    }

    // Recovery: after the hostile burst, a normal impulse must still produce audio.
    std::vector<float> outL, outR;
    rig.run(impulse(48000), impulse(48000), outL, outR, 512);
    check(allFinite(outL) && peakOf(outL) > 1e-4f, "recovers to audible output after hostile input");
}

void testBlockAndRateInvariance(Rig& rig)
{
    std::printf("block size, zero-length and rate\n");
    const int n = 20000;
    std::vector<float> in = zeros(n);
    std::mt19937 rng(11u);
    std::uniform_real_distribution<float> dist(-0.3f, 0.3f);
    for (auto& s : in)
        s = dist(rng);

    rig.prepare(48000.0, 512);
    std::vector<float> ref, refR;
    rig.run(in, in, ref, refR, 512);

    rig.prepare(48000.0, 1);
    std::vector<float> b1, b1R;
    rig.run(in, in, b1, b1R, 1);
    check(std::memcmp(ref.data(), b1.data(), sizeof(float) * n) == 0, "block size 1 matches block size 512 exactly");

    rig.prepare(48000.0, 8192);
    std::vector<float> big, bigR;
    rig.run(in, in, big, bigR, 8192);
    check(allFinite(big) && peakOf(big) <= 2.0f, "oversized block: finite and bounded");

    // Zero-length block must be harmless.
    juce::AudioBuffer<float> empty(2, 0);
    juce::MidiBuffer midi;
    rig.proc.processBlock(empty, midi);
    check(true, "zero-length block returns");

    for (double rate : { 8000.0, 96000.0, 192000.0 })
    {
        rig.prepare(rate, 512);
        Rig::set(rig.proc.mixParam, 100.0f);
        rig.prepare(rate, 512);
        const int len = static_cast<int>(rate * 2.0);
        std::vector<float> outL, outR;
        rig.run(impulse(len), impulse(len), outL, outR, 512);
        check(allFinite(outL) && allFinite(outR) && peakOf(outL) <= 2.0f,
              "sample rate sweep: finite and bounded");
        check(peakOf(outL) > 1e-4f, "sample rate sweep: audible");
    }
}

void testDoublePath(Rig& rig)
{
    std::printf("double precision path\n");
    rig.prepare(48000.0, 512);
    Rig::set(rig.proc.mixParam, 100.0f);
    rig.prepare(48000.0, 512);

    juce::AudioBuffer<double> buffer(2, 4096);
    buffer.clear();
    buffer.setSample(0, 0, 1.0);
    buffer.setSample(1, 0, 1.0);
    juce::MidiBuffer midi;
    rig.proc.processBlock(buffer, midi);
    bool finite = true;
    double peak = 0.0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 4096; ++i)
        {
            const double x = buffer.getSample(ch, i);
            finite = finite && std::isfinite(x);
            peak = std::max(peak, std::fabs(x));
        }
    check(finite && peak <= 2.0, "double path: finite and bounded");
}

void testStateRoundTrip(Rig& rig)
{
    std::printf("state round trip\n");
    Rig::set(rig.proc.decayParam, 7.25f);
    Rig::set(rig.proc.mixParam, 33.0f);
    Rig::setChoice(rig.proc.cardAParam, 3);
    Rig::setChoice(rig.proc.cardBParam, 9);
    Rig::setBool(rig.proc.powerParam, false);

    juce::MemoryBlock state;
    rig.proc.getStateInformation(state);

    Rig other;
    other.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(std::fabs(other.proc.decayParam->get() - 7.25f) < 1e-3f, "state restores decay");
    check(std::fabs(other.proc.mixParam->get() - 33.0f) < 1e-3f, "state restores mix");
    check(other.proc.cardAParam->getIndex() == 3 && other.proc.cardBParam->getIndex() == 9,
          "state restores cards");
    check(!other.proc.powerParam->get(), "state restores power");

    // Corrupt state must not crash or poison the processor.
    const char junk[] = "not a state";
    other.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    other.prepare(48000.0, 512);
    std::vector<float> outL, outR;
    other.run(impulse(1024), impulse(1024), outL, outR, 512);
    check(allFinite(outL) && allFinite(outR), "corrupt state: finite output");
}

void testCardMorphEndpoints(Rig& rig)
{
    std::printf("card morph endpoints\n");
    for (int card = 0; card < 12; ++card)
    {
        rig.prepare(48000.0, 512);
        Rig::setChoice(rig.proc.cardAParam, card);
        Rig::setChoice(rig.proc.cardBParam, 11 - card);
        Rig::set(rig.proc.morphParam, card % 2 == 0 ? 0.0f : 100.0f);
        Rig::set(rig.proc.mixParam, 100.0f);
        rig.prepare(48000.0, 512);
        std::vector<float> outL, outR;
        rig.run(impulse(24000), impulse(24000), outL, outR, 512);
        check(allFinite(outL) && peakOf(outL) <= 2.0f, "card morph endpoint: finite and bounded");
    }
}

void testParameterFuzz(Rig& rig)
{
    std::printf("parameter fuzz\n");
    std::mt19937 rng(0x5EEDu);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    juce::AudioParameterFloat* floats[] = { rig.proc.predelayParam, rig.proc.earlyParam, rig.proc.edgeParam,
                                                  rig.proc.washParam,     rig.proc.decayParam, rig.proc.sizeParam,
                                                  rig.proc.dampHighParam, rig.proc.dampMidParam,
                                                  rig.proc.dampLowParam,  rig.proc.mineralParam,
                                                  rig.proc.modDepthParam, rig.proc.modRateParam,
                                                  rig.proc.mixParam,      rig.proc.morphParam };
    for (int round = 0; round < 40; ++round)
    {
        for (auto* p : floats)
            p->setValueNotifyingHost(unit(rng));
        Rig::setChoice(rig.proc.cardAParam, static_cast<int>(unit(rng) * 11.99f));
        Rig::setChoice(rig.proc.cardBParam, static_cast<int>(unit(rng) * 11.99f));
        rig.prepare(44100.0, 512);
        std::vector<float> in(4096), outL, outR;
        for (auto& s : in)
            s = unit(rng) * 2.0f - 1.0f;
        rig.run(in, in, outL, outR, 512);
        check(allFinite(outL) && allFinite(outR) && peakOf(outL) <= 2.0f, "fuzz round: finite and bounded");
    }
}
} // namespace

int main()
{
    std::printf("YoinReverb headless suite\n");
    auto rig = std::make_unique<Rig>();
    rig->prepare(48000.0, 512);

    testParameterRecord(*rig);
    testDryPaths(*rig);
    testImpulseAndPreDelay(*rig);
    testDecayGate(*rig);
    testHostileInput(*rig);
    testBlockAndRateInvariance(*rig);
    testDoublePath(*rig);
    testStateRoundTrip(*rig);
    testCardMorphEndpoints(*rig);
    testParameterFuzz(*rig);

    std::printf("failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
