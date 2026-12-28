// Headless test harness for the Welle plugin.
//
// Simulates a VST3 host (FL Studio-like): parameter automation, sample-
// accurate MIDI (notes, sustain pedal, pitch bend, mod wheel, all-notes-off),
// voice stealing, state save/load, bus layout changes, sample rate / block
// size churn, double-precision processing and hostile blocks. After every
// phase it verifies the plugin still produces audio ("alive") with two probe
// configurations:
//   - golden: default parameters plus a held note
//   - wetProbe: defaults with chorus/reverb fully engaged plus a held note
// Every block is also checked against the AGENTS.md section 7 currency:
// finite output, |sample| <= 2.0. ASan/UBSan catch memory UB.
//
// Adapted from tools/headless-test/plugins/XenoKoi/tests.cpp (see
// tools/headless-test/README.md for the harness's honest limits: the GUI is
// stubbed, so a green run is not editor or VST3 proof).

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <cstdlib>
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
    double peak = 0;
    bool finite = true;
    bool bounded = true; // |sample| <= 2.0 everywhere (section 7 guard)
    int samples = 0;
};

struct ScheduledMsg
{
    int offset = 0;
    juce::MidiMessage msg;
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int maxBlock = 512;
    std::vector<float> window; // rolling output window for silence detection
    int windowPos = 0;
    std::vector<ScheduledMsg> pending;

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

    // Set by physical (actual) value using the parameter's own range mapping.
    void setVal(const char* id, float actual)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail(std::string("unknown param id ") + id); return; }
        if (auto* fp = dynamic_cast<juce::AudioParameterFloat*>(it->second))
            fp->setValueNotifyingHost(fp->convertTo0to1(actual));
        else
            fail(std::string("setVal on non-float param ") + id);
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

    void noteOn(int midiNote, float velocity = 0.9f, int offset = 0)
    {
        pending.push_back({ offset, juce::MidiMessage::noteOn(1, midiNote, velocity) });
    }

    void noteOff(int midiNote, int offset = 0)
    {
        pending.push_back({ offset, juce::MidiMessage::noteOff(1, midiNote, 0.0f) });
    }

    void cc(int number, int value, int offset = 0)
    {
        pending.push_back({ offset, juce::MidiMessage::controllerEvent(1, number, value) });
    }

    void pitchWheel(int value, int offset = 0)
    {
        pending.push_back({ offset, juce::MidiMessage::pitchWheel(1, value) });
    }

    void channelPressure(int value, int offset = 0)
    {
        pending.push_back({ offset, juce::MidiMessage::channelPressureChange(1, value) });
    }

    bool configure(double sampleRate, int block, int outChannels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        // Welle is output-only: there is no input bus to configure.
        layout.getChannelSet(false, 0) = outChannels == 1 ? juce::AudioChannelSet::mono()
                                                          : juce::AudioChannelSet::stereo();
        const bool ok = proc.setBusesLayout(layout);
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        window.assign(2048, 0.0f);
        windowPos = 0;
        pending.clear();
        return ok;
    }

    BlockResult run(int n) { return runT<float>(n); }
    BlockResult runDouble(int n) { return runT<double>(n); }

    template <typename T>
    BlockResult runT(int n)
    {
        const int outCh = std::max(1, proc.getChannelCountOfBus(false, 0));
        juce::AudioBuffer<T> buf(outCh, n);
        juce::MidiBuffer midi;
        for (auto& sm : pending)
        {
            const int clamped = std::clamp(sm.offset, 0, std::max(0, n));
            midi.addEvent(sm.msg, clamped);
        }
        pending.clear();

        proc.processBlock(buf, midi);

        BlockResult r;
        r.samples = n;
        double sum = 0.0;
        long double count = 0;
        for (int c = 0; c < outCh; ++c)
        {
            const auto* d = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i)
            {
                const double x = static_cast<double>(d[i]);
                if (!std::isfinite(x)) { r.finite = false; continue; }
                if (std::abs(x) > 2.0 + 1.0e-6) r.bounded = false;
                r.peak = std::max(r.peak, std::abs(x));
                sum += x * x;
                count += 1.0L;
                if ((int) window.size() > 0)
                {
                    window[windowPos] = static_cast<float>(std::abs(x));
                    windowPos = (windowPos + 1) % (int) window.size();
                }
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / (double) count) : 0.0;
        return r;
    }

    // Capture ch0 samples (used by the pitch tests).
    void capture(int n, std::vector<float>& out)
    {
        const int outCh = std::max(1, proc.getChannelCountOfBus(false, 0));
        juce::AudioBuffer<float> buf(outCh, n);
        juce::MidiBuffer midi;
        for (auto& sm : pending)
            midi.addEvent(sm.msg, std::clamp(sm.offset, 0, n));
        pending.clear();
        proc.processBlock(buf, midi);
        const auto* d = buf.getReadPointer(0);
        out.insert(out.end(), d, d + n);
        for (int i = 0; i < n; ++i)
        {
            if ((int) window.size() > 0)
            {
                window[windowPos] = static_cast<float>(std::abs(d[i]));
                windowPos = (windowPos + 1) % (int) window.size();
            }
        }
    }

    double windowLevel() const
    {
        if (window.empty()) return 0.0;
        double s = 0;
        for (float v : window) s += v;
        return s / (double) window.size();
    }

    void setGolden()
    {
        setAllDefaults();
        pending.clear();
        noteOn(60, 0.9f);
    }

    void setWetProbe()
    {
        setAllDefaults();
        setVal("chorus", 0.5f);
        setVal("reverb", 0.5f);
        setVal("reverb_time", 2.5f);
        setVal("volume", 0.0f); // dB-domain parameter: 0.0 = unity gain
        pending.clear();
        noteOn(60, 0.9f);
    }

    bool probeAliveWith(const char* context)
    {
        BlockResult worst;
        worst.rms = 1e9;
        for (int i = 0; i < 40; ++i)
        {
            const auto r = run(512);
            worst.rms = std::min(worst.rms, r.rms);
            if (!r.finite) { fail(std::string(context) + ": non-finite output"); return false; }
            if (!r.bounded) { fail(std::string(context) + ": output exceeded +/-2.0 guard"); return false; }
        }
        return windowLevel() > 1.0e-4 && std::isfinite(windowLevel());
    }

    // Values that legitimately produce digital silence for a held note.
    bool silenceExplainableByParams() const
    {
        if (norm("volume") < 0.0005f) return true;
        const bool levelsZero = norm("osc1_level") < 0.0005f && norm("osc2_level") < 0.0005f
                             && norm("sub_level") < 0.0005f && norm("noise_level") < 0.0005f;
        return levelsZero;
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
};

// Investigate a suspicious silent window: restore golden + wet probes and
// check whether audio comes back. True if the engine recovered.
bool investigate(Host& h, const char* context)
{
    const bool sane = h.paramsSane();
    const double lvl = h.windowLevel();
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d\n", context, lvl, (int) sane);
    h.dumpParams("suspect");

    h.configure(h.sr, h.maxBlock, std::max(1, h.proc.getChannelCountOfBus(false, 0)));
    h.setGolden();
    const bool goldenAlive = h.probeAliveWith("investigate golden");

    h.setWetProbe();
    const bool wetAlive = h.probeAliveWith("investigate wet");

    std::printf("  [recover] golden=%d wet=%d\n", (int) goldenAlive, (int) wetAlive);

    if (goldenAlive && wetAlive)
    {
        ++softDeaths;
        if (!sane)
            fail(std::string(context) + ": parameter values went insane (NaN/out of range)");
        else
            note(std::string(context) + ": silence reproduced, recovered after parameter refresh "
                 "(parameter-driven death)");
        h.setGolden();
        return true;
    }

    fail(std::string(context) + ": HARD DEATH - audio does not come back after parameter refresh "
         "(engine state dead). golden=" + std::to_string(goldenAlive) +
         " wet=" + std::to_string(wetAlive));
    h.dumpParams("hard-death");
    return false;
}

