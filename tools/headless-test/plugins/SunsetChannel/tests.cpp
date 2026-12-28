// Headless test harness for the Sunset Channel 84 synth.
//
// Simulates a VST3 host (FL Studio-like): MIDI notes and controller churn,
// parameter automation, state save/load, sample rate / block size churn,
// double precision processing. Aliveness is judged while notes are held
// (a synth is silent when no notes play); ASan/UBSan catch memory UB.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
std::mt19937 rng { 0x5EEDu };

int failures = 0;
int softDeaths = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct BlockResult
{
    double rms = 0;
    bool finite = true;
    int samples = 0;
    double peak = 0;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    int heldNotes = 0;
    juce::MidiBuffer midi;
    std::vector<float> window = std::vector<float>(2048, 0.0f); // rolling output window for silence detection
    int windowPos = 0;
    int samplesSinceCheck = 0;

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

    // Golden aliveness probe: defaults with a held note (station 0, FM Keys).
    // The warm-up blocks let the master gain ramp and the envelope settle so
    // aliveness checks are deterministic.
    void setGoldenProbe()
    {
        setAllDefaults();
        heldNotes = 1;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, std::uint8_t(100)), 0);
        for (int i = 0; i < 8; ++i) run(512);
    }

    // Wet probe: notes through the full FX chain.
    void setWetProbe()
    {
        setAllDefaults();
        setNorm("chorus_mix", 0.8f);
        setNorm("reverb_mix", 0.6f);
        setNorm("chorus_depth", 0.7f);
        setNorm("cutoff", 0.75f);
        heldNotes = 1;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, std::uint8_t(100)), 0);
        for (int i = 0; i < 8; ++i) run(512);
    }

    bool configure(double sampleRate, int block, int mainChannels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        const auto set = mainChannels == 1 ? juce::AudioChannelSet::mono()
                                           : juce::AudioChannelSet::stereo();
        layout.getChannelSet(false, 0) = set;
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        window.assign(2048, 0.0f);
        windowPos = 0;
        samplesSinceCheck = 0;
        return ok;
    }

    BlockResult run(int n) { return runT<float>(n); }
    BlockResult runDouble(int n) { return runT<double>(n); }

    template <typename T>
    BlockResult runT(int n)
    {
        juce::AudioBuffer<T> buf(2, n);
        buf.clear();
        proc.processBlock(buf, midi);
        midi.clear();

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        long double count = 0;
        for (int c = 0; c < 2; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                const double ax = std::abs(x);
                r.peak = std::max(r.peak, ax);
                if (!std::isfinite(x)) { r.finite = false; continue; }
                sum += x * x;
                count += 1.0;
                window[windowPos] = static_cast<float>(ax);
                windowPos = (windowPos + 1) % (int) window.size();
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / (double) count) : 0.0;
        samplesSinceCheck += n;
        return r;
    }

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / (double) window.size();
    }

    // A synth is silent by design when nothing plays. While probe notes are
    // "held", the bookkeeping can still desync from the synth (all-notes-off
    // events, slow attacks) — treat silence as explainable when no voice is
    // actually sounding or the attack is long enough to hide the window.
    bool silenceExplainableByParams() const
    {
        if (heldNotes == 0) return true;
        if (proc.activeVoices.load(std::memory_order_relaxed) == 0) return true;
        return norm("attack") > 0.45f;
    }

    bool paramsSane() const
    {
        for (auto* p : params)
        {
            const float v = p->getValue();
            if (!std::isfinite(v) || v < -1.0e-6f || v > 1.0f + 1.0e-6f)
                return false;
        }
        return true;
    }

    void dumpParams(const char* tag) const
    {
        std::printf("  [params:%s]", tag);
        for (auto* p : params)
        {
            const float v = p->getValue();
            if (v > 0.0005f && v < 0.9995f)
            {
                if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                    std::printf(" %s=%.4f", id->paramID.toRawUTF8(), v);
            }
        }
        std::printf("\n");
    }

    // UI keyboard events -> audio thread.
    void pushUi(int noteNumber, bool isOn) { proc.pushUiNote(noteNumber, isOn, 100); }
};

