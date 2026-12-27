// Headless test harness for the Magitek-6 synth.
// Simulates a VST3 host: MIDI note/bend/sustain events, parameter endpoint
// sweeps, state save/load, sample-rate/block/layout churn, double precision.
// Invariants (docs/audio-safety.md): finite bounded output (peak <= 2.0
// guard), silence with no notes, decay to silence after note-off/echo tail.

#include "PluginProcessor.h"

#include <algorithm>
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

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct BlockResult
{
    double rms = 0.0;
    double peak = 0.0;
    bool finite = true;
    int samples = 0;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    juce::MidiBuffer midi;
    int outChannels = 2;

    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;

    void indexParams()
    {
        params.clear();
        byId.clear();
        for (auto* p : proc.getParameters())
        {
            params.push_back(p);
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = p;
        }
    }

    void setNorm(const char* id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown param id ") + id); return; }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    float norm(const char* id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    void setAllDefaults()
    {
        for (auto* p : params)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void noteOn(int noteNumber, float velocity = 0.9f, int atSample = 0)
    {
        midi.addEvent(juce::MidiMessage::noteOn(1, noteNumber, velocity), atSample);
    }

    void noteOff(int noteNumber, int atSample = 0)
    {
        midi.addEvent(juce::MidiMessage::noteOff(1, noteNumber), atSample);
    }

    void pitchBend(int value, int atSample = 0)
    {
        midi.addEvent(juce::MidiMessage::pitchWheel(1, value), atSample);
    }

    void controlChange(int cc, int value, int atSample = 0)
    {
        midi.addEvent(juce::MidiMessage::controllerEvent(1, cc, value), atSample);
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        outChannels = channels;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                      : juce::AudioChannelSet::stereo();
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        midi.clear();
        return ok;
    }

    BlockResult run(int n) { return runT<float>(n); }
    BlockResult runDouble(int n) { return runT<double>(n); }

    template <typename T>
    BlockResult runT(int n)
    {
        juce::AudioBuffer<T> buf(std::max(1, outChannels), n);
        buf.clear();
        proc.processBlock(buf, midi);
        midi.clear();

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        long double count = 0;
        for (int c = 0; c < buf.getNumChannels(); ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (!std::isfinite(x)) { r.finite = false; continue; }
                sum += x * x;
                count += 1.0L;
                r.peak = std::max(r.peak, std::abs(x));
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
        return r;
    }

    void runSecs(double seconds, int block = 512)
    {
        const int blocks = std::max(1, static_cast<int>(seconds * sr / static_cast<double>(block)));
        for (int i = 0; i < blocks; ++i)
            run(block);
    }

    bool checkBounded(const BlockResult& r, const char* context)
    {
        if (!r.finite) { fail(std::string(context) + ": non-finite output"); return false; }
        if (r.peak > 2.0001) { fail(std::string(context) + ": peak " + std::to_string(r.peak) + " exceeds safety guard"); return false; }
        return true;
    }
};

void chordOn(Host& h)
{
    h.noteOn(60, 0.9f, 0);
    h.noteOn(64, 0.8f, 0);
    h.noteOn(67, 0.85f, 0);
    h.noteOn(72, 0.7f, 0);
}

void chordOff(Host& h)
{
    h.noteOff(60);
    h.noteOff(64);
    h.noteOff(67);
    h.noteOff(72);
}

void testSilenceAndNote()
{
    std::printf("[test] silence without notes, live note, decay after release\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();

    for (int i = 0; i < 20; ++i)
    {
        const auto r = h.run(512);
        if (!h.checkBounded(r, "silence")) return;
        if (r.peak > 1.0e-9)
        {
            fail("silence: output peak " + std::to_string(r.peak) + " with no notes held");
            return;
        }
    }

    chordOn(h);
    double liveRms = 0.0;
    for (int i = 0; i < 40; ++i)
    {
        const auto r = h.run(512);
        if (!h.checkBounded(r, "note-live")) return;
        liveRms = std::max(liveRms, r.rms);
    }
    if (liveRms < 1.0e-3) { fail("note-live: chord produced no audible output (dead engine?)"); return; }

    chordOff(h);
    h.runSecs(3.0);
    const auto tail = h.run(512);
    if (!h.checkBounded(tail, "release-tail")) return;
    if (tail.rms > 1.0e-4)
        fail("release-tail: still audible 3 s after note-off (rms " + std::to_string(tail.rms) + ")");

    // double-precision path with a live note
    chordOn(h);
    for (int i = 0; i < 20; ++i)
    {
        const auto r = h.runDouble(512);
        if (!h.checkBounded(r, "double-live")) return;
        if (r.rms < 1.0e-4 && i > 5) { fail("double-live: died"); return; }
    }
    chordOff(h);
}

void testParamEndpoints()
{
    std::printf("[test] every parameter at min/max with a held chord\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);

    for (size_t pi = 0; pi < h.params.size(); ++pi)
    {
        auto* p = h.params[pi];
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const char* id = idp != nullptr ? idp->paramID.toRawUTF8() : "?";
        for (float v : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            p->setValueNotifyingHost(v);
            chordOn(h);
            for (int i = 0; i < 24; ++i)
            {
                const auto r = h.run(256);
                if (!h.checkBounded(r, id)) return;
            }
            chordOff(h);
            h.runSecs(0.6, 256);
            h.configure(44100.0, 256); // fresh DSP state per endpoint
        }
    }
    note("endpoint sweep completed");
}

void testMaxEverything()
{
    std::printf("[test] max-everything chord: bounded sustained RMS\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    for (auto* p : h.params)
        p->setValueNotifyingHost(1.0f);
    h.setNorm("volume", 1.0f);

    for (int oct = 0; oct < 2; ++oct)
        h.noteOn(48 + 12 * oct, 1.0f, 0);
    h.noteOn(55, 1.0f, 0);
    h.noteOn(60, 1.0f, 0);
    h.noteOn(64, 1.0f, 0);
    h.noteOn(67, 1.0f, 0);
    h.noteOn(71, 1.0f, 0);
    h.noteOn(72, 1.0f, 0);

    double worstRms = 0.0;
    for (int i = 0; i < 120; ++i)
    {
        const auto r = h.run(512);
        if (!h.checkBounded(r, "max-everything")) return;
        if (i > 60) worstRms = std::max(worstRms, r.rms);
    }
    std::printf("  [note] sustained rms at max settings = %.4f (peak guard 2.0)\n", worstRms);
    if (worstRms > 1.2)
        fail("max-everything: sustained RMS " + std::to_string(worstRms) + " is a near-full-scale plateau");
}

void testEchoLoopDecay()
{
    std::printf("[test] echo loop at max feedback decays (no autonomous tone)\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("echo_feedback", 1.0f); // 90 %
    h.setNorm("echo_level", 1.0f);
    h.setNorm("echo_time", 0.0f);     // 16 ms: repeats fast, must still decay

    h.noteOn(69, 0.9f, 0);
    h.runSecs(0.5);
    h.noteOff(69);
    h.runSecs(2.0);
    const auto tail = h.run(512);
    if (!h.checkBounded(tail, "echo-tail")) return;
    if (tail.rms > 1.0e-3)
        fail("echo-tail: loop did not decay after excitation (rms " + std::to_string(tail.rms) + ")");
}

void testMonoBendGlideSustain()
{
    std::printf("[test] mono stack, pitch bend extremes, glide, sustain pedal\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);
    h.setAllDefaults();
    h.setNorm("voice_mode", 1.0f); // Mono
    h.setNorm("glide", 0.6f);
    h.setNorm("bend_range", 1.0f); // 12 st

    h.noteOn(60);
    h.noteOn(72);
    h.pitchBend(0);
    for (int i = 0; i < 30; ++i)
        if (!h.checkBounded(h.run(256), "mono-bend-down")) return;
    h.pitchBend(16383);
    for (int i = 0; i < 30; ++i)
        if (!h.checkBounded(h.run(256), "mono-bend-up")) return;
    h.pitchBend(8192);
    h.noteOff(72); // falls back to held 60
    h.controlChange(64, 127); // sustain pedal down
    h.noteOff(60);
    h.runSecs(0.3, 256);
    h.controlChange(64, 0); // pedal up -> release
    h.runSecs(2.0, 256);
    const auto tail = h.run(256);
    if (!h.checkBounded(tail, "mono-tail")) return;
    if (tail.rms > 1.0e-4)
        fail("mono-tail: audible after pedal-up + release");
}

void testRatesAndBlocks()
{
    std::printf("[test] sample rates x block sizes incl. zero-length and oversized\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();

    for (double sr : { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (int block : { 1, 64, 512, 4096 })
        {
            h.configure(sr, block);
            h.setAllDefaults();
            chordOn(h);
            const int blocks = block == 1 ? 200 : std::max(4, 20000 / block);
            for (int i = 0; i < blocks; ++i)
            {
                const auto r = h.run(block);
                if (!h.checkBounded(r, "rates/blocks")) return;
            }
            chordOff(h);

            // zero-length block must be a silent no-op
            const auto z = h.run(0);
            if (!z.finite) { fail("zero-length block: non-finite"); return; }
        }
        // oversized block against a small prepared maxBlock
        h.configure(sr, 512);
        chordOn(h);
        const auto big = h.run(8192);
        if (!h.checkBounded(big, "oversized")) return;
        chordOff(h);
    }
    note("rates/blocks ok");
}

void testLayoutsAndLifecycle()
{
    std::printf("[test] mono/stereo layout switches and re-prepare churn\n");
    Host h;
    h.indexParams();
    h.setAllDefaults();

    h.configure(44100.0, 512, 2);
    chordOn(h);
    h.runSecs(0.2);
    h.configure(44100.0, 512, 1); // prepare resets voices; note must re-trigger
    chordOn(h);
    double live = 0.0;
    for (int i = 0; i < 20; ++i)
        live = std::max(live, h.run(512).rms);
    if (live < 1.0e-4) { fail("mono layout: no output after layout switch"); return; }
    chordOff(h);

    for (int i = 0; i < 10; ++i)
    {
        h.configure(i % 2 == 0 ? 44100.0 : 48000.0, i % 2 == 0 ? 256 : 1024, i % 2 == 0 ? 2 : 1);
        h.noteOn(57);
        if (!h.checkBounded(h.run(256), "lifecycle-churn")) return;
        h.noteOff(57);
    }
    note("lifecycle ok");
}

void testStateRoundTrip()
{
    std::printf("[test] XML state round-trip + corrupt state handling\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    std::mt19937 rng { 0xC0FFEEu };
    std::uniform_real_distribution<float> dist { 0.0f, 1.0f };
    for (auto* p : h.params)
        p->setValueNotifyingHost(dist(rng));

    juce::MemoryBlock blob;
    h.proc.getStateInformation(blob);
    std::vector<float> saved;
    for (auto* p : h.params) saved.push_back(p->getValue());

    h.setAllDefaults();
    h.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    for (size_t i = 0; i < h.params.size(); ++i)
    {
        const float now = h.params[i]->getValue();
        if (std::abs(now - saved[i]) > 1.0e-5f)
        {
            auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(h.params[i]);
            fail(std::string("state round-trip mismatch on ") +
                 (idp != nullptr ? idp->paramID.toStdString() : std::string("?")));
            return;
        }
    }

    // Corrupt / garbage state must degrade safely, never blast.
    h.proc.setStateInformation(nullptr, 0);
    const char garbage[] = "not xml at all \x01\x02\x03";
    h.proc.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
    chordOn(h);
    for (int i = 0; i < 20; ++i)
        if (!h.checkBounded(h.run(512), "corrupt-state")) return;
    chordOff(h);
}

void testFuzz(unsigned seed, int iterations)
{
    std::printf("[test] fuzz (seed %u, %d blocks)\n", seed, iterations);
    std::mt19937 rng { seed };
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);
    h.setAllDefaults();

    std::uniform_real_distribution<float> dist { 0.0f, 1.0f };
    std::uniform_int_distribution<int> noteDist { 36, 96 };
    std::vector<int> held;

    for (int i = 0; i < iterations; ++i)
    {
        if (rng() % 5 == 0)
            for (auto* p : h.params)
                if (rng() % 3 == 0) p->setValueNotifyingHost(dist(rng));

        if (rng() % 4 == 0)
        {
            const int n = noteDist(rng);
            h.noteOn(n, 0.3f + 0.7f * dist(rng));
            held.push_back(n);
        }
        if (rng() % 3 == 0 && !held.empty())
        {
            const size_t idx = rng() % held.size();
            h.noteOff(held[idx]);
            held.erase(held.begin() + static_cast<long>(idx));
        }
        if (rng() % 16 == 0)
            h.pitchBend(static_cast<int>(rng() % 16384));

        const auto r = h.run(256);
        if (!h.checkBounded(r, "fuzz")) return;
    }
    note("fuzz ok");
}
} // namespace

int main(int argc, char** argv)
{
    juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Magitek-6 headless harness, rounds=%d\n", rounds);

    testSilenceAndNote();
    testParamEndpoints();
    testMaxEverything();
    testEchoLoopDecay();
    testMonoBendGlideSustain();
    testRatesAndBlocks();
    testLayoutsAndLifecycle();
    testStateRoundTrip();
    for (int r = 0; r < rounds; ++r)
        testFuzz(7000u + static_cast<unsigned>(r) * 131u, 1500);

    std::printf("\nRESULT: failures=%d\n", failures);
    return failures == 0 ? 0 : 1;
}