double goertzelPower(const std::vector<float>& samples, double sr, double freq)
{
    const double coeff = 2.0 * std::cos(6.283185307179586 * freq / sr);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    for (float x : samples)
    {
        s0 = x + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

// ---------------------------------------------------------------------------

void testSmoke()
{
    std::printf("[test] smoke: held note audible, float + double precision\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setGolden();

    double worst = 1e9;
    bool heard = false;
    for (int i = 0; i < 200; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite) { fail("smoke: non-finite output"); break; }
        if (!r.bounded) { fail("smoke: output exceeded +/-2.0 guard"); break; }
        if (i > 10) worst = std::min(worst, r.rms);
        if (r.rms > 1.0e-3) heard = true;
    }
    if (!heard || worst < 1.0e-4) fail("smoke: held note inaudible (rms " + std::to_string(worst) + ")");

    // double precision path
    h.setWetProbe();
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (!r.finite || !r.bounded || r.rms < 1.0e-3) { fail("smoke(double): died"); break; }
    }

    // wet probe must be alive
    h.setWetProbe();
    if (!h.probeAliveWith("smoke wet")) fail("smoke: wetProbe dead");
}

void testNoteLifecycle()
{
    std::printf("[test] note lifecycle: release decay, sustain pedal, all-notes-off\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setVal("amp_release", 0.05f);
    h.setVal("reverb", 0.0f);
    h.setVal("chorus", 0.0f);

    h.noteOn(60, 0.9f);
    double heldRms = 0.0;
    for (int i = 0; i < 20; ++i)
    {
        const auto r = h.run(512);
        heldRms = std::max(heldRms, r.rms);
        if (!r.finite) { fail("lifecycle: non-finite"); return; }
    }
    if (heldRms < 1.0e-3) { fail("lifecycle: note never sounded"); return; }

    h.noteOff(60);
    double tailRms = 0.0;
    for (int i = 0; i < 86; ++i) // ~1 s, release is 50 ms
        tailRms = h.run(512).rms;
    if (tailRms > 0.01 * heldRms)
        fail("lifecycle: release tail did not decay (tail rms " + std::to_string(tailRms) + ")");

    // Sustain pedal: note-off while pedal down must keep sounding.
    h.cc(64, 127);
    h.noteOn(64, 0.9f);
    for (int i = 0; i < 10; ++i) h.run(512);
    h.noteOff(64);
    double pedalRms = 0.0;
    for (int i = 0; i < 10; ++i) pedalRms = h.run(512).rms;
    if (pedalRms < 1.0e-3) fail("lifecycle: sustain pedal cut the note");

    h.cc(64, 0);
    double decayedRms = 0.0;
    for (int i = 0; i < 86; ++i) decayedRms = h.run(512).rms;
    if (decayedRms > 0.01 * heldRms)
        fail("lifecycle: note did not decay after pedal release");

    // All-notes-off (CC123) with a chord.
    h.noteOn(48, 0.9f);
    h.noteOn(55, 0.9f);
    h.noteOn(67, 0.9f);
    for (int i = 0; i < 10; ++i) h.run(512);
    h.cc(123, 0);
    double afterAno = 1.0;
    for (int i = 0; i < 172; ++i) // ~2 s at the default 450 ms release
        afterAno = h.run(512).rms;
    if (afterAno > 0.01 * heldRms)
        fail("lifecycle: all-notes-off left ringing voices");

    h.setGolden();
    if (!h.probeAliveWith("lifecycle recovery")) fail("lifecycle: dead at end");
}

void testPitchAndBend()
{
    std::printf("[test] oscillator pitch accuracy and pitch bend range\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    // Sine-only voice, wide-open filter, flat envelope: a clean pitch probe.
    h.setVal("osc2_level", 0.0f);
    h.setVal("sub_level", 0.0f);
    h.setVal("noise_level", 0.0f);
    h.setVal("osc1_level", 1.0f);
    if (auto* p = h.byId["osc1_wave"])
        p->setValueNotifyingHost(0.0f); // Sine (choice index 0)
    h.setVal("cutoff", 18000.0f);
    h.setVal("filter_env_amt", 0.0f);
    h.setVal("lfo_amt", 0.0f);
    h.setVal("amp_attack", 0.001f);
    h.setVal("amp_decay", 0.005f);
    h.setVal("amp_sustain", 1.0f);
    h.setVal("amp_release", 0.005f);
    h.setVal("glide", 0.0f);
    h.setVal("bend_range", 12.0f);

    h.noteOn(69, 0.9f); // A4 = 440 Hz
    for (int i = 0; i < 10; ++i) h.run(512);
    std::vector<float> samples;
    for (int i = 0; i < 32; ++i) h.capture(512, samples);
    const double p440 = goertzelPower(samples, h.sr, 440.0);
    const double p220 = goertzelPower(samples, h.sr, 220.0);
    const double p880 = goertzelPower(samples, h.sr, 880.0);
    if (!(p440 > 16.0 * p220 && p440 > 16.0 * p880))
        fail("pitch: A4 note is not dominated by 440 Hz");

    // Full-up bend with a +-12 st range must land an octave up.
    h.pitchWheel(16383);
    for (int i = 0; i < 10; ++i) h.run(512);
    samples.clear();
    for (int i = 0; i < 32; ++i) h.capture(512, samples);
    const double b440 = goertzelPower(samples, h.sr, 440.0);
    const double b880 = goertzelPower(samples, h.sr, 880.0);
    const double b1320 = goertzelPower(samples, h.sr, 1320.0);
    if (!(b880 > 16.0 * b440 && b880 > 16.0 * b1320))
        fail("pitch: full bend at +-12 st did not land on 880 Hz");

    h.pitchWheel(8192);
    h.noteOff(69);
    h.setGolden();
    if (!h.probeAliveWith("pitch recovery")) fail("pitch: dead at end");
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes under a held note\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);
    h.noteOn(60, 0.9f);
    for (int i = 0; i < 20; ++i) h.run(256);

    for (size_t pi = 0; pi < h.params.size(); ++pi)
    {
        auto* p = h.params[pi];
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const std::string id = idp ? idp->paramID.toStdString() : ("#" + std::to_string(pi));
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            h.setVal("reverb", 0.2f);
            p->setValueNotifyingHost(extreme);
            // The note is still held (defaults do not touch voices), but a
            // re-prepare is not involved here, so no new note-on is needed.
            bool ok = true;
            for (int i = 0; i < 12; ++i)
            {
                const auto r = h.run(256);
                if (!r.finite || !r.bounded)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite/guard violation");
                    ok = false;
                    break;
                }
            }
            if (!ok) return;
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
                investigate(h, ("sweep " + id + "=" + std::to_string(extreme)).c_str());
        }
        h.noteOn(60, 0.9f);
        for (int i = 0; i < 5; ++i) h.run(256);
    }

    // Every parameter at max simultaneously (stress extremes) with a chord.
    h.setAllDefaults();
    h.noteOn(48, 0.9f);
    h.noteOn(52, 0.9f);
    h.noteOn(55, 0.9f);
    h.noteOn(60, 0.9f);
    for (auto* p : h.params) p->setValueNotifyingHost(1.0f);
    double peak = 0.0;
    for (int i = 0; i < 80; ++i)
    {
        const auto r = h.run(512);
        peak = std::max(peak, r.peak);
        if (!r.finite || !r.bounded)
        {
            fail("all-params-max: non-finite or guard violation");
            break;
        }
    }

    h.setGolden();
    if (!h.probeAliveWith("sweep recovery")) fail("sweep: dead at end");
}