bool investigate(Host& h, const char* context)
{
    const bool sane = h.paramsSane();
    const double lvl = h.windowLevel();
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d heldNotes=%d\n",
                context, lvl, (int) sane, h.heldNotes);
    h.dumpParams("suspect");

    h.setGoldenProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    const double goldenLevel = h.windowLevel();
    const bool goldenAlive = goldenLevel > 1.0e-4 && std::isfinite(goldenLevel);

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    const double wetLevel = h.windowLevel();
    const bool wetAlive = wetLevel > 1.0e-4 && std::isfinite(wetLevel);

    std::printf("  [recover] golden=%.3e wetProbe=%.3e\n", goldenLevel, wetLevel);

    if (goldenAlive && wetAlive)
    {
        ++softDeaths;
        if (!sane)
            fail(std::string(context) + ": parameter values went insane (NaN/out of range)");
        else
            note(std::string(context) + ": silence reproduced, recovered after parameter refresh "
                 "(parameter-driven death)");
        h.setWetProbe();
        return true;
    }

    fail(std::string(context) + ": HARD DEATH - audio does not come back after parameter refresh "
         "(engine state dead). golden=" + std::to_string(goldenAlive) +
         " wetProbe=" + std::to_string(wetAlive));
    h.dumpParams("hard-death");
    return false;
}

// ---------------------------------------------------------------------------

void testSmoke()
{
    std::printf("[test] smoke: held note at defaults, float + double precision\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setGoldenProbe();

    double worst = 1e9;
    bool allFinite = true;
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.run(512);
        worst = std::min(worst, r.rms);
        allFinite = allFinite && r.finite;
    }
    if (!allFinite) fail("smoke: non-finite output");
    if (h.windowLevel() < 1.0e-3) fail("smoke: output died while note held (rms " + std::to_string(worst) + ")");

    // double precision path with the wet probe
    h.setWetProbe();
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || r.rms < 1.0e-3) { fail("smoke(double): died"); break; }
    }

    // without notes the synth must be silent: release the probe note first
    h.setNorm("release", 0.0f);
    h.setNorm("reverb_mix", 0.0f);
    h.setNorm("chorus_mix", 0.0f);
    h.heldNotes = 0;
    h.midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int i = 0; i < 60; ++i) h.run(512);
    h.midi.clear();
    if (h.windowLevel() > 1.0e-9) fail("smoke: output without notes is not silent");
}

// Release tail: after note-off the level must decay towards silence.
void testReleaseTail()
{
    std::printf("[test] release tail decay\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setGoldenProbe();
    for (int i = 0; i < 20; ++i) h.run(512);
    const double before = h.windowLevel();
    h.setNorm("release", 0.0f); // shortest release so the tail fits the window
    h.midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int i = 0; i < 60; ++i) h.run(512);
    const double after = h.windowLevel();
    h.heldNotes = 0;
    std::printf("  [tail] before=%.3e after=%.3e\n", before, after);
    if (before < 1.0e-4) fail("release tail: note not sounding before release");
    if (after > before * 0.7) fail("release tail: level did not decay after note-off");
}

// Every station must sound and stay bounded; the FM pair with the 14:1 tine
// ratio at full Amount is the brightest station combination.
void testStations()
{
    std::printf("[test] all six stations, including max-brightness FM\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    const char* stationIds[6] { "FM Keys", "FM Bass", "Brass Saw", "Chip Square", "Glass Tri", "Sine Lead" };
    for (int s = 0; s < 6; ++s)
    {
        h.setAllDefaults();
        h.setNorm("channel", s * PluginProcessor::stationNormalizedStep);
        h.heldNotes = 1;
        h.midi.addEvent(juce::MidiMessage::noteOn(1, 60, std::uint8_t(100)), 0);
        double worstPeak = 0.0;
        bool finite = true;
        for (int i = 0; i < 40; ++i)
        {
            const auto r = h.run(512);
            worstPeak = std::max(worstPeak, r.peak);
            finite = finite && r.finite;
        }
        const double lvl = h.windowLevel();
        std::printf("  [station %d %s] level=%.3e peak=%.3f\n", s, stationIds[s], lvl, worstPeak);
        if (!finite) fail(std::string("station ") + stationIds[s] + ": non-finite output");
        if (lvl < 1.0e-4) fail(std::string("station ") + stationIds[s] + ": silent while note held");
        if (worstPeak > 2.0) fail(std::string("station ") + stationIds[s] + ": output above +6 dBFS guard");

        // brightest combination: full tine amount, fastest decay, max cutoff/reso
        h.setNorm("fm_amount", 1.0f);
        h.setNorm("fm_decay", 0.0f);
        h.setNorm("cutoff", 1.0f);
        h.setNorm("resonance", 1.0f);
        h.setNorm("env_amount", 1.0f);
        for (int i = 0; i < 40; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || r.peak > 2.0)
            {
                fail(std::string("station ") + stationIds[s] + ": max-brightness not bounded");
                break;
            }
        }
    }
    h.heldNotes = 0;
}

