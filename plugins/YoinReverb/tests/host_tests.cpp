// Headless host-wrapper suite for YoinReverb (processor path only; the
// GUI is stubbed by the harness and never instantiated — see
// tools/headless-test/README.md "honest limits").
//
// YoinReverb has no APVTS, so this runs through the shared harness:
//   TESTS=plugins/YoinReverb/tests/host_tests.cpp \
//       timeout 600s bash tools/headless-test/build.sh plugins/YoinReverb
//   tools/headless-test/build/harness 1
//
// Assertions mirror the pre-registered criteria in ../DESIGN.md §11.

#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace
{

int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void check(bool condition, const std::string& msg)
{
    if (!condition)
        fail(msg);
}

double hashNoise(long long i)
{
    std::uint64_t x = static_cast<std::uint64_t>(i + 1) * 0x9E3779B97F4A7C15ULL;
    x ^= x >> 29;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 32;
    return (static_cast<double>(x % 2000001ULL) / 1000000.0) - 1.0;
}

struct ProcHost
{
    PluginProcessor proc;
    juce::MidiBuffer midi;
    std::map<std::string, juce::AudioProcessorParameter*> byId;

    void indexParams()
    {
        byId.clear();
        for (auto* p : proc.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[withId->paramID.toStdString()] = p;
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        auto layout = proc.getBusesLayout();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        // NOTE: this plugin has no bus 1; getChannelSet(true, 1) would
        // index a nonexistent bus, so only bus 0 is touched here.
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sampleRate, block);
        proc.prepareToPlay(sampleRate, block);
        return ok;
    }

    void setNorm(const char* id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail(std::string("unknown param id ") + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    // Renders an impulse burst + silence, capturing output.
    std::vector<std::vector<float>> renderImpulse(double seconds, int blockSize, double sampleRate,
                                                  bool doublePrecision = false)
    {
        const long long total = static_cast<long long>(seconds * sampleRate);
        const int channels = proc.getTotalNumOutputChannels();
        std::vector<std::vector<float>> captured(static_cast<size_t>(channels),
                                                 std::vector<float>(static_cast<size_t>(total), 0.0f));
        long long done = 0;
        while (done < total)
        {
            const int n = static_cast<int>(std::min<long long>(blockSize, total - done));
            if (doublePrecision)
            {
                juce::AudioBuffer<double> buf(channels, n);
                buf.clear();
                for (int i = 0; i < n; ++i)
                {
                    const float v = (done + i == 0) ? 0.5f : 0.0f;
                    for (int ch = 0; ch < channels; ++ch)
                        buf.setSample(ch, i, static_cast<double>(v));
                }
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < n; ++i)
                        captured[static_cast<size_t>(ch)][static_cast<size_t>(done + i)] =
                            static_cast<float>(buf.getSample(ch, i));
            }
            else
            {
                juce::AudioBuffer<float> buf(channels, n);
                buf.clear();
                for (int i = 0; i < n; ++i)
                {
                    const float v = (done + i == 0) ? 0.5f : 0.0f;
                    for (int ch = 0; ch < channels; ++ch)
                        buf.setSample(ch, i, v);
                }
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < channels; ++ch)
                    for (int i = 0; i < n; ++i)
                        captured[static_cast<size_t>(ch)][static_cast<size_t>(done + i)] = buf.getSample(ch, i);
            }
            done += n;
        }
        return captured;
    }

    // Renders continuous sine probe blocks; returns peak, sets finite flag.
    double runSineBlocks(int numBlocks, int blockSize, double sampleRate, bool& finite)
    {
        double peak = 0.0;
        finite = true;
        const int channels = juce::jmax(1, proc.getTotalNumOutputChannels());
        long long sampleIndex = 0;
        for (int b = 0; b < numBlocks; ++b)
        {
            juce::AudioBuffer<float> buf(channels, blockSize);
            buf.clear();
            for (int i = 0; i < blockSize; ++i)
            {
                const double t = static_cast<double>(sampleIndex + i) / sampleRate;
                for (int ch = 0; ch < channels; ++ch)
                {
                    const double f = ch == 0 ? 440.0 : 330.0;
                    buf.setSample(ch, i, static_cast<float>(0.4 * std::sin(2.0 * 3.141592653589793 * f * t)
                                                            + 0.2 * hashNoise(sampleIndex + i + ch * 100000)));
                }
            }
            proc.processBlock(buf, midi);
            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < blockSize; ++i)
                {
                    const float v = buf.getSample(ch, i);
                    if (!std::isfinite(v))
                        finite = false;
                    peak = std::max(peak, static_cast<double>(std::abs(v)));
                }
            sampleIndex += blockSize;
        }
        return peak;
    }
};