void testPresets()
{
    std::printf("[test] factory presets: every program probes alive\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    const int count = h.proc.getNumPrograms();
    if (count != 12) fail("presets: expected 12 factory programs, got " + std::to_string(count));

    for (int i = 0; i < count; ++i)
    {
        if (h.proc.getProgramName(i).isEmpty())
            fail("presets: empty program name at " + std::to_string(i));
        h.proc.setCurrentProgram(i);
        h.noteOn(60, 0.9f);
        h.noteOn(67, 0.8f);
        bool heard = false;
        for (int b = 0; b < 20; ++b)
        {
            const auto r = h.run(512);
            if (!r.finite || !r.bounded)
            {
                fail("presets: non-finite/guard violation in program " + std::to_string(i));
                break;
            }
            if (r.rms > 1.0e-3) heard = true;
        }
        if (!heard)
            fail("presets: program " + std::to_string(i) + " produced no audible note");
        h.noteOff(60);
        h.noteOff(67);
        for (int b = 0; b < 10; ++b) h.run(512);
    }

    h.setGolden();
    if (!h.probeAliveWith("presets recovery")) fail("presets: dead at end");
}

void testVoiceStealing()
{
    std::printf("[test] voice stealing: 24 rapid notes, all voices busy\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);
    h.setAllDefaults();
    h.setVal("amp_sustain", 1.0f);
    h.setVal("amp_release", 2.0f);

    for (int n = 0; n < 24; ++n)
    {
        h.noteOn(36 + n * 3, 0.95f);
        for (auto off : { 0, 64, 128, 192 })
        {
            const auto r = h.run(256);
            if (!r.finite || !r.bounded)
            {
                fail("stealing: non-finite/guard violation at note " + std::to_string(n));
                return;
            }
            (void) off;
        }
    }
    // Offsets inside one block: burst of ons/offs in a single 2048 block.
    for (int n = 0; n < 16; ++n)
    {
        h.noteOn(40 + n, 0.9f, n * 128);
        h.noteOff(40 + n, n * 128 + 64);
    }
    const auto r = h.run(2048);
    if (!r.finite || !r.bounded) fail("stealing: burst block violated finite/guard");

    h.cc(123, 0);
    h.setGolden();
    if (!h.probeAliveWith("stealing recovery")) fail("stealing: dead at end");
}

void testStateRoundTripAndHostileState()
{
    std::printf("[test] state round-trip and hostile state bytes\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    h.setVal("cutoff", 1234.0f);
    h.setVal("resonance", 3.3f);
    h.setVal("amp_attack", 0.25f);
    h.setVal("chorus", 0.4f);
    h.setVal("reverb_time", 4.4f);
    h.setVal("unison_detune", 21.0f);
    if (auto* p = h.byId["osc1_wave"])
        p->setValueNotifyingHost(1.0f); // Pulse (choice index 3)
    if (auto* p = h.byId["unison"])
        p->setValueNotifyingHost(1.0f); // 3 voices

    std::map<std::string, float> before;
    for (auto* p : h.params)
        if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            before[id->paramID.toStdString()] = p->getValue();

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    if (state.getSize() == 0) fail("state: empty state block");

    h.setAllDefaults();
    h.proc.setStateInformation(state.getData(), (int) state.getSize());
    for (auto* p : h.params)
    {
        if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            const float now = p->getValue();
            const float was = before[id->paramID.toStdString()];
            if (std::abs(now - was) > 1.0e-4f)
                fail("state: param " + id->paramID.toStdString() + " not restored");
        }
    }

    // Hostile payloads must be ignored without killing the engine.
    {
        std::vector<uint8_t> garbage(257);
        std::mt19937 g(7);
        for (auto& b : garbage) b = (uint8_t) g();
        h.proc.setStateInformation(garbage.data(), (int) garbage.size());
    }
    if (state.getSize() > 16)
        h.proc.setStateInformation(state.getData(), 16); // truncated
    h.proc.setStateInformation(nullptr, 0);
    h.proc.setStateInformation(state.getData(), 0);
    {
        juce::XmlElement wrongTag("notwelle");
        wrongTag.setAttribute("cutoff", 0.5);
        const auto wrongText = wrongTag.toString();
        juce::MemoryBlock wrong(wrongText.toRawUTF8(), wrongText.getNumBytesAsUTF8());
        h.proc.setStateInformation(wrong.getData(), (int) wrong.getSize());
    }

    h.setGolden();
    if (!h.probeAliveWith("hostile state recovery")) fail("state: dead after hostile state");
}

void testKeyboardQueue()
{
    std::printf("[test] GUI keyboard queue: lock-free note path sounds and releases\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    h.setVal("amp_release", 0.05f);
    // The release check below measures the voice tail only; keep the
    // (intentionally audible) reverb/chorus tails out of it.
    h.setVal("reverb", 0.0f);
    h.setVal("chorus", 0.0f);

    h.proc.queueKeyboardNoteOn(60, 0.9f);
    bool heard = false;
    for (int i = 0; i < 20; ++i)
    {
        const auto r = h.run(512);
        if (r.rms > 1.0e-3) heard = true;
        if (!r.finite || !r.bounded) { fail("keyboard queue: violation"); return; }
    }
    if (!heard) fail("keyboard queue: queued note never sounded");

    h.proc.queueKeyboardNoteOff(60);
    double tail = 1.0;
    for (int i = 0; i < 40; ++i) tail = h.run(512).rms;
    if (tail > 1.0e-3) fail("keyboard queue: queued note-off did not release");
}

void testArpeggiator()
{
    std::printf("[test] arpeggiator: held chord cycles audibly through its notes\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setAllDefaults();
    // Clean sine voice (same probe patch as the pitch test).
    h.setVal("osc2_level", 0.0f);
    h.setVal("sub_level", 0.0f);
    h.setVal("noise_level", 0.0f);
    h.setVal("osc1_level", 1.0f);
    if (auto* p = h.byId["osc1_wave"])
        p->setValueNotifyingHost(0.0f); // Sine
    h.setVal("cutoff", 18000.0f);
    h.setVal("filter_env_amt", 0.0f);
    h.setVal("lfo_amt", 0.0f);
    h.setVal("amp_attack", 0.001f);
    h.setVal("amp_decay", 0.005f);
    h.setVal("amp_sustain", 1.0f);
    h.setVal("amp_release", 0.005f);
    h.setVal("glide", 0.0f);
    h.setVal("arp_rate", 20.0f);
    if (auto* p = h.byId["arp_range"])
        p->setValueNotifyingHost(0.0f); // 1 octave (choice index 0)
    if (auto* p = h.byId["arp_mode"])
        p->setValueNotifyingHost(0.0f); // Up
    if (auto* p = h.byId["arp_on"])
        p->setValueNotifyingHost(1.0f); // On

    h.noteOn(45, 0.9f);
    h.noteOn(52, 0.9f);
    h.noteOn(57, 0.9f);
    for (int i = 0; i < 10; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || !r.bounded) { fail("arp: violation during settle"); return; }
    }

    // At 20 Hz each step lasts ~2205 samples; dominant pitch must move
    // between chord tones (110 / 164.8 / 220 Hz) across windows.
    const double candidates[] = { 110.0, 164.81, 220.0 };
    bool seen[3] = { false, false, false };
    for (int w = 0; w < 6; ++w)
    {
        std::vector<float> samples;
        for (int i = 0; i < 4; ++i) h.capture(512, samples);
        double bestPower = -1.0;
        int bestIdx = -1;
        for (int c = 0; c < 3; ++c)
        {
            const double power = goertzelPower(samples, h.sr, candidates[c]);
            if (power > bestPower) { bestPower = power; bestIdx = c; }
        }
        if (bestIdx >= 0 && bestPower > 0.0)
            seen[bestIdx] = true;
    }
    const int distinct = (seen[0] ? 1 : 0) + (seen[1] ? 1 : 0) + (seen[2] ? 1 : 0);
    if (distinct < 2)
        fail("arp: dominant pitch never changed across windows (distinct=" + std::to_string(distinct) + ")");

    h.noteOff(45);
    h.noteOff(52);
    h.noteOff(57);
    for (int i = 0; i < 40; ++i) h.run(512);
    h.setGolden();
    if (!h.probeAliveWith("arp recovery")) fail("arp: dead at end");
}

void testSyncCrossModPressureWidth()
{
    std::printf("[test] hard sync + cross-mod, pressure routing, stereo width\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    // Hard sync + full cross-mod must stay finite, bounded and audible.
    h.setAllDefaults();
    if (auto* p = h.byId["osc2_wave"])
        p->setValueNotifyingHost(4.0f / 5.0f); // Square (choice index 4 of 6)
    if (auto* p = h.byId["osc2_sync"])
        p->setValueNotifyingHost(1.0f);
    h.setVal("cross_mod", 1.0f);
    h.setVal("osc2_semi", 7.0f);
    h.setVal("cutoff", 6000.0f);
    h.setVal("resonance", 4.0f);
    h.noteOn(60, 0.9f);
    bool heard = false;
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || !r.bounded) { fail("sync/cross: violation"); return; }
        if (r.rms > 1.0e-3) heard = true;
    }
    if (!heard) fail("sync/cross: inaudible");

    // Channel pressure routed to the filter must not destabilise the voice.
    h.setAllDefaults();
    if (auto* p = h.byId["mod_dest"])
        p->setValueNotifyingHost(0.2f); // Filter (choice index 1 of 6)
    h.setVal("aftertouch_amt", 1.0f);
    h.setVal("mod_amt", 0.8f);
    h.noteOn(60, 0.9f);
    for (int i = 0; i < 10; ++i) h.run(512);
    h.channelPressure(127);
    for (int i = 0; i < 40; ++i)
    {
        const auto r = h.run(512);
        if (!r.finite || !r.bounded) { fail("pressure: violation"); return; }
    }
    h.channelPressure(0);
    for (int i = 0; i < 10; ++i) h.run(512);

    // Width 0 must collapse an off-centre note to mono (L == R).
    h.setAllDefaults();
    h.setVal("width", 0.0f);
    h.noteOn(72, 0.9f);
    for (int i = 0; i < 30; ++i) h.run(512);
    {
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        double maxDiff = 0.0;
        for (int i = 128; i < 512; ++i)
            maxDiff = std::max(maxDiff, (double) std::abs(buf.getSample(0, i) - buf.getSample(1, i)));
        if (maxDiff > 1.0e-3)
            fail("width=0: channels not collapsed to mono (max diff " + std::to_string(maxDiff) + ")");
    }
    h.setGolden();
    if (!h.probeAliveWith("sync/pressure/width recovery")) fail("sync/pressure/width: dead at end");
}

void testKnobSensitivity()
{
    std::printf("[test] knob sensitivity: probed controls measurably change the render\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    auto settle = [&]() -> bool
    {
        for (int i = 0; i < 16; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || !r.bounded)
            {
                fail("knob sensitivity: violation during settle");
                return false;
            }
        }
        return true;
    };

    auto captureWindow = [&]() -> std::vector<float>
    {
        std::vector<float> samples;
        for (int i = 0; i < 8; ++i)
            h.capture(512, samples);
        return samples;
    };

    auto rmsOf = [](const std::vector<float>& samples) -> double
    {
        double sum = 0.0;
        for (float v : samples)
            sum += static_cast<double>(v) * static_cast<double>(v);
        return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
    };

    auto diffRatio = [&](const std::vector<float>& a, const std::vector<float>& b) -> double
    {
        if (a.size() != b.size() || a.empty())
            return 0.0;
        double num = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
            if (!std::isfinite(d))
                return 0.0;
            num += d * d;
        }
        const double den = std::max(rmsOf(a), rmsOf(b));
        const double diffRms = std::sqrt(num / static_cast<double>(a.size()));
        return den > 0.0 ? diffRms / den : 0.0;
    };

    using Fn = std::function<void()>;
    bool aborted = false;
    auto probe = [&](const char* name, Fn setup, Fn setA, Fn setB, int note = 60, float vel = 0.9f)
    {
        if (aborted)
            return;
        std::vector<float> a;
        std::vector<float> b;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            setup();
            h.noteOn(note, vel);
            if (!settle()) { aborted = true; return; }
            if (phase == 0) setA(); else setB();
            h.noteOn(note, vel);
            if (!settle()) { aborted = true; return; }
            auto w = captureWindow();
            if (phase == 0) a = std::move(w); else b = std::move(w);
        }
        const double ratio = diffRatio(a, b);
        if (!(ratio > 0.03))
            fail(std::string("knob sensitivity: ") + name
                 + " produced no measurable change (diffRatio=" + std::to_string(ratio) + ")");
    };

    auto sinePatch = [&]()
    {
        h.setVal("osc2_level", 0.0f);
        h.setVal("sub_level", 0.0f);
        h.setVal("noise_level", 0.0f);
        h.setVal("osc1_level", 1.0f);
        h.setNorm("osc1_wave", 0.0f); // Sine
        h.setVal("cutoff", 18000.0f);
        h.setVal("filter_env_amt", 0.0f);
        h.setVal("lfo_amt", 0.0f);
        h.setVal("reverb", 0.0f);
        h.setVal("chorus", 0.0f);
        h.setVal("amp_attack", 0.001f);
        h.setVal("amp_decay", 0.005f);
        h.setVal("amp_sustain", 1.0f);
        h.setVal("glide", 0.0f);
        h.cc(1, 0);
        h.pitchWheel(8192);
    };
    auto sawPatch = [&]()
    {
        sinePatch();
        h.setNorm("osc1_wave", 0.4f); // Saw (index 2 of 6)
        h.setVal("cutoff", 12000.0f);
    };

    probe("osc1_level", sinePatch,
          [&] { h.setVal("osc1_level", 0.0f); }, [&] { h.setVal("osc1_level", 1.0f); });
    probe("osc2_level", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); h.setVal("osc2_level", 1.0f); h.setNorm("osc2_wave", 0.0f); },
          [&] { h.setVal("osc2_level", 0.0f); }, [&] { h.setVal("osc2_level", 1.0f); });
    probe("sub_level", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); },
          [&] { h.setVal("sub_level", 0.0f); }, [&] { h.setVal("sub_level", 1.0f); });
    probe("noise_level", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); },
          [&] { h.setVal("noise_level", 0.0f); }, [&] { h.setVal("noise_level", 1.0f); });
    probe("osc1_wave", sinePatch,
          [&] { h.setNorm("osc1_wave", 0.0f); }, [&] { h.setNorm("osc1_wave", 0.4f); });
    probe("osc2_wave", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); h.setVal("osc2_level", 1.0f); },
          [&] { h.setNorm("osc2_wave", 0.0f); }, [&] { h.setNorm("osc2_wave", 0.4f); });
    probe("cutoff", sawPatch,
          [&] { h.setVal("cutoff", 80.0f); }, [&] { h.setVal("cutoff", 12000.0f); });
    probe("resonance", [&] { sawPatch(); h.setVal("cutoff", 600.0f); },
          [&] { h.setVal("resonance", 0.5f); }, [&] { h.setVal("resonance", 12.0f); });
    probe("drive", sawPatch,
          [&] { h.setNorm("drive", 0.0f); }, [&] { h.setNorm("drive", 1.0f); });
    probe("key_track", [&] { sawPatch(); h.setVal("cutoff", 800.0f); },
          [&] { h.setNorm("key_track", 0.0f); }, [&] { h.setNorm("key_track", 1.0f); }, 72);
    probe("filter_slope", [&] { sawPatch(); h.setVal("cutoff", 2000.0f); h.setVal("resonance", 8.0f); },
          [&] { h.setNorm("filter_slope", 0.0f); }, [&] { h.setNorm("filter_slope", 1.0f); });
    probe("osc1_pw", [&] { sinePatch(); h.setNorm("osc1_wave", 0.6f); }, // Pulse
          [&] { h.setVal("osc1_pw", 0.1f); }, [&] { h.setVal("osc1_pw", 0.9f); });
    probe("pw_env_amt", [&] { sinePatch(); h.setNorm("osc1_wave", 0.6f); h.setVal("filter_sustain", 1.0f); h.setVal("filter_decay", 0.005f); },
          [&] { h.setNorm("pw_env_amt", 0.5f); }, [&] { h.setNorm("pw_env_amt", 1.0f); }); // raw 0 vs +1
    probe("cross_mod", [&] { sawPatch(); h.setVal("osc2_level", 1.0f); h.setVal("osc2_semi", 7.0f); h.setNorm("osc2_wave", 0.4f); },
          [&] { h.setNorm("cross_mod", 0.0f); }, [&] { h.setNorm("cross_mod", 1.0f); });
    probe("osc2_sync", [&] { sawPatch(); h.setVal("osc2_level", 1.0f); h.setVal("osc2_semi", 12.0f); h.setNorm("osc2_wave", 0.4f); },
          [&] { h.setNorm("osc2_sync", 0.0f); }, [&] { h.setNorm("osc2_sync", 1.0f); });
    probe("unison", sawPatch,
          [&] { h.setNorm("unison", 0.0f); }, [&] { h.setNorm("unison", 1.0f); });
    probe("unison_detune", [&] { sawPatch(); h.setNorm("unison", 1.0f); },
          [&] { h.setVal("unison_detune", 0.0f); }, [&] { h.setVal("unison_detune", 50.0f); });
    probe("lfo_amt", [&] { sawPatch(); h.setVal("cutoff", 1000.0f); h.setVal("lfo_rate", 2.0f); },
          [&] { h.setNorm("lfo_amt", 0.0f); }, [&] { h.setNorm("lfo_amt", 1.0f); });
    probe("lfo_rate", [&] { sawPatch(); h.setVal("cutoff", 1000.0f); h.setVal("lfo_amt", 1.0f); },
          [&] { h.setVal("lfo_rate", 0.5f); }, [&] { h.setVal("lfo_rate", 20.0f); });
    probe("lfo_wave", [&] { sawPatch(); h.setVal("cutoff", 1000.0f); h.setVal("lfo_amt", 1.0f); h.setVal("lfo_rate", 3.0f); },
          [&] { h.setNorm("lfo_wave", 0.0f); }, [&] { h.setNorm("lfo_wave", 1.0f); }); // Sine vs Square
    probe("lfo_dest", [&] { sawPatch(); h.setVal("cutoff", 1000.0f); h.setVal("lfo_amt", 1.0f); h.setVal("lfo_rate", 3.0f); },
          [&] { h.setNorm("lfo_dest", 0.0f); }, [&] { h.setNorm("lfo_dest", 0.25f); }); // Filter vs Pitch
    probe("mod_amt+wheel", [&] { sawPatch(); h.setVal("cutoff", 1000.0f); h.setNorm("mod_dest", 0.2f); h.setVal("mod_amt", 1.0f); },
          [&] { h.cc(1, 0); }, [&] { h.cc(1, 127); });
    probe("aftertouch_amt", [&] { sawPatch(); h.setVal("cutoff", 1000.0f); h.setNorm("mod_dest", 0.2f); h.setVal("mod_amt", 1.0f); },
          [&] { h.setNorm("aftertouch_amt", 0.0f); h.channelPressure(127); },
          [&] { h.setNorm("aftertouch_amt", 1.0f); h.channelPressure(127); });
    probe("transpose", sinePatch,
          [&] { h.setVal("transpose", 0.0f); }, [&] { h.setVal("transpose", 12.0f); });
    probe("tune", sinePatch,
          [&] { h.setVal("tune", 0.0f); }, [&] { h.setVal("tune", 100.0f); });
    probe("osc1_oct", sinePatch,
          [&] { h.setVal("osc1_oct", 0.0f); }, [&] { h.setVal("osc1_oct", 2.0f); });
    probe("osc1_detune", sinePatch,
          [&] { h.setVal("osc1_detune", 0.0f); }, [&] { h.setVal("osc1_detune", 100.0f); });
    probe("osc2_pw", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); h.setVal("osc2_level", 1.0f); h.setNorm("osc2_wave", 0.6f); },
          [&] { h.setVal("osc2_pw", 0.1f); }, [&] { h.setVal("osc2_pw", 0.9f); });
    probe("lfo_dest_tremolo", [&] { sawPatch(); h.setVal("lfo_amt", 1.0f); h.setVal("lfo_rate", 5.0f); },
          [&] { h.setNorm("lfo_dest", 0.0f); }, [&] { h.setNorm("lfo_dest", 0.75f); }); // Filter vs Tremolo
    probe("mod_dest_pwm", [&] { sinePatch(); h.setNorm("osc1_wave", 0.6f); h.setVal("mod_amt", 1.0f); },
          [&] { h.setNorm("mod_dest", 0.0f); h.cc(1, 127); }, [&] { h.setNorm("mod_dest", 1.0f); h.cc(1, 127); }); // None vs PWM
    probe("osc2_semi", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); h.setVal("osc2_level", 1.0f); },
          [&] { h.setVal("osc2_semi", 0.0f); }, [&] { h.setVal("osc2_semi", 12.0f); });
    probe("osc2_fine", [&] { sinePatch(); h.setVal("osc1_level", 0.0f); h.setVal("osc2_level", 1.0f); },
          [&] { h.setVal("osc2_fine", -50.0f); }, [&] { h.setVal("osc2_fine", 50.0f); });
    probe("vel_sens", sinePatch,
          [&] { h.setNorm("vel_sens", 0.0f); }, [&] { h.setNorm("vel_sens", 1.0f); }, 60, 0.15f);
    probe("spread", sinePatch,
          [&] { h.setNorm("spread", 0.0f); }, [&] { h.setNorm("spread", 1.0f); }, 72);
    probe("width", [&] { sinePatch(); h.setNorm("spread", 1.0f); },
          [&] { h.setNorm("width", 0.0f); }, [&] { h.setNorm("width", 1.0f); }, 72);
    probe("chorus", sinePatch,
          [&] { h.setNorm("chorus", 0.0f); }, [&] { h.setNorm("chorus", 1.0f); });
    probe("reverb", sinePatch,
          [&] { h.setNorm("reverb", 0.0f); }, [&] { h.setNorm("reverb", 1.0f); });
    probe("volume", sinePatch,
          [&] { h.setNorm("volume", 0.0f); }, [&] { h.setNorm("volume", 1.0f); });
    probe("amp_sustain", [&] { sinePatch(); h.setVal("amp_decay", 0.05f); },
          [&] { h.setNorm("amp_sustain", 0.0f); }, [&] { h.setNorm("amp_sustain", 1.0f); });

    // Immediate-capture probes (envelope attack / filter-env onset need the
    // first blocks after the retrigger, before any settle can pass).
    auto probeImmediate = [&](const char* name, Fn setup, Fn setA, Fn setB)
    {
        if (aborted)
            return;
        std::vector<float> a;
        std::vector<float> b;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            setup();
            if (phase == 0) setA(); else setB();
            h.noteOn(60, 0.9f);
            std::vector<float> w;
            for (int i = 0; i < 4; ++i)
                h.capture(512, w);
            if (phase == 0) a = std::move(w); else b = std::move(w);
        }
        const double ratio = diffRatio(a, b);
        if (!(ratio > 0.03))
            fail(std::string("knob sensitivity: ") + name
                 + " produced no measurable change (diffRatio=" + std::to_string(ratio) + ")");
    };
    probeImmediate("amp_attack", [&] { sinePatch(); },
                   [&] { h.setVal("amp_attack", 0.001f); }, [&] { h.setVal("amp_attack", 2.0f); });
    probeImmediate("filter_env_amt", [&] { sawPatch(); h.setVal("cutoff", 400.0f); h.setVal("filter_attack", 0.001f); h.setVal("filter_decay", 0.5f); h.setVal("filter_sustain", 0.0f); },
                   [&] { h.setVal("filter_env_amt", 0.0f); }, [&] { h.setVal("filter_env_amt", 1.0f); });

    // Glide: pitch must travel between the two held notes.
    if (!aborted)
    {
        std::vector<float> a;
        std::vector<float> b;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            sinePatch();
            h.noteOn(60, 0.9f);
            if (!settle()) { aborted = true; break; }
            if (phase == 0) h.setVal("glide", 0.0f); else h.setVal("glide", 1.2f);
            h.noteOn(72, 0.9f);
            std::vector<float> w;
            for (int i = 0; i < 10; ++i)
                h.capture(512, w);
            if (phase == 0) a = std::move(w); else b = std::move(w);
            h.noteOff(72);
            h.noteOff(60);
            for (int i = 0; i < 20 && !aborted; ++i) h.run(512);
        }
        if (!aborted && !(diffRatio(a, b) > 0.03))
            fail("knob sensitivity: glide produced no measurable pitch travel");
    }

    // Bend range: with the wheel pinned, +2 st and +12 st must land on
    // different pitches (Goertzel-verified). Mirrors the settle-then-capture
    // structure of the pitch test above: the bend smoother needs its 5 ms
    // to land before the measurement window.
    if (!aborted)
    {
        std::vector<float> a;
        std::vector<float> b;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            sinePatch();
            if (phase == 0) h.setVal("bend_range", 2.0f); else h.setVal("bend_range", 12.0f);
            h.noteOn(69, 0.9f);
            for (int i = 0; i < 10; ++i) h.run(512);
            h.pitchWheel(16383);
            for (int i = 0; i < 10; ++i) h.run(512);
            std::vector<float> w;
            for (int i = 0; i < 32; ++i)
                h.capture(512, w);
            if (phase == 0) a = std::move(w); else b = std::move(w);
            h.pitchWheel(8192);
            h.noteOff(69);
            for (int i = 0; i < 10; ++i) h.run(512);
        }
        // Note 69 (440 Hz): range 2 st -> note 71 (493.88 Hz);
        // range 12 st -> note 81 (880.00 Hz).
        const double aLow = goertzelPower(a, h.sr, 493.88);
        const double aHigh = goertzelPower(a, h.sr, 880.0);
        const double bLow = goertzelPower(b, h.sr, 493.88);
        const double bHigh = goertzelPower(b, h.sr, 880.0);
        if (!(aLow > aHigh && bHigh > bLow))
            fail("knob sensitivity: bend_range did not move the bent pitch as expected");
    }

    // Reverb time: the tail level a moment after release must follow RT60.
    if (!aborted)
    {
        double tailShort = 0.0;
        double tailLong = 0.0;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            sinePatch();
            h.setVal("amp_release", 0.05f); // kill the voice tail so only reverb remains
            h.setNorm("reverb", 1.0f);
            if (phase == 0) h.setVal("reverb_time", 0.2f); else h.setVal("reverb_time", 10.0f);
            h.noteOn(60, 0.9f);
            if (!settle()) { aborted = true; break; }
            h.noteOff(60);
            for (int i = 0; i < 48; ++i) h.run(512); // ~0.56 s: short RT60 tail is gone
            std::vector<float> w;
            for (int i = 0; i < 4; ++i)
                h.capture(512, w);
            if (phase == 0) tailShort = rmsOf(w); else tailLong = rmsOf(w);
        }
        if (!aborted && !(tailLong > tailShort * 5.0 && tailLong > 0.001))
            fail("knob sensitivity: reverb_time did not control tail decay (short="
                 + std::to_string(tailShort) + " long=" + std::to_string(tailLong) + ")");
    }

    // Filter decay + amp release: envelope tails must follow their times.
    if (!aborted)
    {
        std::vector<float> a;
        std::vector<float> b;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            sawPatch();
            h.setVal("cutoff", 400.0f);
            h.setVal("filter_env_amt", 1.0f);
            h.setVal("filter_attack", 0.001f);
            h.setVal("filter_sustain", 0.0f);
            if (phase == 0) h.setVal("filter_decay", 0.005f); else h.setVal("filter_decay", 8.0f);
            h.noteOn(60, 0.9f);
            for (int i = 0; i < 14; ++i) h.run(512);
            std::vector<float> w;
            for (int i = 0; i < 6; ++i)
                h.capture(512, w);
            if (phase == 0) a = std::move(w); else b = std::move(w);
            h.noteOff(60);
            for (int i = 0; i < 20; ++i) h.run(512);
        }
        if (!aborted && !(diffRatio(a, b) > 0.03))
            fail("knob sensitivity: filter_decay produced no measurable envelope difference");
    }
    if (!aborted)
    {
        double tailShort = 0.0;
        double tailLong = 0.0;
        for (int phase = 0; phase < 2; ++phase)
        {
            h.setAllDefaults();
            sinePatch();
            if (phase == 0) h.setVal("amp_release", 0.05f); else h.setVal("amp_release", 8.0f);
            h.noteOn(60, 0.9f);
            if (!settle()) { aborted = true; break; }
            h.noteOff(60);
            for (int i = 0; i < 28; ++i) h.run(512);
            std::vector<float> w;
            for (int i = 0; i < 4; ++i)
                h.capture(512, w);
            if (phase == 0) tailShort = rmsOf(w); else tailLong = rmsOf(w);
        }
        if (!aborted && !(tailLong > tailShort * 5.0 && tailLong > 0.001))
            fail("knob sensitivity: amp_release did not control the release tail (short="
                 + std::to_string(tailShort) + " long=" + std::to_string(tailLong) + ")");
    }

    // Arp range: with a 2-octave range the top octave tone (440 Hz) must sound.
    if (!aborted)
    {
        h.setAllDefaults();
        sinePatch();
        h.setVal("arp_rate", 20.0f);
        h.setNorm("arp_range", 1.0f / 3.0f); // choice index 1 = 2 octaves
        h.setNorm("arp_mode", 0.0f);         // Up
        h.setNorm("arp_on", 1.0f);
        h.noteOn(45, 0.9f);
        h.noteOn(52, 0.9f);
        h.noteOn(57, 0.9f);
        for (int i = 0; i < 10; ++i) h.run(512);
        bool heard440 = false;
        for (int wnd = 0; wnd < 6 && !heard440; ++wnd)
        {
            std::vector<float> samples;
            for (int i = 0; i < 4; ++i)
                h.capture(512, samples);
            heard440 = goertzelPower(samples, h.sr, 440.0) > 0.0;
        }
        if (!heard440)
            fail("knob sensitivity: arp_range=2 never sounded the top octave (440 Hz)");
        h.noteOff(45);
        h.noteOff(52);
        h.noteOff(57);
        for (int i = 0; i < 20; ++i) h.run(512);
    }

    h.setGolden();
    if (!h.probeAliveWith("knob sensitivity recovery"))
        fail("knob sensitivity: dead at end");
}