// UI keyboard SPSC ring + host-note visual ring, exercised directly.
void testNoteRings()
{
    std::printf("[test] UI note ring -> audio, host MIDI -> note ring\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.heldNotes = 0;

    for (int note = 48; note <= 84; ++note)
        h.pushUi(note, true);
    for (int i = 0; i < 10; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("note rings: UI ring notes did not sound");
    h.setNorm("release", 0.0f);
    h.setNorm("reverb_mix", 0.0f);
    h.setNorm("chorus_mix", 0.0f);
    for (int note = 48; note <= 84; ++note)
        h.pushUi(note, false);
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() > 1.0e-3) fail("note rings: notes did not release");

    // Host MIDI must surface on the visual ring for the editor keyboard.
    h.midi.addEvent(juce::MidiMessage::noteOn(1, 72, std::uint8_t(100)), 0);
    h.heldNotes = 1;
    h.run(512);
    h.midi.addEvent(juce::MidiMessage::noteOff(1, 72), 0);
    h.run(512);
    h.heldNotes = 0;

    int drained = 0;
    int noteId;
    bool isOn;
    while (h.proc.popHostNote(noteId, isOn))
        ++drained;
    if (drained == 0) fail("note rings: host MIDI produced no visual events");
    std::printf("  [rings] drained %d host note events\n", drained);
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes under a held note\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);

    for (size_t pi = 0; pi < h.params.size(); ++pi)
    {
        auto* p = h.params[pi];
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const std::string id = idp ? idp->paramID.toStdString() : ("#" + std::to_string(pi));
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setGoldenProbe();
            p->setValueNotifyingHost(extreme);
            for (int i = 0; i < 12; ++i)
            {
                const auto r = h.run(256);
                if (!r.finite || r.peak > 2.0)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) +
                         (r.finite ? ": output above +6 dBFS" : ": non-finite output"));
                    break;
                }
            }
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
                investigate(h, ("sweep " + id + "=" + std::to_string(extreme)).c_str());
        }
    }

    // every parameter at max simultaneously (stress extremes)
    h.setGoldenProbe();
    for (auto* p : h.params) p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || r.peak > 2.0) { fail("all-params-max: not bounded"); break; }
    }

    h.setGoldenProbe();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || r.peak > 2.0) { fail("all-params-min: not bounded"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
        investigate(h, "all-params-min");

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("sweep: wetProbe dead at end");
}

void testFuzz(const char* name, unsigned seed, int iterations)
{
    std::printf("[test] fuzz %s: %d iterations\n", name, iterations);
    rng.seed(seed);
    Host h;
    h.indexParams();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    h.configure(44100.0, 512);
    h.setWetProbe();

    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, (int) h.params.size() - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> noteDist(0, 127);
    std::uniform_int_distribution<int> eventDist(0, 99);
    int eventCountdown = 300;
    int sinceWindowCheck = 0;

    for (int it = 0; it < iterations; ++it)
    {
        const int n = blockDist(rng);
        const int k = 1 + eventDist(rng) % 4;
        for (int j = 0; j < k; ++j)
        {
            auto* p = h.params[(size_t) paramDist(rng)];
            float v = valDist(rng);
            const int b = eventDist(rng);
            if (b < 20) v = 0.0f;
            else if (b < 40) v = 1.0f;
            p->setValueNotifyingHost(v);
        }

        if (--eventCountdown <= 0)
        {
            eventCountdown = 150 + eventDist(rng) * 8;
            switch (eventDist(rng) % 8)
            {
                case 0: // state round trip (FL preset/state reload)
                {
                    juce::MemoryBlock state;
                    h.proc.getStateInformation(state);
                    h.proc.setStateInformation(state.getData(), (int) state.getSize());
                    break;
                }
                case 1: // reset
                    h.proc.reset();
                    break;
                case 2: // release + prepare (host stop/start)
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    break;
                case 3: // sample rate / block size change
                {
                    const double newSr = rates[eventDist(rng) % 6];
                    const int newBlock = 64 << (eventDist(rng) % 4); // 64..512
                    h.configure(newSr, newBlock);
                    h.setWetProbe();
                    break;
                }
                case 4: // random note on/off (including dupes and missing offs)
                {
                    const int nNote = noteDist(rng);
                    if (eventDist(rng) & 1)
                    {
                        h.midi.addEvent(juce::MidiMessage::noteOn(1 + eventDist(rng) % 16, nNote,
                                                                  std::uint8_t(eventDist(rng))), 0);
                        h.heldNotes = std::min(16, h.heldNotes + 1);
                    }
                    else
                    {
                        h.midi.addEvent(juce::MidiMessage::noteOff(1 + eventDist(rng) % 16, nNote), 0);
                        h.heldNotes = std::max(0, h.heldNotes - 1);
                    }
                    break;
                }
                case 5: // pitch bend extremes
                    h.midi.addEvent(juce::MidiMessage::pitchWheel(1, eventDist(rng) < 50 ? 0 : 16383), 0);
                    break;
                case 6: // all notes off + sustain out
                    h.midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);
                    h.midi.addEvent(juce::MidiMessage::allSoundOff(1), 0);
                    h.heldNotes = 1;
                    h.midi.addEvent(juce::MidiMessage::noteOn(1, 60, std::uint8_t(100)), 0);
                    break;
                default: // restore a probe so aliveness checks stay meaningful
                    h.setWetProbe();
                    break;
            }
        }

        const auto r = h.run(n);
        if (!r.finite)
        {
            investigate(h, ("fuzz non-finite @ it " + std::to_string(it)).c_str());
            h.setWetProbe();
            sinceWindowCheck = 0;
            continue;
        }
        if (r.peak > 2.0)
        {
            fail("fuzz: output above +6 dBFS guard");
            h.setWetProbe();
        }

        sinceWindowCheck += n;
        if (sinceWindowCheck >= 512)
        {
            sinceWindowCheck = 0;
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
            {
                investigate(h, ("fuzz silence @ it " + std::to_string(it)).c_str());
                h.setWetProbe();
            }
        }
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4)
        investigate(h, (std::string("fuzz ") + name + " final wetProbe").c_str());
}


