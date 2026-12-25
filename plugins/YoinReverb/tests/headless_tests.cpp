// Headless ASan+UBSan test suite for YoinReverb.
// Runs via:
//   TESTS=plugins/YoinReverb/tests/headless_tests.cpp ./tools/headless-test/build.sh plugins/YoinReverb
//   timeout 120s tools/headless-test/build/harness 1

#include "PluginProcessor.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

namespace
{
std::atomic<bool> trapArmed { false };
std::atomic<long> trapCount { 0 };
}

void* operator new(std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size)
{
    if (trapArmed.load(std::memory_order_relaxed))
        trapCount.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size))
        return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace
{
int failures = 0;
int checks = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void check(bool cond, const std::string& msg)
{
    ++checks;
    if (!cond) fail(msg);
}

bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }

enum class InputMode { Sine, Silence, Impulse, Dc, Noise, Hostile };

struct Host
{
    PluginProcessor proc;
    double sr = 48000.0;
    int preparedBlock = 512;
    double phaseL = 0.0, phaseR = 0.0;
    std::uint64_t sampleIndex = 0;
    std::mt19937 rng { 0x5EEDu };
    juce::MidiBuffer midi;
    int impulseAt = -1;
    double dcValue = 0.5;
    double peak = 0.0;
    bool finite = true;

    std::map<std::string, juce::AudioParameterFloat*> byId;
    std::map<std::string, juce::AudioParameterChoice*> choiceById;
    std::map<std::string, juce::AudioParameterBool*> boolById;

    void indexParams()
    {
        byId.clear();
        choiceById.clear();
        boolById.clear();
        for (auto* p : proc.getParameters())
        {
            if (auto* fp = dynamic_cast<juce::AudioParameterFloat*>(p))
                byId[fp->paramID.toStdString()] = fp;
            else if (auto* cp = dynamic_cast<juce::AudioParameterChoice*>(p))
                choiceById[cp->paramID.toStdString()] = cp;
            else if (auto* bp = dynamic_cast<juce::AudioParameterBool*>(p))
                boolById[bp->paramID.toStdString()] = bp;
        }
    }

    void setRaw(const char* id, double v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown float param ") + id); return; }
        it->second->setValueNotifyingHost(it->second->convertTo0to1(static_cast<float>(v)));
    }

    void setCard(int idx)
    {
        auto* c = choiceById["card"];
        c->setValueNotifyingHost(c->convertTo0to1(static_cast<float>(idx)));
    }

    void setActive(bool on) { boolById["active"]->setValueNotifyingHost(on ? 1.0f : 0.0f); }