double tailRms(const std::vector<std::vector<float>>& captured, double seconds, double sampleRate)
{
    const size_t total = captured.empty() ? 0 : captured[0].size();
    const size_t start = total > static_cast<size_t>(0.5 * sampleRate)
                             ? total - static_cast<size_t>(0.5 * sampleRate)
                             : total;
    double sum = 0.0;
    long long count = 0;
    for (const auto& ch : captured)
        for (size_t i = start; i < total; ++i)
        {
            sum += static_cast<double>(ch[i]) * ch[i];
            ++count;
        }
    juce::ignoreUnused(seconds);
    return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

double bufferPeak(const std::vector<std::vector<float>>& captured, bool& finite)
{
    double peak = 0.0;
    finite = true;
    for (const auto& ch : captured)
        for (float v : ch)
        {
            if (!std::isfinite(v))
                finite = false;
            peak = std::max(peak, static_cast<double>(std::abs(v)));
        }
    return peak;
}

void testInventory()
{
    std::printf("[test] parameter inventory, ranges, defaults, skew centres, units\n");
    ProcHost h;
    h.indexParams();

    struct Expected
    {
        const char* id;
        const char* label;
        float lo;
        float hi;
        float def;
    };
    const Expected expected[] = {
        { "pre_delay", "ms", 0.0f, 200.0f, 20.0f },
        { "early_level", "dB", -60.0f, 0.0f, -12.0f },
        { "edge", "%", 0.0f, 100.0f, 50.0f },
        { "wash", "%", 0.0f, 100.0f, 50.0f },
        { "decay", "%", 0.0f, 100.0f, 55.0f },
        { "size", "%", 0.0f, 100.0f, 50.0f },
        { "damping_high", "%", 0.0f, 100.0f, 45.0f },
        { "damping_mid", "%", 0.0f, 100.0f, 30.0f },
        { "damping_low", "%", 0.0f, 100.0f, 20.0f },
        { "harmonics", "%", 0.0f, 100.0f, 0.0f },
        { "mod_depth", "%", 0.0f, 100.0f, 35.0f },
        { "mod_rate", "Hz", 0.05f, 8.0f, 0.4f },
        { "dry_level", "dB", -60.0f, 6.0f, 0.0f },
        { "wet_level", "dB", -60.0f, 6.0f, -6.0f },
    };
    check(h.byId.size() == 26, "expected 26 parameters, found " + std::to_string(h.byId.size()));
    for (const auto& e : expected)
    {
        auto it = h.byId.find(e.id);
        check(it != h.byId.end(), std::string("missing parameter ") + e.id);
        if (it == h.byId.end())
            continue;
        auto* f = dynamic_cast<juce::AudioParameterFloat*>(it->second);
        check(f != nullptr, std::string(e.id) + " is not AudioParameterFloat");
        if (f == nullptr)
            continue;
        const auto range = f->getNormalisableRange();
        check(std::abs(range.start - e.lo) < 1e-6 && std::abs(range.end - e.hi) < 1e-6,
              std::string(e.id) + " range mismatch");
        check(std::abs(f->get() - e.def) < 1e-4,
              std::string(e.id) + " default " + std::to_string(f->get()) + " != " + std::to_string(e.def));
        check(f->getLabel().toStdString() == e.label,
              std::string(e.id) + " label '" + f->getLabel().toStdString() + "' != '" + e.label + "'");
        check(f->getName(64).isNotEmpty(), std::string(e.id) + " has empty name");
    }

    // Skew centres: convertFrom0to1(0.5) must return the recorded interior centre.
    if (auto* p = dynamic_cast<juce::AudioParameterFloat*>(h.byId["pre_delay"]))
        check(std::abs(p->getNormalisableRange().convertFrom0to1(0.5f) - 40.0f) < 0.01f, "pre_delay skew centre != 40 ms");
    if (auto* p = dynamic_cast<juce::AudioParameterFloat*>(h.byId["mod_rate"]))
        check(std::abs(p->getNormalisableRange().convertFrom0to1(0.5f) - 0.6f) < 0.001f, "mod_rate skew centre != 0.6 Hz");

    const char* cardIds[] = { "card_matsu", "card_ume", "card_sakura", "card_fuji", "card_ayame",
                              "card_botan", "card_hagi", "card_susuki", "card_kiku", "card_momiji",
                              "card_yanagi", "card_kiri" };
    for (const char* id : cardIds)
    {
        auto it = h.byId.find(id);
        check(it != h.byId.end() && dynamic_cast<juce::AudioParameterBool*>(it->second) != nullptr,
              std::string("missing/non-bool card parameter ") + id);
        if (it != h.byId.end())
            check(it->second->getValue() == 0.0f, std::string(id) + " default is not off");
    }

    check(h.proc.hasEditor(), "hasEditor() must be true");
    check(h.proc.getNumPrograms() == 1, "getNumPrograms() != 1");
    check(h.proc.getProgramName(0) == "Default", "getProgramName(0) != \"Default\"");
    check(h.proc.supportsDoublePrecisionProcessing(), "double precision not supported");
}

void testDefaultsDecay()
{
    std::printf("[test] defaults through processor: bounded, decaying tail\n");
    ProcHost h;
    h.indexParams();
    check(h.configure(44100.0, 512, 2), "stereo layout rejected");
    const auto out = h.renderImpulse(6.0, 512, 44100.0);
    bool finite = false;
    const double peak = bufferPeak(out, finite);
    check(finite, "defaults: non-finite output");
    check(peak <= 2.0, "defaults: peak exceeds 2.0");
    check(peak > 1.0e-3, "defaults: no audible output");
    const double tail = tailRms(out, 6.0, 44100.0);
    check(tail < 1.0e-3, "defaults: tail RMS " + std::to_string(tail) + " not decayed");
}

void testStateRoundTrip()
{
    std::printf("[test] state round-trip render equality + corrupt state safety\n");
    auto configureAndProbe = [](PluginProcessor& proc, double sampleRate) {
        proc.setRateAndBufferSizeDetails(sampleRate, 512);
        proc.prepareToPlay(sampleRate, 512);
        juce::MidiBuffer midi;
        const int channels = proc.getTotalNumOutputChannels();
        const long long total = static_cast<long long>(sampleRate);
        std::vector<float> captured(static_cast<size_t>(total), 0.0f);
        long long done = 0;
        while (done < total)
        {
            const int n = static_cast<int>(std::min<long long>(512, total - done));
            juce::AudioBuffer<float> buf(channels, n);
            buf.clear();
            for (int i = 0; i < n; ++i)
                for (int ch = 0; ch < channels; ++ch)
                    buf.setSample(ch, i, static_cast<float>(0.4 * std::sin(2.0 * 3.141592653589793
                                                                             * (ch == 0 ? 440.0 : 554.0)
                                                                             * static_cast<double>(done + i) / sampleRate)));
            proc.processBlock(buf, midi);
            for (int i = 0; i < n; ++i)
                captured[static_cast<size_t>(done + i)] = buf.getSample(0, i);
            done += n;
        }
        return captured;
    };

    ProcHost a;
    a.indexParams();
    a.setNorm("pre_delay", 0.3f);
    a.setNorm("wash", 0.8f);
    a.setNorm("decay", 0.7f);
    a.setNorm("size", 0.25f);
    a.setNorm("damping_high", 0.9f);
    a.setNorm("harmonics", 0.4f);
    a.setNorm("mod_depth", 0.6f);
    a.setNorm("card_yanagi", 1.0f);
    a.setNorm("card_susuki", 1.0f);
    a.setNorm("wet_level", 0.75f);
    const auto renderA = configureAndProbe(a.proc, 44100.0);

    juce::MemoryBlock state;
    a.proc.getStateInformation(state);

    ProcHost b;
    b.indexParams();
    b.proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto renderB = configureAndProbe(b.proc, 44100.0);

    double diff = 0.0;
    for (size_t i = 0; i < renderA.size() && i < renderB.size(); ++i)
        diff = std::max(diff, static_cast<double>(std::abs(renderA[i] - renderB[i])));
    check(diff < 1.0e-6, "state round-trip render differs by " + std::to_string(diff));

    // Parameter values themselves must round-trip.
    for (const char* id : { "pre_delay", "wash", "damping_high", "wet_level", "card_yanagi", "card_susuki" })
        check(std::abs(a.byId[id]->getValue() - b.byId[id]->getValue()) < 1e-6,
              std::string("state round-trip value mismatch for ") + id);

    // Corrupt state must degrade safely, never crash or blast.
    ProcHost c;
    c.indexParams();
    const unsigned char garbage[] = { 0x00, 0xFF, 0x42, 0x13, 0x37, 0x00, 0x7F };
    c.proc.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
    c.configure(44100.0, 512, 2);
    bool finite = false;
    const double peak = c.runSineBlocks(20, 512, 44100.0, finite);
    check(finite && peak <= 2.0, "corrupt state: output not finite/bounded afterwards");
}

void testMonoAndDouble()
{
    std::printf("[test] mono layout; float vs double render agreement\n");
    ProcHost mono;
    mono.indexParams();
    check(mono.configure(44100.0, 512, 1), "mono layout rejected");
    bool finite = false;
    double peak = mono.runSineBlocks(30, 512, 44100.0, finite);
    check(finite && peak <= 2.0 && peak > 1.0e-3, "mono: output not finite/bounded/alive");

    ProcHost f;
    f.indexParams();
    f.configure(44100.0, 512, 2);
    const auto outF = f.renderImpulse(1.5, 512, 44100.0, false);

    ProcHost d;
    d.indexParams();
    d.configure(44100.0, 512, 2);
    const auto outD = d.renderImpulse(1.5, 512, 44100.0, true);

    double diff = 0.0;
    for (size_t ch = 0; ch < outF.size() && ch < outD.size(); ++ch)
        for (size_t i = 0; i < outF[ch].size(); ++i)
            diff = std::max(diff, static_cast<double>(std::abs(outF[ch][i] - outD[ch][i])));
    std::printf("  [info] float-vs-double max diff = %.3e\n", diff);
    check(diff < 1.0e-3, "float vs double render diff " + std::to_string(diff) + " >= 1e-3");
}

void testChurnAndZeroBlocks()
{
    std::printf("[test] rate/block churn, zero-length and oversized blocks\n");
    ProcHost h;
    h.indexParams();
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        h.configure(sr, 512, 2);
        bool finite = false;
        const double peak = h.runSineBlocks(10, 512, sr, finite);
        check(finite && peak <= 2.0, "rate " + std::to_string(static_cast<int>(sr)) + ": not finite/bounded");
    }
    h.configure(44100.0, 512, 2);
    juce::AudioBuffer<float> empty(2, 0);
    juce::AudioBuffer<double> emptyDouble(2, 0);
    h.proc.processBlock(empty, h.midi);
    h.proc.processBlock(emptyDouble, h.midi);
    bool finite = false;
    const double peak = h.runSineBlocks(5, 4096, 44100.0, finite);
    check(finite && peak <= 2.0, "oversized block: not finite/bounded");
    const double onePeak = h.runSineBlocks(200, 1, 44100.0, finite);
    check(finite && onePeak <= 2.0, "single-sample blocks: not finite/bounded");
}