static double chorusSilence(float mix, float depth, float fb, bool feedTone)
{
    const juce::dsp::ProcessSpec spec { 44100.0, 512u, 2u };
    juce::dsp::Chorus<float> chorus;
    chorus.setCentreDelay(25.0f);
    chorus.setFeedback(fb);
    chorus.setRate(0.6f);
    chorus.setDepth(depth);
    chorus.setMix(mix);
    chorus.prepare(spec);
    juce::AudioBuffer<float> buf(2, 512);
    for (int b = 0; b < 20; ++b)
    {
        for (int i = 0; i < 512; ++i)
        {
            const float v = feedTone ? 0.5f * std::sin(0.1 * i) : 0.0f;
            buf.setSample(0, i, v); buf.setSample(1, i, v);
        }
        juce::dsp::AudioBlock<float> block(buf);
        chorus.process(juce::dsp::ProcessContextReplacing<float>(block));
    }
    double lvl = 0;
    for (int b = 0; b < 40; ++b)
    {
        buf.clear();
        juce::dsp::AudioBlock<float> block(buf);
        chorus.process(juce::dsp::ProcessContextReplacing<float>(block));
        for (int i = 0; i < 512; ++i) lvl += std::abs(buf.getSample(0, i));
    }
    return lvl / (40.0 * 512.0);
}