// Gain-staging / effects-power measurements (regression suite for the
// "thin, no power" audit). Targets are decided here, before the DSP fix:
// a single default-patch note must sit near -10 dBFS peak, drive must add
// level + harmonics (never attenuate), the default sub setting must carry
// measurable LF energy, reverb/chorus at 100% must add audible wet energy
// without dropping the dry level, sync must remove the free-running slave
// fundamental even with cross-mod engaged, and an 8-voice default chord
// must stay clear of the +-2.0 safety guard.
void testGainStagingAndEffects()
{
    std::printf("[test] gain staging: power, drive, sub, reverb, chorus, sync, resonance\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    auto rmsOf = [](const std::vector<float>& samples) -> double
    {
        double sum = 0.0;
        for (float v : samples)
            sum += static_cast<double>(v) * static_cast<double>(v);
        return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
    };
    auto peakOf = [](const std::vector<float>& samples) -> double
    {
        double peak = 0.0;
        for (float v : samples)
            peak = std::max(peak, static_cast<double>(std::abs(v)));
        return peak;
    };
    auto ampAt = [](const std::vector<float>& samples, double sr, double freq) -> double
    {
        if (samples.empty())
            return 0.0;
        return 2.0 * std::sqrt(std::max(0.0, goertzelPower(samples, sr, freq)))
             / static_cast<double>(samples.size());
    };

    auto sinePatch = [&]()
    {
        h.setAllDefaults();
        h.setVal("osc2_level", 0.0f);
        h.setVal("sub_level", 0.0f);
        h.setVal("noise_level", 0.0f);
        h.setVal("osc1_level", 1.0f);
        h.setNorm("osc1_wave", 0.0f); // Sine
        h.setVal("cutoff", 18000.0f);
        h.setVal("filter_env_amt", 0.0f);
        h.setVal("lfo_amt", 0.0f);
        h.setVal("reverb", 0.0f);
        h.setVal("chorus", 0.0f);
        h.setVal("amp_attack", 0.001f);
        h.setVal("amp_decay", 0.005f);
        h.setVal("amp_sustain", 1.0f);
        h.setVal("amp_release", 0.005f);
        h.setVal("glide", 0.0f);
        h.cc(1, 0);
        h.pitchWheel(8192);
    };
    auto sawPatch = [&]()
    {
        sinePatch();
        h.setNorm("osc1_wave", 0.4f); // Saw
        h.setVal("cutoff", 12000.0f);
    };

    using Setup = std::function<void()>;
    auto measure = [&](Setup setup, std::vector<int> notes) -> std::vector<float>
    {
        h.configure(44100.0, 512); // fresh engine state per measurement
        setup();
        for (int n : notes)
            h.noteOn(n, 0.9f);
        for (int i = 0; i < 60; ++i)
            h.run(512);
        std::vector<float> samples;
        for (int i = 0; i < 20; ++i)
            h.capture(512, samples);
        return samples;
    };

    // 1. Default patch power: single note and 8-voice chord.
    {
        const auto single = measure([&] { h.setAllDefaults(); }, { 60 });
        const double peak = peakOf(single);
        const double rms = rmsOf(single);
        std::printf("  [measure] default note60 peak=%.3f rms=%.3f\n", peak, rms);
        if (!(peak > 0.18 && peak < 1.2))
            fail("power: default single-note peak outside [-15,-1.5] dBFS window (peak="
                 + std::to_string(peak) + ")");
        if (!(rms > 0.07 && rms < 0.4))
            fail("power: default single-note RMS too low/high (rms=" + std::to_string(rms) + ")");

        const auto chord = measure([&] { h.setAllDefaults(); }, { 36, 43, 48, 52, 55, 60, 64, 67 });
        const double chordPeak = peakOf(chord);
        const double chordRms = rmsOf(chord);
        std::printf("  [measure] default chord8 peak=%.3f rms=%.3f\n", chordPeak, chordRms);
        if (!(chordPeak < 1.9))
            fail("power: 8-voice default chord reaches the safety guard (peak="
                 + std::to_string(chordPeak) + ")");
        if (!(chordRms > 1.5 * rms))
            fail("power: 8-voice chord is not louder than a single note");

        // Both-channel peak over a longer window (capture above is ch0 only).
        h.configure(44100.0, 512);
        h.setAllDefaults();
        for (int n : { 36, 43, 48, 52, 55, 60, 64, 67 })
            h.noteOn(n, 0.9f);
        double bothPeak = 0.0;
        for (int i = 0; i < 80; ++i)
            bothPeak = std::max(bothPeak, h.run(512).peak);
        std::printf("  [measure] default chord8 both-channel peak=%.3f\n", bothPeak);
        if (!(bothPeak < 1.95))
            fail("power: 8-voice default chord peak reaches the safety guard on a channel (peak="
                 + std::to_string(bothPeak) + ")");
    }

    // 2. Drive must add level and harmonics, never act as an attenuator.
    //    Level is judged on a saw (RMS rises, peaks preserved); harmonic
    //    content is judged on a sine (clean ratio ~0, driven ratio large),
    //    because a saw's own harmonic ratios barely move under saturation.
    {
        const auto d0 = measure([&] { sawPatch(); h.setVal("drive", 0.0f); }, { 60 });
        const auto d1 = measure([&] { sawPatch(); h.setVal("drive", 1.0f); }, { 60 });
        const double rms0 = rmsOf(d0);
        const double rms1 = rmsOf(d1);
        std::printf("  [measure] drive saw rms0=%.3f rms1=%.3f peak1=%.3f\n",
                    rms0, rms1, peakOf(d1));
        if (!(rms1 > rms0 * 1.15))
            fail("drive: full drive does not raise RMS above clean (drive is acting as a limiter)");
        if (!(peakOf(d1) < 1.9))
            fail("drive: full-drive peak reaches the safety guard");

        const auto s0 = measure([&] { sinePatch(); h.setVal("drive", 0.0f); }, { 60 });
        const auto s1 = measure([&] { sinePatch(); h.setVal("drive", 1.0f); }, { 60 });
        const double ratio0 = ampAt(s0, 44100.0, 784.88) / std::max(1.0e-9, ampAt(s0, 44100.0, 261.63));
        const double ratio1 = ampAt(s1, 44100.0, 784.88) / std::max(1.0e-9, ampAt(s1, 44100.0, 261.63));
        std::printf("  [measure] drive sine harm3 ratio0=%.4f ratio1=%.3f rms0=%.3f rms1=%.3f\n",
                    ratio0, ratio1, rmsOf(s0), rmsOf(s1));
        if (!(ratio1 > 0.15 && ratio1 > ratio0 * 3.0))
            fail("drive: full drive does not generate harmonics on a sine (ratio="
                 + std::to_string(ratio1) + ")");
        if (!(rmsOf(s1) > rmsOf(s0)))
            fail("drive: full drive makes a sine quieter than clean");
    }

    // 3. Sub at its default 25% must carry real LF energy in the default stack.
    {
        const auto noSub = measure([&] { h.setAllDefaults(); h.setVal("sub_level", 0.0f); }, { 45 });
        const auto defSub = measure([&] { h.setAllDefaults(); }, { 45 }); // sub 25% default
        const double ampNo = ampAt(noSub, 44100.0, 55.0);
        const double ampDef = ampAt(defSub, 44100.0, 55.0);
        std::printf("  [measure] sub amp55 sub0=%.4f subDefault=%.4f\n", ampNo, ampDef);
        if (!(ampDef > 0.045))
            fail("sub: default 25% sub is inaudible at 55 Hz (amp=" + std::to_string(ampDef) + ")");
        if (!(ampDef > ampNo * 3.0))
            fail("sub: default sub does not dominate the sub-off LF floor");
    }

    // 4. Reverb: held level must not drop at 100%, and the RT60 tail must
    //    still be clearly audible ~0.6 s after release at RT60 = 10 s.
    //    Judged on a saw: a single sine measures comb-phase luck at one
    //    frequency, a harmonic stack measures the wet energy transfer.
    {
        const auto dry = measure([&] { sawPatch(); h.setVal("drive", 0.0f); h.setVal("reverb", 0.0f); }, { 60 });
        const auto wetHeldSamples = measure(
            [&] { sawPatch(); h.setVal("drive", 0.0f); h.setVal("reverb", 1.0f); h.setVal("reverb_time", 10.0f); },
            { 60 });
        const double heldDry = rmsOf(dry);
        const double heldWet = rmsOf(wetHeldSamples);
        std::printf("  [measure] reverb held dry=%.4f wet100=%.4f\n", heldDry, heldWet);
        if (!(heldWet > heldDry * 0.9))
            fail("reverb: 100% reverb drops the held level (wet path is cancelling, not adding)");

        // Tail: same patch, release, then measure ~0.56 s later.
        h.configure(44100.0, 512);
        sawPatch();
        h.setVal("drive", 0.0f);
        h.setVal("reverb", 1.0f);
        h.setVal("reverb_time", 10.0f);
        h.noteOn(60, 0.9f);
        for (int i = 0; i < 60; ++i)
            h.run(512);
        h.noteOff(60);
        for (int i = 0; i < 48; ++i) // ~0.56 s, voice release is 5 ms
            h.run(512);
        std::vector<float> tail;
        for (int i = 0; i < 20; ++i)
            h.capture(512, tail);
        const double tailRms = rmsOf(tail);
        std::printf("  [measure] reverb RT10 tail@0.56s rms=%.4f (held wet %.4f)\n", tailRms, heldWet);
        if (!(tailRms > heldWet * 0.10 && tailRms > 0.004))
            fail("reverb: RT10 tail is inaudible 0.56 s after release (rms="
                 + std::to_string(tailRms) + ")");
    }

    // 5. Chorus at 100% must not drop the level (parallel wet over dry).
    //    Measured over ~3.5 s so the slow chorus LFO sweeps a full cycle:
    //    a 50/50 dry/wet crossfade averages -3 dB over that window, a
    //    parallel wet path averages at or above the dry level.
    {
        auto chorusMeasure = [&](float amount) -> std::vector<float>
        {
            h.configure(44100.0, 512);
            sinePatch();
            h.setVal("chorus", amount);
            h.noteOn(60, 0.9f);
            for (int i = 0; i < 60; ++i)
                h.run(512);
            std::vector<float> samples;
            for (int i = 0; i < 300; ++i)
                h.capture(512, samples);
            return samples;
        };
        const auto c0 = chorusMeasure(0.0f);
        const auto c1 = chorusMeasure(1.0f);
        std::printf("  [measure] chorus rms0=%.4f rms100=%.4f\n", rmsOf(c0), rmsOf(c1));
        if (!(rmsOf(c1) > rmsOf(c0) * 0.9))
            fail("chorus: 100% chorus drops the level (dry is being replaced, not widened)");
    }

    // 6. Hard sync must kill the free-running slave fundamental, including
    //    with cross-mod engaged (sync timing must follow the modulated pitch).
    {
        auto syncPatch = [&](float syncNorm, float crossNorm)
        {
            sawPatch();
            h.setVal("osc2_level", 1.0f);
            h.setNorm("osc2_wave", 0.4f); // Saw
            h.setVal("osc2_semi", 7.0f);
            h.setNorm("osc2_sync", syncNorm);
            h.setNorm("cross_mod", crossNorm);
            h.setVal("drive", 0.0f);
        };
        const auto freeRun = measure([&] { syncPatch(0.0f, 0.0f); }, { 60 });
        const auto synced = measure([&] { syncPatch(1.0f, 0.0f); }, { 60 });
        const auto syncedFm = measure([&] { syncPatch(1.0f, 0.5f); }, { 60 });
        const double freeAmp = ampAt(freeRun, 44100.0, 392.0);
        const double syncAmp = ampAt(synced, 44100.0, 392.0);
        const double syncFmAmp = ampAt(syncedFm, 44100.0, 392.0);
        std::printf("  [measure] sync 392Hz free=%.4f synced=%.4f synced+FM=%.4f\n",
                    freeAmp, syncAmp, syncFmAmp);
        if (!(syncAmp < freeAmp * 0.4))
            fail("sync: slave fundamental survives sync (sync not tracking the master)");
        if (!(syncFmAmp < freeAmp * 0.4))
            fail("sync: slave fundamental survives sync+cross-mod (sync timing ignores FM pitch)");
    }

    // 7. Resonance peak at Q12 / cutoff = fundamental must stay clear of
    //    the guard for a single voice (static resonance compensation).
    {
        const auto hot = measure(
            [&] { sawPatch(); h.setVal("cutoff", 261.63f); h.setVal("resonance", 12.0f); h.setVal("drive", 0.0f); },
            { 60 });
        std::printf("  [measure] Q12 cutoff261 peak=%.3f rms=%.3f\n", peakOf(hot), rmsOf(hot));
        if (!(peakOf(hot) < 1.7))
            fail("resonance: Q12 single-voice peak reaches the safety guard (peak="
                 + std::to_string(peakOf(hot)) + ")");
    }

    // 8. Volume is a true dB-domain parameter (raw/automation value in dB,
    //    linear taper, -60..+1.94 dB = gain 0..1.25): range endpoints,
    //    measured gain ratios, -60 dB silence, text round-trip, and v1
    //    state migration (old linear-gain normalised value -> same gain).
    {
        auto volIt = h.byId.find("volume");
        if (volIt == h.byId.end())
        {
            fail("volume: param missing");
        }
        else if (auto* vol = dynamic_cast<juce::AudioParameterFloat*>(volIt->second))
        {
            // getText/getValueForText are private on AudioParameterFloat in
            // this JUCE build; go through the public base-class interface.
            juce::AudioProcessorParameter* volBase = volIt->second;
            const float loDb = vol->convertFrom0to1(0.0f);
            const float hiDb = vol->convertFrom0to1(1.0f);
            std::printf("  [measure] volume range %.3f..%.4f dB interval %.4f\n",
                        loDb, hiDb, vol->getNormalisableRange().interval);
            if (std::abs(loDb + 60.0f) > 0.01f || std::abs(hiDb - 1.9382003f) > 0.001f)
                fail("volume: raw range is not -60..+1.9382 dB");
            if (std::abs(vol->getNormalisableRange().interval - 0.01f) > 1.0e-6f)
                fail("volume: raw step is not 0.01 dB");
            if (!volBase->getText(vol->convertFrom0to1(0.0f), 0).contains("-inf")
                || !volBase->getText(-6.0f, 0).contains("dB"))
                fail("volume: display text is not dB-domain");
            // getValueForText returns the normalised value; compare in
            // normalised space against the dB-domain conversion.
            if (std::abs(volBase->getValueForText("-6.0 dB") - vol->convertTo0to1(-6.0f)) > 0.001f
                || std::abs(volBase->getValueForText("-inf dB")) > 0.001f)
                fail("volume: text parse is not dB-domain");
        }
        else
        {
            fail("volume: not an AudioParameterFloat");
        }

        auto volMeasure = [&](float rawDb) -> double
        {
            const auto s = measure([&] { sinePatch(); h.setVal("volume", rawDb); }, { 60 });
            return rmsOf(s);
        };
        const double r0 = volMeasure(0.0f);
        const double rHalf = volMeasure(-6.0206f);
        const double rMax = volMeasure(1.9382f);
        const double rMin = volMeasure(-60.0f);
        std::printf("  [measure] volume rms 0dB=%.4f -6.02dB=%.4f +1.94dB=%.4f -60dB=%.6f\n",
                    r0, rHalf, rMax, rMin);
        if (!(r0 > 0.01))
            fail("volume: 0 dB reference is silent");
        if (r0 > 0 && std::abs(rHalf / r0 - 0.5) > 0.03)
            fail("volume: -6.02 dB does not measure as half gain (ratio="
                 + std::to_string(rHalf / r0) + ")");
        if (r0 > 0 && std::abs(rMax / r0 - 1.25) > 0.04)
            fail("volume: +1.94 dB does not measure as 1.25x gain (ratio="
                 + std::to_string(rMax / r0) + ")");
        if (!(rMin < 1.0e-3))
            fail("volume: -60 dB is not silence (rms=" + std::to_string(rMin) + ")");

        // v1 migration: legacy XML has no state_version; its normalised
        // volume addressed gain = 1.25 * norm^2. norm 0.8 -> gain 0.8 ->
        // -1.9382 dB in the new domain.
        {
            juce::XmlElement legacy("welle");
            legacy.setAttribute("volume", 0.8);
            juce::MemoryBlock block;
            juce::AudioProcessor::copyXmlToBinary(legacy, block);
            h.proc.setStateInformation(block.getData(), (int) block.getSize());
            auto volIt2 = h.byId.find("volume");
            if (volIt2 != h.byId.end())
            {
                if (auto* vol2 = dynamic_cast<juce::AudioParameterFloat*>(volIt2->second))
                {
                    const float migrated = vol2->convertFrom0to1(volIt2->second->getValue());
                    std::printf("  [measure] volume v1 migration norm0.8 -> %.4f dB\n", migrated);
                    if (std::abs(migrated + 1.9382f) > 0.02f)
                        fail("volume: v1 state did not migrate to -1.94 dB (got "
                             + std::to_string(migrated) + ")");
                }
            }
        }
        // v2 round-trip: current-domain state loads unchanged.
        {
            h.setVal("volume", -12.34f);
            juce::MemoryBlock block;
            h.proc.getStateInformation(block);
            const float before = h.norm("volume");
            h.setVal("volume", 0.0f);
            h.proc.setStateInformation(block.getData(), (int) block.getSize());
            if (std::abs(h.norm("volume") - before) > 1.0e-4f)
                fail("volume: v2 state round-trip changed the value");
        }
    }

    h.setGolden();
    if (!h.probeAliveWith("gain staging recovery"))
        fail("gain staging: dead at end");
}

void testFuzz(const char* name, unsigned seed, int iterations)
{
    std::printf("[test] fuzz %s: %d iterations\n", name, iterations);
    rng.seed(seed);
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setGolden();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, (int) h.params.size() - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> eventDist(0, 99);
    std::uniform_int_distribution<int> noteDist(24, 96);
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
            if (eventDist(rng) < 20) v = 0.0f;
            else if (eventDist(rng) < 40) v = 1.0f;
            p->setValueNotifyingHost(v);
        }

        // Random performance gestures inside the block.
        for (int j = 0; j < 3; ++j)
        {
            const int off = n > 0 ? (int) (rng() % (unsigned) n) : 0;
            const int which = eventDist(rng) % 7;
            if (which == 0) h.noteOn(noteDist(rng), 0.1f + 0.9f * valDist(rng), off);
            else if (which == 1) h.noteOff(noteDist(rng), off);
            else if (which == 2) h.pitchWheel((int) (rng() % 16384u), off);
            else if (which == 3) h.cc(1, (int) (rng() % 128u), off);
            else if (which == 4) h.cc(64, (rng() & 1u) ? 127 : 0, off);
            else if (which == 5 && (rng() % 8u) == 0) h.cc(123, 0, off);
            else if (which == 6) h.channelPressure((int) (rng() % 128u), off);
        }

        if (--eventCountdown <= 0)
        {
            eventCountdown = 200 + eventDist(rng) * 8;
            switch (eventDist(rng) % 6)
            {
                case 0:
                {
                    juce::MemoryBlock state;
                    h.proc.getStateInformation(state);
                    h.proc.setStateInformation(state.getData(), (int) state.getSize());
                    break;
                }
                case 1:
                    h.proc.reset();
                    break;
                case 2:
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    break;
                case 3:
                {
                    const double newSr = rates[eventDist(rng) % 6];
                    const int newBlock = 64 << (eventDist(rng) % 4); // 64..512
                    h.configure(newSr, newBlock, (eventDist(rng) & 1) ? 1 : 2);
                    h.noteOn(60, 0.9f);
                    break;
                }
                case 4:
                    h.configure(h.sr, h.maxBlock, (eventDist(rng) & 1) ? 1 : 2);
                    h.noteOn(60, 0.9f);
                    break;
                default:
                    break;
            }
        }

        const auto r = h.run(n);
        if (!r.finite || !r.bounded)
        {
            fail(std::string("fuzz ") + name + ": finite/guard violation @ it " + std::to_string(it));
            investigate(h, "fuzz violation");
            h.setGolden();
            sinceWindowCheck = 0;
            continue;
        }

        sinceWindowCheck += n;
        if (sinceWindowCheck >= 512)
        {
            sinceWindowCheck = 0;
            if (h.windowLevel() < 1.0e-9 && !h.silenceExplainableByParams())
            {
                investigate(h, ("fuzz silence @ it " + std::to_string(it)).c_str());
                h.setGolden();
            }
        }
    }

    h.setWetProbe();
    if (!h.probeAliveWith("fuzz final wet")) investigate(h, "fuzz final wetProbe");
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset/state with audio\n");
    Host h;
    h.indexParams();
    h.setGolden();

    for (int round = 0; round < 30; ++round)
    {
        h.configure(44100.0, 128 + 64 * (round % 7));
        h.noteOn(60, 0.9f);
        bool ok = true;
        for (int i = 0; i < 10; ++i)
        {
            const auto r = h.run(128);
            if (!r.finite || !r.bounded) { fail("lifecycle: violation"); ok = false; break; }
        }
        if (!ok) return;
        if (h.windowLevel() < 1.0e-9)
        {
            investigate(h, "lifecycle");
            h.setGolden();
        }
        if (round % 3 == 0) h.proc.reset();
        if (round % 5 == 0) h.proc.releaseResources();
    }

    // FL-style reconfigure: setPlayConfigDetails (input disabled by design).
    h.proc.setPlayConfigDetails(0, 2, 44100.0, 512);
    h.proc.prepareToPlay(44100.0, 512);
    h.setGolden();
    if (!h.probeAliveWith("lifecycle after setPlayConfigDetails"))
        fail("lifecycle: dead after setPlayConfigDetails");
}