void testTailLength()
{
    std::printf("[test] getTailLengthSeconds tracks Decay monotonically\n");
    ProcHost h;
    h.indexParams();
    h.configure(44100.0, 512, 2);
    h.setNorm("decay", 0.0f);
    const double tailMin = h.proc.getTailLengthSeconds();
    h.setNorm("decay", 1.0f);
    const double tailMax = h.proc.getTailLengthSeconds();
    check(tailMin >= 0.1 && tailMin <= 20.0, "tail at Decay min out of [0.1, 20]");
    check(tailMax >= 0.1 && tailMax <= 20.0, "tail at Decay max out of [0.1, 20]");
    check(tailMax > tailMin, "tail length does not increase with Decay");
}

void testFuzz(int rounds)
{
    std::printf("[test] seeded automation fuzz (%d rounds)\n", rounds);
    ProcHost h;
    h.indexParams();
    h.configure(44100.0, 256, 2);
    std::mt19937 rng(0x901u);
    std::uniform_real_distribution<float> dist(0.0f, 1.0f);
    for (int round = 0; round < rounds; ++round)
    {
        for (auto* p : h.proc.getParameters())
            p->setValueNotifyingHost(dist(rng));
        bool finite = false;
        const double peak = h.runSineBlocks(8, 256, 44100.0, finite);
        if (!finite || peak > 2.0)
        {
            fail("fuzz round " + std::to_string(round) + ": finite=" + std::to_string(finite)
                 + " peak=" + std::to_string(peak));
            return;
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("YoinReverb headless harness, fuzz rounds=%d\n", rounds);

    testInventory();
    testDefaultsDecay();
    testStateRoundTrip();
    testMonoAndDouble();
    testChurnAndZeroBlocks();
    testTailLength();
    testFuzz(rounds);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
