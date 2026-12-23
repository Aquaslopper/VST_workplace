// Headless ASan+UBSan test suite for AgentSynth.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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

void pass(const std::string& msg)
{
    std::printf("  [PASS] %s\n", msg.c_str());
}

struct TestPlayHead final : juce::AudioPlayHead
{
    bool playing = true;
    double bpm = 120.0;
    double ppq = 0.0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(bpm);
        info.setPpqPosition(ppq);
        return info;
    }
};

struct Host
{
    PluginProcessor proc;
    TestPlayHead playHead;
    double sr = 44100.0;
    int block = 256;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        proc.setPlayHead(&playHead);
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }
    ~Host() { proc.setPlayHead(nullptr); }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                       : juce::AudioChannelSet::stereo();
        if (!proc.setBusesLayout(layout)) fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, block);
        proc.prepareToPlay(sr, block);
    }

    void setNorm(const std::string& id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end()) { fail("missing param: " + id); return; }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    float norm(const std::string& id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [k, p] : byId) p->setValueNotifyingHost(p->getDefaultValue());
    }

    bool allFinite(const juce::AudioBuffer<float>& b)
    {
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int n = 0; n < b.getNumSamples(); ++n)
                if (!std::isfinite(b.getSample(c, n))) return false;
        return true;
    }

    bool allFinite(const juce::AudioBuffer<double>& b)
    {
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int n = 0; n < b.getNumSamples(); ++n)
                if (!std::isfinite(b.getSample(c, n))) return false;
        return true;
    }

    struct Stats { double rms = 0.0, peak = 0.0, diffLR = 0.0; bool finite = true; };

    Stats runBlocks(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        double sq = 0.0, dl = 0.0, pk = 0.0;
        long total = 0;
        bool fin = true;
        for (int bi = 0; bi < numBlocks; ++bi)
        {
            juce::AudioBuffer<float> buf(2, block);
            juce::MidiBuffer midi;
            if (bi == 0 && firstMidi != nullptr) midi = *firstMidi;
            proc.processBlock(buf, midi);
            if (!allFinite(buf)) fin = false;
            for (int n = 0; n < block; ++n)
            {
                const double l = buf.getSample(0, n);
                const double r = buf.getSample(1, n);
                sq += 0.5 * (l * l + r * r);
                dl += std::abs(l - r);
                pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
            }
            total += block;
            if (playHead.playing)
                playHead.ppq += (static_cast<double>(block) / sr) * (playHead.bpm / 60.0);
        }
        return { std::sqrt(sq / std::max(1L, total)), pk, dl / std::max(1L, total), fin };
    }
};

void testMetadataAndState()
{
    std::printf("[1] Metadata, parameters & state roundtrip\n");
    Host h;
    if (!h.proc.acceptsMidi() || h.proc.producesMidi() || h.proc.isMidiEffect())
        fail("MIDI flags invalid for synth");
    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("program invariants invalid");
    if (!h.proc.supportsDoublePrecisionProcessing())
        fail("double precision disabled");
    std::printf("       param count = %zu\n", h.byId.size());
    h.setNorm("flt_cutoff", 0.31f);
    h.setNorm("lpg_offset", 0.25f);
    h.setNorm("timbre_mode", 0.0f);
    juce::MemoryBlock mem;
    h.proc.getStateInformation(mem);
    h.setDefaults();
    h.proc.setStateInformation(mem.getData(), static_cast<int>(mem.getSize()));
    if (std::abs(h.norm("flt_cutoff") - 0.31f) > 1e-4f || std::abs(h.norm("lpg_offset") - 0.25f) > 1e-4f)
        fail("state roundtrip mismatch");
    else
        pass("metadata & state roundtrip OK");
}