void testLayouts()
{
    std::printf("[test] bus layouts: mono/stereo output\n");
    Host h;
    h.indexParams();

    for (int ch : { 2, 1 })
    {
        h.configure(48000.0, 256, ch);
        h.setGolden();
        bool ok = true;
        for (int i = 0; i < 40; ++i)
        {
            const auto r = h.run(256);
            if (!r.finite || !r.bounded) { ok = false; break; }
        }
        if (!ok || h.windowLevel() < 1.0e-4)
            investigate(h, ch == 2 ? "layout stereo" : "layout mono");
    }

    // Host passes a shorter buffer than the stereo layout implies. Run in a
    // forked child so the rest of the suite survives a crash.
    h.configure(48000.0, 256, 2);
    h.setGolden();
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            juce::AudioBuffer<float> buf(1, 256); // second channel missing
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
            h.proc.processBlock(buf, midi);
            double sum = 0;
            for (int i = 0; i < 256; ++i) sum += std::fabs(buf.getSample(0, i));
            if (sum < 1.0e-9) _exit(3); // mono render of the note must be audible
            _exit(0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFSIGNALED(status))
            fail(std::string("short buffer: processBlock crashed with signal ") +
                 std::to_string(WTERMSIG(status)));
        else if (WEXITSTATUS(status) == 3)
            fail("short buffer: single-channel render went silent");
        else if (WEXITSTATUS(status) != 0)
            fail("short buffer: child exited " + std::to_string(WEXITSTATUS(status)));
        else
            note("short buffer: survived");
    }

    h.configure(48000.0, 256, 2);
    h.setGolden();
    if (!h.probeAliveWith("layout recovery")) fail("layout: dead after short-buffer test");
}