    void setAllDefaults()
    {
        for (auto* p : proc.getParameters())
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        preparedBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, preparedBlock);
        proc.prepareToPlay(sr, preparedBlock);
        peak = 0.0;
        finite = true;
        return ok;
    }

    void resetInput()
    {
        phaseL = phaseR = 0.0;
        sampleIndex = 0;
        rng.seed(0x5EEDu);
    }

    double fillSample(InputMode mode, int ch)
    {
        const double freq = ch == 0 ? 440.0 : 660.0;
        double& ph = ch == 0 ? phaseL : phaseR;
        ph += freq / sr;
        if (ph >= 1.0) ph -= 1.0;

        switch (mode)
        {
            case InputMode::Sine:    return 0.5 * std::sin(6.283185307179586 * ph);
            case InputMode::Silence: return 0.0;
            case InputMode::Impulse: return (ch == 0 && impulseAt >= 0 && static_cast<std::uint64_t>(impulseAt) == sampleIndex) ? 1.0 : 0.0;
            case InputMode::Dc:      return dcValue;
            case InputMode::Noise:   return std::uniform_real_distribution<double>(-1.0, 1.0)(rng);
            case InputMode::Hostile:
                if (sampleIndex % 503 == 0)
                {
                    static constexpr double p[] = {
                        std::numeric_limits<double>::quiet_NaN(),
                        std::numeric_limits<double>::infinity(),
                        -std::numeric_limits<double>::infinity(),
                        1.0e6, -1.0e6, 1.0e-30, 3.5, -3.5
                    };
                    return ch == 0 ? p[(sampleIndex / 503) % 8] : -p[(sampleIndex / 503) % 8];
                }
                return 0.5 * std::sin(6.283185307179586 * ph);
        }
        return 0.0;
    }

    template <typename T>
    double runT(int n, InputMode mode, std::vector<T>* capture = nullptr)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        const int inCh  = proc.getChannelCountOfBus(true, 0);
        const int bufCh = std::max(std::max(inCh, outCh), 1);
        juce::AudioBuffer<T> buf(bufCh, juce::jmax(0, n));
        buf.clear();

        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < inCh; ++c)
                buf.setSample(c, i, static_cast<T>(fillSample(mode, c)));
            ++sampleIndex;
        }

        proc.processBlock(buf, midi);

        double blockPeak = 0.0, sum = 0.0;
        long double count = 0;
        for (int c = 0; c < outCh; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (!std::isfinite(x)) finite = false;
                else
                {
                    blockPeak = std::max(blockPeak, std::abs(x));
                    sum += x * x;
                    ++count;
                }
            }
        }
        if (capture != nullptr)
        {
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < outCh; ++c)
                    capture->push_back(buf.getSample(c, i));
        }
        peak = std::max(peak, blockPeak);
        if (peak > 2.0) fail("output exceeded [-2.0, 2.0] safety clamp");
        return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
    }

    double run(int n, InputMode mode, std::vector<float>* cap = nullptr) { return runT<float>(n, mode, cap); }
    double runDouble(int n, InputMode mode, std::vector<double>* cap = nullptr) { return runT<double>(n, mode, cap); }

    void settle(double sec)
    {
        const int blocks = std::max(1, static_cast<int>(std::ceil(sec * sr / 512.0)));
        for (int i = 0; i < blocks; ++i) run(512, InputMode::Silence);
    }
};

void testParameterRecord()
{
    std::printf("[test] parameter record\n");
    Host h;
    h.indexParams();
    check(h.proc.getParameters().size() == 15, "expected 15 parameters");
    check(h.byId.size() == 13, "expected 13 float parameters");
    check(h.choiceById.size() == 1, "expected 1 choice parameter (card)");
    check(h.boolById.size() == 1, "expected 1 bool parameter (active)");

    check(near(h.byId["predelay"]->get(), 32.0, 0.1), "predelay default 32 ms");
    check(near(h.byId["early_level"]->get(), -6.0, 0.1), "early_level default -6.0 dB");
    check(near(h.byId["wash"]->get(), 64.0, 0.1), "wash default 64%");
    check(near(h.byId["decay"]->get(), 3.8, 0.05), "decay default 3.8 s");
    check(near(h.byId["size"]->get(), 55.0, 0.1), "size default 55%");
    check(near(h.byId["damp_high"]->get(), -3.2, 0.1), "damp_high default -3.2 dB");
    check(near(h.byId["damp_mid"]->get(), -1.0, 0.1), "damp_mid default -1.0 dB");
    check(near(h.byId["damp_low"]->get(), -0.5, 0.1), "damp_low default -0.5 dB");
    check(near(h.byId["pigment"]->get(), 28.0, 0.1), "pigment default 28%");
    check(near(h.byId["mod_depth"]->get(), 22.0, 0.1), "mod_depth default 22%");
    check(near(h.byId["mod_rate"]->get(), 0.42, 0.02), "mod_rate default 0.42 Hz");
    check(near(h.byId["mix"]->get(), 62.0, 0.1), "mix default 62%");
    check(h.choiceById["card"]->getIndex() == 10, "card default 10 (Nov: Yanagi)");
    check(h.boolById["active"]->get(), "active default true");

    check(h.proc.hasEditor(), "hasEditor() == true");
    check(h.proc.supportsDoublePrecisionProcessing(), "supportsDoublePrecisionProcessing() == true");
    check(h.proc.getProgramName(0) == "Default", "getProgramName(0) == Default");
}