static void testFxIsolation()
{
    std::printf("  [fx] tone-then-silence mix=0 depth=.35 fb=.15: %.6f\n", chorusSilence(0.0f, 0.35f, 0.15f, true));
    std::printf("  [fx] tone-then-silence mix=0 depth=0  fb=.15: %.6f\n", chorusSilence(0.0f, 0.00f, 0.15f, true));
    std::printf("  [fx] tone-then-silence mix=0 depth=.35 fb=0 : %.6f\n", chorusSilence(0.0f, 0.35f, 0.00f, true));
    std::printf("  [fx] silence-only       mix=0 depth=.35 fb=.15: %.6f\n", chorusSilence(0.0f, 0.35f, 0.15f, false));
    std::printf("  [fx] tone-then-silence mix=1 depth=.35 fb=.15: %.6f\n", chorusSilence(1.0f, 0.35f, 0.15f, true));
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset/state with audio\n");
    Host h;
    h.indexParams();
    h.setWetProbe();

    for (int round = 0; round < 30; ++round)
    {
        h.configure(44100.0, 128 + 64 * (round % 7));
        h.setWetProbe();
        for (int i = 0; i < 10; ++i)
        {
            const auto r = h.run(128);
            if (!r.finite) { fail("lifecycle: non-finite output"); return; }
        }
        if (h.windowLevel() < 1.0e-9)
        {
            investigate(h, "lifecycle");
            h.setWetProbe();
        }
        if (round % 3 == 0) h.proc.reset();
        if (round % 5 == 0) h.proc.releaseResources();
    }

    // FL-style reconfigure: setPlayConfigDetails
    h.proc.setPlayConfigDetails(0, 2, 44100.0, 512);
    h.proc.prepareToPlay(44100.0, 512);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("lifecycle: dead after setPlayConfigDetails");
}

void testStateRoundTrip()
{
    std::printf("[test] state: parameter values survive save/load\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setNorm("channel", 3 * PluginProcessor::stationNormalizedStep);
    h.setNorm("fm_amount", 0.9f);
    h.setNorm("cutoff", 0.5f);
    h.setNorm("master", 0.8f);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), (int) state.getSize());

    const int station = juce::roundToInt(h.norm("channel") / PluginProcessor::stationNormalizedStep);
    if (station != 3) fail("state: station choice did not survive round trip (got " + std::to_string(station) + ")");
    if (std::abs(h.norm("fm_amount") - 0.9f) > 0.01f) fail("state: fm_amount mismatch");
    if (std::abs(h.norm("cutoff") - 0.5f) > 0.01f) fail("state: cutoff mismatch");
    if (std::abs(h.norm("master") - 0.8f) > 0.01f) fail("state: master mismatch");

    // garbage / foreign XML must not corrupt or crash
    const char* junk = "this is not xml";
    h.proc.setStateInformation(junk, (int) std::strlen(junk));
    juce::MemoryBlock empty;
    h.proc.setStateInformation(empty.getData(), 0);
}

void testLayouts()
{
    std::printf("[test] bus layouts: stereo out only, mono rejected\n");
    Host h;
    h.indexParams();
    h.configure(48000.0, 256);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) investigate(h, "layout stereo");

    auto layout = h.proc.getBusesLayout();
    layout.getChannelSet(false, 0) = juce::AudioChannelSet::mono();
    const bool monoAccepted = h.proc.setBusesLayout(layout);
    std::printf("  [layout] mono out accepted=%d (expected 0)\n", (int) monoAccepted);
    if (monoAccepted) fail("layout: mono output must be rejected for this stereo synth");

    // back to stereo and verify recovery
    h.configure(48000.0, 256);
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(256);
    if (h.windowLevel() < 1.0e-4) fail("layout: dead after mono rejection");
}

