// Headless ASan+UBSan test suite for SKADI.
//
// Simulates a VST3 host driving a synthesiser: held/random notes, parameter
// automation to both extremes, state save/load, bus layout + sample-rate +
// block-size churn, double precision, hostile input data. After every phase it
// verifies the plugin still produces audio with a held note ("alive"): a dead
// engine (NaN state, stuck voices, disabled output) shows up as exact digital
// silence or non-finite output. ASan/UBSan catch memory UB.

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
std::mt19937 rng { 0x5CAD1u };

int failures = 0;
int softDeaths = 0;

// Rolling record of recent fuzz activity, printed when something dies.
std::vector<std::string> g_recentEvents;
void recordEvent(const std::string& e)
{
    g_recentEvents.push_back(e);
    if (g_recentEvents.size() > 24) g_recentEvents.erase(g_recentEvents.begin());
}

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void pass(const std::string& msg) { std::printf("  [PASS] %s\n", msg.c_str()); }
void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct TestPlayHead final : juce::AudioPlayHead
{
    bool playing = true;
    double bpm = 120.0;
    double ppq = 0.0;
    bool present = true;

    juce::Optional<PositionInfo> getPosition() const override
    {
        if (! present) return juce::nullopt;
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(bpm);
        info.setPpqPosition(ppq);
        return info;
    }
};

struct BlockResult
{
    double rms = 0;
    double peak = 0;
    bool finite = true;
    int samples = 0;
};

struct Host
{
    PluginProcessor proc;
    TestPlayHead playHead;
    double sr = 44100.0;
    int maxBlock = 512;

    std::map<std::string, juce::AudioProcessorParameter*> byId;
    std::vector<juce::AudioProcessorParameter*> params;

    std::vector<float> window;   // rolling output window for silence detection
    int windowPos = 0;

    // The probe note is re-sent at the start of every block so that lifecycle
    // events (reset / prepare / state reload) can never leave the engine
    // without a voice and mask a real death.
    bool retrigger = true;
    int heldNote = 60;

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

    void setProbe()
    {
        setAllDefaults();
        retrigger = true;
    }