void testImpulseTail()
{
    std::printf("[test] impulse reverb tail & decay\n");
    Host h;
    h.indexParams();
    check(h.configure(48000.0, 512), "configure 48k");
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    h.settle(0.1);

    h.resetInput();
    h.impulseAt = 0;
    std::vector<float> out;
    h.run(48000, InputMode::Impulse, &out);
    h.impulseAt = -1;
    check(h.finite && h.peak <= 2.0, "impulse finite & bounded");

    // Mix 100% pure wet: sample 0 must be 0.0
    check(!out.empty() && out[0] == 0.0f, "mix 100%: dry leaked at t=0");

    // Tail energy present after pre-delay + ER
    double earlyRms = 0.0, lateRms = 0.0;
    const int nFrames = static_cast<int>(out.size()) / 2;
    for (int i = 2000; i < 10000 && i < nFrames; ++i)
        earlyRms += out[static_cast<size_t>(2 * i)] * out[static_cast<size_t>(2 * i)];
    for (int i = 24000; i < 48000 && i < nFrames; ++i)
        lateRms += out[static_cast<size_t>(2 * i)] * out[static_cast<size_t>(2 * i)];
    earlyRms = std::sqrt(earlyRms / 8000.0);
    lateRms  = std::sqrt(lateRms / 24000.0);
    std::printf("  [note] earlyRms=%.4f lateRms=%.4f\n", earlyRms, lateRms);
    check(earlyRms > 0.001, "impulse: early/bloom energy missing");
    check(lateRms > 0.0001 && lateRms < earlyRms, "impulse: late tail missing or not decaying");
}

void testMixZeroAndBypass()
{
    std::printf("[test] mix 0%% and active bypass bit-exact dry\n");
    Host h;
    h.indexParams();
    h.configure(48000.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 0.0);
    h.settle(0.1);

    juce::AudioBuffer<float> buf(2, 1024);
    std::vector<float> orig(2048);
    for (int i = 0; i < 1024; ++i)
    {
        const float l = 0.5f * std::sin(0.05f * i);
        const float r = 0.3f * std::cos(0.07f * i);
        buf.setSample(0, i, l);
        buf.setSample(1, i, r);
        orig[static_cast<size_t>(i)] = l;
        orig[static_cast<size_t>(1024 + i)] = r;
    }
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
    bool exact = true;
    for (int i = 0; i < 1024; ++i)
        if (buf.getSample(0, i) != orig[static_cast<size_t>(i)]
            || buf.getSample(1, i) != orig[static_cast<size_t>(1024 + i)])
            exact = false;
    check(exact, "mix 0%: not bit-exact dry");

    // Active OFF bypass
    h.setRaw("mix", 100.0);
    h.setActive(false);
    h.settle(0.1);
    for (int i = 0; i < 1024; ++i)
    {
        buf.setSample(0, i, orig[static_cast<size_t>(i)]);
        buf.setSample(1, i, orig[static_cast<size_t>(1024 + i)]);
    }
    h.proc.processBlock(buf, midi);
    exact = true;
    for (int i = 0; i < 1024; ++i)
        if (buf.getSample(0, i) != orig[static_cast<size_t>(i)]
            || buf.getSample(1, i) != orig[static_cast<size_t>(1024 + i)])
            exact = false;
    check(exact, "active OFF: not bit-exact dry");
}