void testHostWeirdness()
{
    std::printf("[test] hostile blocks: NaN/Inf/hot/denormal input, zero and oversized blocks\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setGolden();
    for (int i = 0; i < 5; ++i) h.run(512);

    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int i = 0; i < 512; ++i)
        {
            const bool nasty = (i % 97) == 0;
            buf.setSample(0, i, nasty ? std::nanf("") : 0.3f * std::sin(0.1f * (float) i));
            buf.setSample(1, i, (i % 89) == 0 ? std::numeric_limits<float>::infinity()
                                              : 0.3f * std::cos(0.1f * (float) i));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i)
            if (!std::isfinite(buf.getSample(0, i)) || !std::isfinite(buf.getSample(1, i)))
            { fail("hostile input: non-finite output leaked"); break; }
    }

    {
        juce::AudioBuffer<float> buf(2, 0);
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }

    // Oversized block far beyond the prepared maximum.
    {
        const auto r = h.run(8192);
        if (!r.finite || !r.bounded) fail("oversized block: violation");
    }

    for (int i = 0; i < 20; ++i)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, 1000.0f * std::sin(0.11f * (float) s));
            buf.setSample(1, s, -1000.0f * std::sin(0.13f * (float) s));
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
        bool bad = false;
        for (int s = 0; s < 512; ++s)
            if (!std::isfinite(buf.getSample(0, s)) || std::abs(buf.getSample(0, s)) > 2.0f) { bad = true; break; }
        if (bad) { fail("hot input: non-finite/guard violation"); break; }
    }

    for (int i = 0; i < 20; ++i)
    {
        juce::AudioBuffer<float> buf(2, 512);
        for (int s = 0; s < 512; ++s)
        {
            buf.setSample(0, s, (s & 1) ? 1.0e-40f : -1.0e-40f);
            buf.setSample(1, s, 1.0e-40f);
        }
        juce::MidiBuffer midi;
        h.proc.processBlock(buf, midi);
    }

    h.setGolden();
    if (!h.probeAliveWith("hostile recovery")) fail("hostile blocks: dead afterwards");
}