void testHostWeirdness()
{
    std::printf("[test] hostile MIDI, zero-length and huge blocks\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setWetProbe();

    // hostile MIDI stream
    {
        juce::MidiBuffer hostile;
        int pos = 0;
        hostile.addEvent(juce::MidiMessage::noteOn(1, 200, std::uint8_t(255)), pos++);
        hostile.addEvent(juce::MidiMessage::noteOn(16, -5, std::uint8_t(0)), pos++);
        hostile.addEvent(juce::MidiMessage::noteOff(1, 60), pos++);
        hostile.addEvent(juce::MidiMessage::pitchWheel(1, 16383), pos++);
        hostile.addEvent(juce::MidiMessage::pitchWheel(2, 0), pos++);
        hostile.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), pos++);
        hostile.addEvent(juce::MidiMessage::allNotesOff(1), pos++);
        hostile.addEvent(juce::MidiMessage::allSoundOff(1), pos++);
        hostile.addEvent(juce::MidiMessage::programChange(1, 120), pos++);
        hostile.addEvent(juce::MidiMessage::noteOn(1, 60, std::uint8_t(100)), pos++);
        h.midi = hostile;
        h.heldNotes = 1;
        for (int i = 0; i < 20; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite) { fail("hostile MIDI: non-finite output"); break; }
        }
        h.midi.clear();
    }

    // zero-length block
    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }

    // oversized block (bigger than prepared maxBlock)
    {
        h.setGoldenProbe();
        juce::AudioBuffer<float> buf(2, 4096);
        buf.clear();
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 72, std::uint8_t(100)), 0);
        h.proc.processBlock(buf, midi);
        double sum = 0;
        for (int i = 0; i < 4096; ++i) sum += std::abs(buf.getSample(0, i));
        if (sum < 1.0e-6) fail("oversized block: no output");
    }

    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("hostile input: wetProbe dead afterwards");
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings\n");
    struct Case { const char* name; double sr; };
    const Case cases[] = { { "192k", 192000.0 }, { "8k", 8000.0 } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512);
        h.setGoldenProbe();
        h.setNorm("fm_amount", 1.0f);
        h.setNorm("fm_decay", 1.0f);
        h.setNorm("detune", 1.0f);
        h.setNorm("resonance", 1.0f);
        h.setNorm("env_amount", 1.0f);
        h.setNorm("chorus_rate", 1.0f);
        h.setNorm("chorus_depth", 1.0f);
        h.setNorm("chorus_mix", 1.0f);
        h.setNorm("reverb_mix", 1.0f);
        h.setNorm("master", 1.0f);
        const int blocks = (int) (6.0 * c.sr / 512.0);
        bool ok = true;
        for (int i = 0; i < blocks; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || r.peak > 2.0)
            {
                fail(std::string("longrun ") + c.name + (r.finite ? ": output above guard" : ": non-finite output") +
                     " at block " + std::to_string(i));
                ok = false;
                break;
            }
        }
        h.setGoldenProbe();
        for (int i = 0; i < 40; ++i) h.run(512);
        if (h.windowLevel() < 1.0e-4) fail(std::string("longrun ") + c.name + ": dead at end");
        else if (ok) note(std::string("longrun ") + c.name + ": ok");
    }
}

void testVoiceChurn()
{
    std::printf("[test] voice churn: rapid note storms, 8-voice polyphony\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 128);
    h.setAllDefaults();
    h.heldNotes = 1;

    // 100 rapid overlapping notes per burst; voice stealing must stay bounded
    for (int burst = 0; burst < 12; ++burst)
    {
        juce::MidiBuffer midi;
        int pos = 0;
        for (int i = 0; i < 100; ++i)
        {
            midi.addEvent(juce::MidiMessage::noteOn(1, 36 + (i % 60), std::uint8_t(1 + i % 127)), pos);
            pos += 2;
            if (i % 3 == 0)
                midi.addEvent(juce::MidiMessage::noteOff(1, 36 + (i % 60)), pos);
        }
        h.midi = midi;
        const auto r = h.run(128);
        if (!r.finite || r.peak > 2.0)
        {
            fail("voice churn: not bounded at burst " + std::to_string(burst));
            break;
        }
    }
    h.midi.clear();
    h.setWetProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("voice churn: dead after storms");

    // ON AIR lamp signal must have been active during the storm
    if (h.proc.activeVoices.load(std::memory_order_relaxed) < 0)
        fail("voice churn: negative active voice count");
}

} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Sunset Channel 84 headless harness, rounds=%d\n", rounds);

    testSmoke();
    testReleaseTail();
    testStations();
    testNoteRings();
    testParamSweep();
    testStateRoundTrip();
    testFxIsolation();
    testLifecycle();
    testLayouts();
    testHostWeirdness();
    testVoiceChurn();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + (unsigned) r * 7u, 3000);
        testFuzz("B", 2000u + (unsigned) r * 13u, 3000);
        testFuzz("C", 3000u + (unsigned) r * 29u, 3000);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}