void testWorstCaseAndDc()
{
    std::printf("[test] worst-case boundedness (8k..192k) & DC rejection\n");
    const double rates[] = { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    for (double r : rates)
    {
        Host h;
        h.indexParams();
        check(h.configure(r, 512), "configure failed");
        h.setAllDefaults();
        h.setRaw("decay", 20.0);
        h.setRaw("size", 10.0);
        h.setRaw("wash", 100.0);
        h.setRaw("damp_high", 0.0);
        h.setRaw("damp_mid", 0.0);
        h.setRaw("damp_low", 0.0);
        h.setRaw("pigment", 100.0);
        h.setRaw("mod_depth", 100.0);
        h.setRaw("mod_rate", 4.0);
        h.setRaw("early_level", 6.0);
        h.setRaw("mix", 100.0);
        h.settle(0.05);

        const int blocks = std::max(10, static_cast<int>(0.5 * r / 512.0));
        for (int b = 0; b < blocks; ++b)
            h.run(512, InputMode::Noise);
        check(h.finite && h.peak <= 2.0, "worst-case unbounded at " + std::to_string(r));
        std::printf("  [note] %.0f Hz worst-case peak = %.4f\n", r, h.peak);
    }

    // DC test at 48 kHz
    Host hdc;
    hdc.indexParams();
    hdc.configure(48000.0, 512);
    hdc.setAllDefaults();
    hdc.setRaw("decay", 20.0);
    hdc.setRaw("pigment", 100.0);
    hdc.setRaw("mix", 100.0);
    hdc.dcValue = 0.5;
    std::vector<float> tail;
    for (int i = 0; i < 4; ++i)
    {
        std::vector<float> blk;
        hdc.run(24000, InputMode::Dc, &blk);
        if (i == 3) tail = blk;
    }
    double mean = 0.0;
    for (float v : tail) mean += v;
    mean /= static_cast<double>(tail.empty() ? 1 : tail.size());
    std::printf("  [note] settled DC wet mean = %.5f\n", mean);
    check(hdc.finite && hdc.peak <= 2.0 && near(mean, 0.0, 0.05), "DC rejection failed");
}

void testHostileAndDouble()
{
    std::printf("[test] hostile input & double precision recovery\n");
    Host h;
    h.indexParams();
    h.configure(48000.0, 512);
    h.setAllDefaults();
    h.setRaw("mix", 100.0);
    for (int i = 0; i < 30; ++i) h.run(512, InputMode::Hostile);
    check(h.finite && h.peak <= 2.0, "hostile float failed");
    const double rms = h.run(24000, InputMode::Sine);
    check(rms > 0.02, "hostile float did not recover");

    Host hd;
    hd.indexParams();
    hd.configure(48000.0, 512);
    hd.setAllDefaults();
    hd.setRaw("mix", 100.0);
    for (int i = 0; i < 20; ++i) hd.runDouble(512, InputMode::Hostile);
    check(hd.finite && hd.peak <= 2.0, "hostile double failed");
    const double rmsd = hd.runDouble(24000, InputMode::Sine);
    check(rmsd > 0.02, "hostile double did not recover");
}

void testPartitionInvarianceAndReset()
{
    std::printf("[test] partition invariance (B1) & reset-equals-fresh\n");
    auto render = [](int blockSize)
    {
        Host h;
        h.indexParams();
        h.configure(48000.0, 512);
        h.setAllDefaults();
        h.settle(0.1);
        h.resetInput();
        std::vector<float> out;
        int done = 0;
        while (done < 12000)
        {
            const int n = std::min(blockSize, 12000 - done);
            h.run(n, InputMode::Sine, &out);
            done += n;
        }
        return out;
    };

    const auto ref = render(512);
    for (int bs : { 1, 7, 64, 1024, 4099 })
        check(render(bs) == ref, "partition invariance failed for block size " + std::to_string(bs));

    // Reset equals fresh
    Host used;
    used.indexParams();
    used.configure(48000.0, 512);
    used.setAllDefaults();
    used.run(12000, InputMode::Noise);
    used.configure(48000.0, 512);
    used.resetInput();
    std::vector<float> afterReset;
    used.run(6000, InputMode::Sine, &afterReset);

    Host fresh;
    fresh.indexParams();
    fresh.setAllDefaults();
    fresh.configure(48000.0, 512);
    fresh.resetInput();
    std::vector<float> freshOut;
    fresh.run(6000, InputMode::Sine, &freshOut);
    check(afterReset == freshOut, "reset-equals-fresh failed");
}

void testNoAllocAndStateAndCards()
{
    std::printf("[test] zero-alloc processBlock, state round-trip, 12 cards\n");
    Host h;
    h.indexParams();
    h.configure(48000.0, 512);
    h.setAllDefaults();
    h.settle(0.1);

    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 512; ++i)
    {
        buf.setSample(0, i, 0.4f * std::sin(0.05f * i));
        buf.setSample(1, i, 0.4f * std::cos(0.07f * i));
    }

    trapCount.store(0, std::memory_order_relaxed);
    trapArmed.store(true, std::memory_order_relaxed);
    for (int i = 0; i < 50; ++i) h.proc.processBlock(buf, midi);
    trapArmed.store(false, std::memory_order_relaxed);
    check(trapCount.load() == 0, "processBlock allocated heap memory");

    // Zero-length & oversized block (B4)
    juce::AudioBuffer<float> empty(2, 0);
    h.proc.processBlock(empty, midi);
    check(h.run(8192, InputMode::Sine) > 0.01 && h.finite, "oversized block failed");

    // Twelve cards morphing
    for (int c = 0; c < PluginProcessor::kNumCards; ++c)
    {
        h.setCard(c);
        const double rms = h.run(2048, InputMode::Sine);
        check(h.finite && h.peak <= 2.0 && rms > 0.01, "card " + std::to_string(c) + " failed");
    }

    // State round-trip
    h.setRaw("decay", 7.5);
    h.setRaw("mix", 45.0);
    h.setCard(0);
    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(near(h.byId["decay"]->get(), 7.5, 0.05), "state decay round-trip");
    check(near(h.byId["mix"]->get(), 45.0, 0.2), "state mix round-trip");
    check(h.choiceById["card"]->getIndex() == 0, "state card round-trip");

    // Corrupt state ignored
    const char junk[] = "not-xml";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    check(near(h.byId["decay"]->get(), 7.5, 0.05), "corrupt state modified parameter");

    // Mono layout
    check(h.configure(48000.0, 512, 1), "mono configure");
    check(h.run(4096, InputMode::Sine) > 0.01 && h.finite && h.peak <= 2.0, "mono failed");
}