    bool configure(double sampleRate, int block, int channels = 2)
    {
        sr = sampleRate;
        maxBlock = block;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                       : juce::AudioChannelSet::stereo();
        const bool ok = proc.setBusesLayout(layout);
        if (! ok) fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, maxBlock);
        proc.prepareToPlay(sr, maxBlock);
        window.assign(2048, 0.0f);
        windowPos = 0;
        retrigger = true;
        return ok;
    }

    BlockResult run(int n) { return runT<float>(n); }
    BlockResult runDouble(int n) { return runT<double>(n); }

    template <typename T>
    BlockResult runT(int n)
    {
        const int outCh = proc.getChannelCountOfBus(false, 0);
        juce::AudioBuffer<T> buf(outCh, n);
        buf.clear();

        juce::MidiBuffer midi;
        if (retrigger)
            midi.addEvent(juce::MidiMessage::noteOn(1, heldNote, (juce::uint8) 100), 0);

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
                if (! std::isfinite(x)) { r.finite = false; continue; }
                sum += x * x;
                count += 1.0;
                r.peak = std::max(r.peak, std::fabs(x));
                window[windowPos] = static_cast<float>(std::fabs(x));
                windowPos = (windowPos + 1) % (int) window.size();
            }
        }
        r.rms = count > 0 ? std::sqrt(sum / (double) count) : 0.0;
        return r;
    }

    double windowLevel() const
    {
        double s = 0;
        for (float v : window) s += v;
        return s / (double) window.size();
    }

    // Legitimate reasons for digital silence while probing with a held note.
    bool silenceExplainableByParams() const
    {
        if (! retrigger) return true;                       // probe note disabled
        if (norm("m_mute") >= 0.5f) return true;            // master mute
        if (norm("oa_vol") < 1.0e-4f && norm("ob_vol") < 1.0e-4f)
            return true;                                    // both amp stages closed
        return false;
    }

    bool paramsSane() const
    {
        for (auto* p : params)
        {
            const float v = p->getValue();
            if (! std::isfinite(v) || v < -1.0e-6f || v > 1.0f + 1.0e-6f)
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

// Investigate a suspicious silent window: restore the probe (defaults + held
// note) and check whether audio comes back. Returns true if alive again.
bool investigate(Host& h, const char* context)
{
    const bool sane = h.paramsSane();
    const double lvl = h.windowLevel();
    std::printf("  [suspect] %s: window level %.3e paramsSane=%d\n",
                context, lvl, (int) sane);
    std::printf("  [telemetry] activeVoices=%d modAPhase=%g modCPhase=%g shaperLevel=%g\n",
                h.proc.getActiveVoices(), (double) h.proc.getModAPhase(),
                (double) h.proc.getModCPhase(), (double) h.proc.getShaperLevel());
    if (! g_recentEvents.empty())
    {
        std::printf("  [recent-events]\n");
        for (const auto& e : g_recentEvents) std::printf("    %s\n", e.c_str());
    }
    h.dumpParams("suspect");

    h.setProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    double lvl2 = h.windowLevel();
    bool alive = lvl2 > 1.0e-4 && std::isfinite(lvl2);

    std::printf("  [recover] probe=%.3e activeVoices=%d\n",
                lvl2, h.proc.getActiveVoices());

    if (! alive)
    {
        // Stage 2: re-prepare + reset the engine.
        h.proc.prepareToPlay(h.sr, h.maxBlock);
        h.proc.reset();
        h.setProbe();
        for (int i = 0; i < 40; ++i) h.run(512);
        lvl2 = h.windowLevel();
        alive = lvl2 > 1.0e-4 && std::isfinite(lvl2);
        std::printf("  [recover2 prepare+reset] probe=%.3e activeVoices=%d\n",
                    lvl2, h.proc.getActiveVoices());
        if (alive)
            std::printf("  [DIAG] recovered by prepare+reset -> engine-state issue\n");
    }

    if (! alive)
    {
        // Stage 3: a completely fresh instance with the same layout.
        const int fch = h.proc.getMainBusNumOutputChannels();
        Host freshH;
        freshH.configure(h.sr, h.maxBlock, fch);
        freshH.playHead.bpm = 120.0;
        freshH.setProbe();
        for (int i = 0; i < 40; ++i) freshH.run(512);
        const double lvl3 = freshH.windowLevel();
        std::printf("  [recover3 fresh instance] probe=%.3e\n", lvl3);
        if (lvl3 > 1.0e-4 && std::isfinite(lvl3))
        {
            std::printf("  [DIAG] fresh instance sounds -> persistent corruption of this instance\n");
            alive = false; // still a failure for THIS instance, but with diagnosis
        }
    }

    if (alive)
    {
        ++softDeaths;
        if (! sane)
            fail(std::string(context) + ": parameter values went insane (NaN/out of range)");
        else
            note(std::string(context) + ": silence reproduced, recovered after parameter "
                 "refresh (parameter-driven death)");
        h.setProbe();
        return true;
    }

    fail(std::string(context) + ": HARD DEATH - audio does not come back after parameter "
         "refresh (engine state dead).");
    h.dumpParams("hard-death");
    return false;
}

// ---------------------------------------------------------------------------

void testMetadataAndIds()
{
    std::printf("[test] metadata, programs, stable parameter IDs\n");
    Host h;
    h.indexParams();

    if (h.proc.getNumPrograms() != 1) fail("getNumPrograms != 1");
    if (h.proc.getProgramName(0) != "Default") fail("program 0 is not Default");
    if (! h.proc.hasEditor()) fail("hasEditor() != true");
    if (! h.proc.supportsDoublePrecisionProcessing()) fail("double precision not supported");
    if (h.proc.getTailLengthSeconds() < 1.0) fail("tail length too short");
    if ((int) h.params.size() != 84) fail("expected 84 params, got " + std::to_string(h.params.size()));

    const char* required[] = {
        "polyphony", "portamento", "voices", "velocity", "atk", "gshift", "gmod",
        "keytrack", "ktshift", "spread",
        "ma_wave", "ma_sync", "ma_env", "ma_lfo", "ma_rate", "ma_pitch", "ma_index", "ma_shift",
        "mc_wave", "mc_sync", "mc_env", "mc_lfo", "mc_rate", "mc_motion", "mc_vol",
        "mc_filter", "mc_moda",
        "oa_wave", "oa_motion", "oa_sweep", "oa_index", "oa_indexmod", "oa_shift",
        "oa_octave", "oa_fine", "oa_atk", "oa_dec", "oa_sus", "oa_rel", "oa_vol",
        "ob_wave", "ob_motion", "ob_sweep", "ob_index", "ob_indexmod", "ob_shift",
        "ob_octave", "ob_fine", "ob_atk", "ob_dec", "ob_sus", "ob_rel", "ob_vol",
        "fe_atk", "fe_dec", "fe_sus", "fe_rel", "fe_inv", "fe_amt",
        "sh_env", "sh_kbd", "sh_amt", "sh_drive", "sh_mix", "sh_curve", "sh_tone", "semi",
        "fx_mode", "fx_mix", "fx_time", "fx_feedback", "fx_pan", "fx_width",
        "m_drive", "m_driveamt", "m_volume", "m_mute", "m_softclip", "m_bypass",
        "rv_size", "rv_decay", "rv_damp", "oa_wt", "ob_wt"
    };
    for (const char* id : required)
        if (h.byId.find(id) == h.byId.end())
            fail(std::string("missing stable param id: ") + id);

    // defaults inside range
    for (auto* p : h.params)
    {
        const float d = p->getDefaultValue();
        if (! std::isfinite(d) || d < 0.0f || d > 1.0f)
            fail("default out of range for a parameter");
    }

    // state round trip on a fresh processor
    h.configure(44100.0, 256);
    h.setProbe();
    h.setNorm("oa_octave", 0.8f);
    h.setNorm("rv_decay", 0.33f);
    const float wantDec = h.norm("rv_decay");
    h.setNorm("sh_drive", 0.77f);
    h.setNorm("fx_mode", 1.0f);
    h.setNorm("m_volume", 0.9f);

    juce::MemoryBlock state;
    h.proc.getStateInformation(state);
    if (state.getSize() == 0) fail("getStateInformation produced nothing");

    PluginProcessor fresh;
    fresh.setStateInformation(state.getData(), (int) state.getSize());
    auto getF = [&fresh](const char* id) -> float
    {
        for (auto* p : fresh.getParameters())
            if (auto* w = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                if (w->paramID == id) return p->getValue();
        return -1.0f;
    };
    const float wantOct = h.norm("oa_octave");
    if (std::abs(getF("oa_octave") - wantOct) > 1.0e-4f) fail("state: oa_octave not restored");
    if (std::abs(getF("rv_decay") - wantDec) > 1.0e-4f) fail("state: rv_decay not restored");
    if (std::abs(getF("sh_drive") - 0.77f) > 1.0e-4f) fail("state: sh_drive not restored");
    if (std::abs(getF("fx_mode") - 1.0f) > 1.0e-4f)  fail("state: fx_mode not restored");
    if (std::abs(getF("m_volume") - 0.9f) > 1.0e-4f) fail("state: m_volume not restored");

    // hostile state must be ignored, not crash
    const char garbage[] = "not a preset at all";
    fresh.setStateInformation(garbage, (int) sizeof(garbage));
    if (! std::isfinite(getF("m_volume"))) fail("garbage state corrupted a parameter");

    pass("metadata + state");
}

void testSmoke()
{
    std::printf("[test] smoke: held note, float + double precision\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setProbe();

    double worst = 1e9;
    for (int i = 0; i < 200; ++i)
    {
        const auto r = h.run(512);
        worst = std::min(worst, r.rms);
        if (! r.finite) { fail("smoke: non-finite output"); break; }
    }
    if (worst < 1.0e-3) fail("smoke: output died (rms " + std::to_string(worst) + ")");

    // without a note the synth must be quiet but finite
    h.retrigger = false;
    double loud = 0.0;
    for (int i = 0; i < 50; ++i)
    {
        const auto r = h.run(512);
        if (! r.finite) { fail("smoke: non-finite while idle"); break; }
        loud = std::max(loud, r.rms);
    }
    if (loud > 1.0e-2) note("idle output rms " + std::to_string(loud) + " (release tail?)");
    h.retrigger = true;

    // double precision path
    for (int i = 0; i < 100; ++i)
    {
        const auto r = h.runDouble(512);
        if (! r.finite || r.rms < 1.0e-3) { fail("smoke(double): died"); break; }
    }

    if (h.windowLevel() < 1.0e-4) fail("smoke: probe dead at end");
    pass("smoke");
}

void testParamSweep()
{
    std::printf("[test] parameter sweep: every param to both extremes\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 256);
    h.setProbe();

    for (size_t pi = 0; pi < h.params.size(); ++pi)
    {
        auto* p = h.params[pi];
        auto* idp = dynamic_cast<juce::AudioProcessorParameterWithID*>(p);
        const std::string id = idp ? idp->paramID.toStdString() : ("#" + std::to_string(pi));
        for (float extreme : { 0.0f, 1.0f })
        {
            h.setAllDefaults();
            p->setValueNotifyingHost(extreme);
            for (int i = 0; i < 12; ++i)
            {
                const auto r = h.run(256);
                if (! r.finite)
                {
                    fail("sweep " + id + "=" + std::to_string(extreme) + ": non-finite output");
                    break;
                }
            }
            if (h.windowLevel() < 1.0e-9 && ! h.silenceExplainableByParams())
            {
                investigate(h, ("sweep " + id + "=" + std::to_string(extreme)).c_str());
            }
        }
    }

    // all params max simultaneously (mute engages -> explainable silence)
    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(1.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (! r.finite) { fail("all-params-max: non-finite output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && ! h.silenceExplainableByParams())
        investigate(h, "all-params-max");

    // all params min simultaneously (both osc vols -> 0, explainable)
    h.setAllDefaults();
    for (auto* p : h.params) p->setValueNotifyingHost(0.0f);
    for (int i = 0; i < 60; ++i)
    {
        const auto r = h.run(512);
        if (! r.finite) { fail("all-params-min: non-finite output"); break; }
    }
    if (h.windowLevel() < 1.0e-9 && ! h.silenceExplainableByParams())
        investigate(h, "all-params-min");

    // a realistic "playable" patch must be alive
    h.setProbe();
    h.setNorm("oa_wave", 0.0f);
    h.setNorm("ob_wave", 1.0f);
    h.setNorm("oa_sus", 0.8f);
    h.setNorm("ob_sus", 0.8f);
    h.setNorm("mc_filter", 0.55f);
    h.setNorm("sh_drive", 0.4f);
    h.setNorm("m_volume", 0.75f);
    for (int i = 0; i < 60; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("playable patch is dead");
    pass("param sweep");
}

void testLifecycle()
{
    std::printf("[test] lifecycle churn: prepare/release/reset/state with audio\n");
    Host h;
    h.indexParams();
    h.setProbe();

    for (int round = 0; round < 30; ++round)
    {
        h.configure(44100.0, 128 + 64 * (round % 7), (round % 3) == 0 ? 1 : 2);
        for (int i = 0; i < 10; ++i)
        {
            const auto r = h.run(128);
            if (! r.finite) { fail("lifecycle: non-finite output"); return; }
        }
        if (h.windowLevel() < 1.0e-9)
        {
            investigate(h, "lifecycle");
            h.setProbe();
        }
        if (round % 3 == 0) h.proc.reset();
        if (round % 5 == 0) h.proc.releaseResources();
        if (round % 4 == 0)
        {
            juce::MemoryBlock st;
            h.proc.getStateInformation(st);
            h.proc.setStateInformation(st.getData(), (int) st.getSize());
        }
    }

    // host-style reconfigure
    h.proc.setPlayConfigDetails(2, 0, 44100.0, 512);
    h.proc.prepareToPlay(44100.0, 512);
    h.setProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("lifecycle: dead after setPlayConfigDetails");
    pass("lifecycle");
}

void testLayouts()
{
    std::printf("[test] layouts: mono/stereo, sample rates, block sizes\n");
    Host h;
    h.indexParams();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    const int blocks[] = { 16, 32, 64, 128, 256, 512, 1024, 2048 };

    for (double r : rates)
    {
        for (int channels : { 1, 2 })
        {
            h.configure(r, 256, channels);
            h.setProbe();
            for (int i = 0; i < 30; ++i)
            {
                const auto b = h.run(256);
                if (! b.finite) { fail("layout: non-finite at " + std::to_string(r)); break; }
            }
            if (h.windowLevel() < 1.0e-4)
                fail("dead at rate " + std::to_string(r) + " ch " + std::to_string(channels));
        }
    }

    h.configure(44100.0, 64);
    h.setProbe();
    for (int b : blocks)
    {
        for (int i = 0; i < 8; ++i)
        {
            const auto r = h.run(b);
            if (! r.finite) { fail("non-finite at block " + std::to_string(b)); break; }
        }
    }
    pass("layouts");
}

void testHostileLifecycle()
{
    std::printf("[test] hostile lifecycle: reset/process before prepare, nullptr state, odd block sizes\n");

    // Fresh processor, never prepared: reset/release/state must be safe, and
    // processBlock must emit silence rather than touch unprepared DSP state
    // (some hosts/scanners probe the plugin this way; FL included).
    PluginProcessor p;
    p.reset();
    p.releaseResources();
    p.setStateInformation(nullptr, 0);

    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    juce::AudioBuffer<float> buf(2, 512);
    buf.setSample(0, 0, 1.0f); // poison: guard must clear, not pass through
    p.processBlock(buf, midi);
    float peak = 0.0f;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch)
        for (int n = 0; n < buf.getNumSamples(); ++n)
            peak = std::max(peak, std::abs(buf.getSample(ch, n)));
    if (peak != 0.0f) fail("unprepared processBlock did not emit silence");

    juce::AudioBuffer<double> dbuf(2, 512);
    p.processBlock(dbuf, midi);
    if (dbuf.getSample(0, 0) != 0.0) fail("unprepared double processBlock did not emit silence");

    // prepare with a zero expected block size, then run a normal block
    p.prepareToPlay(44100.0, 0);
    juce::AudioBuffer<float> buf2(2, 512);
    p.processBlock(buf2, midi);
    bool finite = true;
    for (int ch = 0; ch < buf2.getNumChannels(); ++ch)
        for (int n = 0; n < buf2.getNumSamples(); ++n)
            finite = finite && std::isfinite(buf2.getSample(ch, n));
    if (! finite) fail("zero-maxBlock prepare: non-finite output");

    // block far larger than the prepared maximum (per-sample engine: must cope)
    p.prepareToPlay(44100.0, 64);
    juce::AudioBuffer<float> big(2, 8192);
    p.processBlock(big, midi);
    finite = true;
    for (int ch = 0; ch < big.getNumChannels(); ++ch)
        for (int n = 0; n < big.getNumSamples(); ++n)
            finite = finite && std::isfinite(big.getSample(ch, n));
    if (! finite) fail("oversized block: non-finite output");

    // release, then process again: silence, no crash
    p.releaseResources();
    juce::AudioBuffer<float> after(2, 256);
    p.processBlock(after, midi);
    if (after.getSample(0, 100) != 0.0f) fail("post-release processBlock did not emit silence");

    pass("hostile lifecycle");
}

void testHeadroomAndClamp()
{
    std::printf("[test] headroom: output stays inside [-2, 2] at extreme settings\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);

    // Loud patch: both oscs wide open, drive max, volume max, mute off.
    h.setProbe();
    h.setNorm("m_mute", 0.0f);
    h.setNorm("oa_vol", 1.0f);
    h.setNorm("ob_vol", 1.0f);
    h.setNorm("oa_sus", 1.0f);
    h.setNorm("ob_sus", 1.0f);
    h.setNorm("sh_drive", 1.0f);
    h.setNorm("sh_mix", 1.0f);
    h.setNorm("m_drive", 1.0f);
    h.setNorm("m_driveamt", 1.0f);
    h.setNorm("m_volume", 1.0f);
    h.setNorm("m_softclip", 1.0f);
    h.setNorm("fx_feedback", 1.0f);
    h.setNorm("fx_mix", 1.0f);

    double peak = 0.0;
    bool finite = true;
    for (int i = 0; i < 400; ++i)
    {
        const auto r = h.run(512);
        peak = std::max(peak, r.peak);
        if (! r.finite) { finite = false; break; }
    }
    if (! finite) { fail("headroom: non-finite output"); return; }
    if (peak > 2.0 + 1.0e-6)
        fail("headroom: peak " + std::to_string(peak) + " exceeds clamp 2.0");
    else
        pass("headroom peak " + std::to_string(peak));
}

void testHostWeirdness()
{
    std::printf("[test] host weirdness: BPM extremes, stopped clock, missing playhead\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setProbe();
    h.proc.setPlayHead(&h.playHead);

    // sync-locked LFO/echo at absurd tempo
    for (double bpm : { 20.0, 400.0, 999.0 })
    {
        h.playHead.bpm = bpm;
        h.playHead.ppq = 0.0;
        h.setNorm("ma_sync", 1.0f);
        h.setNorm("mc_sync", 1.0f);
        for (int i = 0; i < 80; ++i)
        {
            const auto r = h.run(512);
            if (! r.finite) { fail("weirdness: non-finite at bpm " + std::to_string(bpm)); break; }
        }
        if (h.windowLevel() < 1.0e-4)
            fail("dead at bpm " + std::to_string(bpm));
    }

    // transport stopped
    h.playHead.playing = false;
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("dead while transport stopped");
    h.playHead.playing = true;

    // ppq jumps backwards/forwards
    h.playHead.ppq = 100000.0;
    for (int i = 0; i < 20; ++i) h.run(512);
    h.playHead.ppq = -50.0;
    for (int i = 0; i < 20; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("dead after ppq jumps");

    // no playhead at all
    h.proc.setPlayHead(nullptr);
    h.setProbe();
    for (int i = 0; i < 40; ++i)
    {
        const auto r = h.run(512);
        if (! r.finite) { fail("non-finite without playhead"); break; }
    }
    if (h.windowLevel() < 1.0e-4) fail("dead without playhead");
    h.proc.setPlayHead(&h.playHead);

    pass("host weirdness");
}

void testLongRun()
{
    std::printf("[test] long run: 4000 blocks with notes + automation\n");
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setProbe();

    std::uniform_int_distribution<int> paramDist(0, (int) h.params.size() - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> blockDist(64, 1024);

    for (int i = 0; i < 4000; ++i)
    {
        if ((i % 16) == 0)
        {
            auto* p = h.params[(size_t) paramDist(rng)];
            p->setValueNotifyingHost(valDist(rng));
        }
        if ((i % 501) == 0)
        {
            juce::MemoryBlock st;
            h.proc.getStateInformation(st);
            h.proc.setStateInformation(st.getData(), (int) st.getSize());
        }
        const auto r = h.run(blockDist(rng));
        if (! r.finite)
        {
            fail("long run: non-finite at block " + std::to_string(i));
            return;
        }
    }
    h.setProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4) fail("long run: dead at end");
    pass("long run");
}

void testFuzz(const char* name, unsigned seed, int iterations)
{
    std::printf("[test] fuzz %s: %d iterations\n", name, iterations);
    rng.seed(seed);
    Host h;
    h.indexParams();
    h.configure(44100.0, 512);
    h.setProbe();

    const double rates[] = { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    std::uniform_int_distribution<int> blockDist(1, 1024);
    std::uniform_int_distribution<int> paramDist(0, (int) h.params.size() - 1);
    std::uniform_real_distribution<float> valDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> kDist(1, 5);
    std::uniform_int_distribution<int> eventDist(0, 99);
    std::uniform_int_distribution<int> noteDist(36, 84);
    int eventCountdown = 400;
    int sinceWindowCheck = 0;

    for (int it = 0; it < iterations; ++it)
    {
        const int n = blockDist(rng);
        const int k = kDist(rng);
        for (int j = 0; j < k; ++j)
        {
            auto* p = h.params[(size_t) paramDist(rng)];
            float v = valDist(rng);
            const int b = eventDist(rng);
            if (b < 20) v = 0.0f;
            else if (b < 40) v = 1.0f;
            p->setValueNotifyingHost(v);
            if (auto* w = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                recordEvent("it" + std::to_string(it) + " " + w->paramID.toStdString() +
                            "=" + std::to_string(v));
        }

        if (--eventCountdown <= 0)
        {
            eventCountdown = 200 + eventDist(rng) * 8;
            switch (eventDist(rng) % 7)
            {
                case 0: // state round trip (preset/state reload)
                {
                    juce::MemoryBlock state;
                    h.proc.getStateInformation(state);
                    h.proc.setStateInformation(state.getData(), (int) state.getSize());
                    recordEvent("it" + std::to_string(it) + " state-roundtrip");
                    break;
                }
                case 1:
                    h.proc.reset();
                    recordEvent("it" + std::to_string(it) + " reset");
                    break;
                case 2: // release + prepare (host stop/start)
                    h.proc.releaseResources();
                    h.proc.prepareToPlay(h.sr, h.maxBlock);
                    recordEvent("it" + std::to_string(it) + " release+prepare");
                    break;
                case 3: // sample rate / block size change
                {
                    const double newSr = rates[eventDist(rng) % 6];
                    const int newBlock = 64 << (eventDist(rng) % 4); // 64..512
                    h.configure(newSr, newBlock, (eventDist(rng) & 1) != 0 ? 1 : 2);
                    recordEvent("it" + std::to_string(it) + " configure sr=" +
                                std::to_string((int) newSr) + " blk=" +
                                std::to_string(newBlock));
                    break;
                }
                case 4: // occasional real note events instead of the probe
                    h.retrigger = ((eventDist(rng) & 1) != 0);
                    recordEvent("it" + std::to_string(it) +
                                (h.retrigger ? " retrigger=on" : " retrigger=off"));
                    break;
                case 5: // wild tempo (sync-locked LFOs)
                    h.playHead.bpm = 20.0 + (double) eventDist(rng) * 10.0;
                    h.proc.setPlayHead(&h.playHead);
                    recordEvent("it" + std::to_string(it) + " bpm=" +
                                std::to_string(h.playHead.bpm));
                    break;
                default:
                    break;
            }
        }

        const auto r = h.run(n);
        if (! r.finite)
        {
            investigate(h, ("fuzz non-finite @ it " + std::to_string(it)).c_str());
            h.setProbe();
            sinceWindowCheck = 0;
            continue;
        }

        sinceWindowCheck += n;
        if (sinceWindowCheck >= 512)
        {
            sinceWindowCheck = 0;
            if (h.windowLevel() < 1.0e-9 && ! h.silenceExplainableByParams())
            {
                investigate(h, ("fuzz silence @ it " + std::to_string(it)).c_str());
                h.setProbe();
            }
        }
    }

    // Final health check with the probe engaged: catches deaths hidden behind
    // silent parameter combinations during the fuzz.
    h.setProbe();
    for (int i = 0; i < 40; ++i) h.run(512);
    if (h.windowLevel() < 1.0e-4)
        investigate(h, (std::string("fuzz ") + name + " final probe").c_str());
}

} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("SKADI headless harness, rounds=%d\n", rounds);

    testMetadataAndIds();
    testSmoke();
    testParamSweep();
    testLifecycle();
    testHostileLifecycle();
    testLayouts();
    testHeadroomAndClamp();
    testHostWeirdness();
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