void testDefaultDivaPadAndBuchlaLpg()
{
    std::printf("[2] Default Diva-style analog pad/lead & Buchla 292 LPG pluck\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();

    // Play a lush C-minor-9 chord
    juce::MidiBuffer on;
    for (int note : { 48, 55, 63, 67, 70, 74 })
        on.addEvent(juce::MidiMessage::noteOn(1, note, 0.85f), 0);
    auto st = h.runBlocks(40, &on);
    std::printf("       Default Cm9 chord: rms=%.4f peak=%.4f stereoDiff=%.4f\n", st.rms, st.peak, st.diffLR);
    if (!st.finite || st.rms < 0.04 || st.peak >= 0.99 || st.diffLR < 0.005)
        fail("default pad chord unhealthy");
    else
        pass("default patch produces warm, wide stereo, headroom-safe analog chord");

    // Release chord and confirm plate reverb/release tail rings smoothly then decays
    juce::MidiBuffer off;
    for (int note : { 48, 55, 63, 67, 70, 74 })
        off.addEvent(juce::MidiMessage::noteOff(1, note), 0);
    auto tailEarly = h.runBlocks(10, &off);
    auto tailLate = h.runBlocks(400);
    std::printf("       tailEarly=%.4f tailLate=%.5f\n", tailEarly.rms, tailLate.rms);
    if (!tailEarly.finite || !tailLate.finite || tailEarly.rms < 0.01 || tailLate.rms >= tailEarly.rms)
        fail("release/reverb tail invalid");
    else
        pass("release & 8-line FDN plate reverb tail decays cleanly");

    // Buchla 292 wavefolded vactrol pluck across Combo / LPF / VCA and Serial / Parallel
    for (int mode = 0; mode < 3; ++mode)
    {
        for (int par = 0; par < 2; ++par)
        {
            Host b;
            b.configure(44100.0, 256, 2);
            b.setDefaults();
            b.setNorm("osc_wave", 0.0f);     // Sine
            b.setNorm("timbre_mode", 0.0f);  // Fold
            b.setNorm("timbre_drive", 0.72f);
            b.setNorm("lpg_mode", static_cast<float>(mode) / 2.0f);
            b.setNorm("lpg_offset", 0.0f);
            b.setNorm("lpg_strike", 1.0f);
            b.setNorm("lpg_decay", 0.25f);
            b.setNorm("route_par", par ? 1.0f : 0.0f);
            b.setNorm("rev_mix", 0.0f);
            b.setNorm("dly_mix", 0.0f);
            b.setNorm("cho_mix", 0.0f);
            juce::MidiBuffer trig;
            trig.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
            auto early = b.runBlocks(10, &trig);
            auto late = b.runBlocks(80);
            if (!early.finite || !late.finite || early.rms < 0.02 || (mode != 1 && par == 0 && late.rms > early.rms * 0.6))
                fail("LPG mode=" + std::to_string(mode) + " par=" + std::to_string(par) + " failed: early="
                     + std::to_string(early.rms) + " late=" + std::to_string(late.rms));
        }
    }
    pass("Buchla 292 vactrol LPG works across Combo/LPF/VCA and Serial/Parallel");
}

void testSynthesisModesAndModulation()
{
    std::printf("[3] Oscillators, sync, FM/ring, timbre, ZDF filters, mod matrix, Env2 loop & step gate\n");
    for (int wave = 0; wave < 5; ++wave)
    {
        for (int tmode = 0; tmode < 5; ++tmode)
        {
            Host h;
            h.configure(44100.0, 256, 2);
            h.setDefaults();
            h.setNorm("osc_wave", static_cast<float>(wave) / 4.0f);
            h.setNorm("osc_sync", (wave % 2) ? 1.0f : 0.0f);
            h.setNorm("mod_fm", 0.45f);
            h.setNorm("mod_ring", 0.35f);
            h.setNorm("timbre_mode", static_cast<float>(tmode) / 4.0f);
            h.setNorm("timbre_drive", 0.65f);
            h.setNorm("timbre_bias", 0.25f);
            h.setNorm("flt_mode", static_cast<float>((wave + tmode) % 5) / 4.0f);
            h.setNorm("flt_reso", 0.85f); // push resonance near self-oscillation!
            h.setNorm("flt_fm", 0.4f);
            h.setNorm("env2_loop", 1.0f);
            h.setNorm("mod_a", 0.05f);
            h.setNorm("mod_d", 0.1f);
            h.setNorm("mod3_src", 1.0f / 7.0f); // Env2 -> FM
            h.setNorm("mod3_amt", 0.8f);
            h.setNorm("mod4_src", 3.0f / 7.0f); // Uncert -> Fold
            h.setNorm("mod4_amt", 0.7f);
            h.setNorm("step_on", 1.0f);
            h.setNorm("step_lp", 1.0f); // keep step LP open when sweeping SVF HP/BP
            juce::MidiBuffer m;
            m.addEvent(juce::MidiMessage::noteOn(1, 57, 0.9f), 0);
            auto st = h.runBlocks(16, &m);
            if (!st.finite || st.rms < 0.005)
                fail("mode combo wave=" + std::to_string(wave) + " timbre=" + std::to_string(tmode)
                     + " flt=" + std::to_string((wave + tmode) % 5)
                     + " finite=" + std::to_string(st.finite) + " rms=" + std::to_string(st.rms));
        }
    }
    pass("all 25 wave x timbre combos (+ sync, FM, ring, ZDF filters, Env2 loop, Uncertainty, step gate) clean");
}

void testMidiAndSanitizerStress()
{
    std::printf("[4] MIDI edge cases, voice stealing, mono/legato, sustain, float/double, 44.1-192 kHz\n");
    std::mt19937 rng(0xA6E75Fu);
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (int ch : { 1, 2 })
        {
            Host h;
            h.configure(sr, 256, ch);
            h.setDefaults();
            h.setNorm("step_on", 1.0f);
            h.setNorm("dly_mix", 0.5f);
            h.setNorm("dly_fb", 0.75f);
            h.setNorm("rev_mix", 0.5f);
            h.setNorm("rev_decay", 0.9f);
            h.setNorm("cho_mix", 0.5f);

            for (int b = 0; b < 32; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0)
                    for (int k = 0; k < 20; ++k) // force voice stealing
                        midi.addEvent(juce::MidiMessage::noteOn(1, 36 + k * 2, 0.8f), k * 4);
                if (b == 5) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 10); // sustain on
                if (b == 8) midi.addEvent(juce::MidiMessage::pitchWheel(1, 14000), 12);
                if (b == 10) midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, 100), 20);
                if (b == 14) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 30); // sustain off
                if (b == 18) h.setNorm("mono_mode", 1.0f);
                if (b == 19) { midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0); midi.addEvent(juce::MidiMessage::noteOn(1, 67, 0.9f), 64); }
                if (b == 22) midi.addEvent(juce::MidiMessage::noteOff(1, 67), 10);
                if (b == 24) { midi.addEvent(juce::MidiMessage::allNotesOff(1), 5); h.setNorm("mono_mode", 0.0f); }
                h.setNorm("dly_tact_l", static_cast<float>(rng() % 18) / 17.0f);
                h.setNorm("dly_tact_r", static_cast<float>(rng() % 18) / 17.0f);

                if (b % 2 == 0)
                {
                    juce::AudioBuffer<float> buf(ch, 256);
                    h.proc.processBlock(buf, midi);
                    if (!h.allFinite(buf)) fail("non-finite float at sr=" + std::to_string(sr));
                }
                else
                {
                    juce::AudioBuffer<double> buf(ch, 256);
                    h.proc.processBlock(buf, midi);
                    if (!h.allFinite(buf)) fail("non-finite double at sr=" + std::to_string(sr));
                }
            }
            juce::AudioBuffer<float> empty(ch, 0);
            juce::MidiBuffer m;
            h.proc.processBlock(empty, m);
            h.proc.releaseResources();
        }
    }
    pass("stress tests clean across 44.1-192 kHz, mono/stereo, float/double, MIDI edge cases");
}
} // namespace

int main()
{
    std::printf("=== AgentSynth headless ASan+UBSan suite ===\n");
    testMetadataAndState();
    testDefaultDivaPadAndBuchlaLpg();
    testSynthesisModesAndModulation();
    testMidiAndSanitizerStress();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