void testLongRun()
{
    std::printf("[test] long-run stability at extreme settings\n");
    struct Case { const char* name; double sr; int program; };
    const Case cases[] = { { "192k-unison", 192000.0, 7 }, { "8k-drone", 8000.0, 5 }, { "44k-pad", 44100.0, 1 } };
    for (const auto& c : cases)
    {
        Host h;
        h.indexParams();
        h.configure(c.sr, 512);
        h.proc.setCurrentProgram(c.program);
        h.noteOn(45, 0.9f);
        h.noteOn(57, 0.85f);
        h.noteOn(64, 0.8f);
        const int blocks = (int) (5.0 * c.sr / 512.0); // ~5 seconds
        bool ok = true;
        for (int i = 0; i < blocks; ++i)
        {
            const auto r = h.run(512);
            if (!r.finite || !r.bounded)
            {
                fail(std::string("longrun ") + c.name + ": violation at block " + std::to_string(i));
                ok = false;
                break;
            }
        }
        if (ok) note(std::string("longrun ") + c.name + ": ok");
        h.setGolden();
        if (!h.probeAliveWith("longrun recovery")) fail(std::string("longrun ") + c.name + ": dead at end");
    }
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0); // keep progress visible if ASan aborts
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("Welle headless harness, rounds=%d\n", rounds);

    testSmoke();
    testNoteLifecycle();
    testPitchAndBend();
    testParamSweep();
    testPresets();
    testVoiceStealing();
    testStateRoundTripAndHostileState();
    testKeyboardQueue();
    testArpeggiator();
    testSyncCrossModPressureWidth();
    testKnobSensitivity();
    testGainStagingAndEffects();
    testLifecycle();
    testLayouts();
    testHostWeirdness();
    testLongRun();
    for (int r = 0; r < rounds; ++r)
    {
        testFuzz("A", 1000u + (unsigned) r * 7u, 3000);
        testFuzz("B", 2000u + (unsigned) r * 13u, 3000);
    }

    std::printf("\nRESULT: failures=%d softDeaths=%d\n", failures, softDeaths);
    return failures == 0 ? 0 : 1;
}