void testFuzz(int rounds)
{
    std::printf("[test] automation fuzz (%d round(s))\n", rounds);
    Host h;
    h.indexParams();
    h.configure(48000.0, 512);
    std::mt19937 rng(0xCAFEu);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const int bs[] = { 1, 13, 64, 512, 1024 };

    for (int b = 0; b < 80 * rounds; ++b)
    {
        for (auto* p : h.proc.getParameters())
            if (u(rng) < 0.35f)
                p->setValueNotifyingHost(u(rng));
        h.run(bs[rng() % 5], rng() % 2 == 0 ? InputMode::Noise : InputMode::Sine);
        if (!h.finite || h.peak > 2.0) { fail("fuzz unbounded/non-finite"); break; }
    }
    h.setAllDefaults();
    h.settle(0.1);
    check(h.run(8192, InputMode::Sine) > 0.01 && h.finite, "fuzz: dead after automation");
}
} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 1;

    testParameterRecord();
    testImpulseTail();
    testMixZeroAndBypass();
    testWorstCaseAndDc();
    testHostileAndDouble();
    testPartitionInvarianceAndReset();
    testNoAllocAndStateAndCards();
    testFuzz(rounds);

    std::printf("%s (%d failure(s), %d checks)\n",
                failures == 0 ? "PASS" : "FAIL", failures, checks);
    return failures == 0 ? 0 : 1;
}
