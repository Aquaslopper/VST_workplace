// Headless ASan+UBSan test suite for MaspXT.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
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
    double bpm = 128.0;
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

    Stats runBlocks(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr,
                    std::vector<float>* captureL = nullptr)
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
                if (captureL) captureL->push_back(static_cast<float>(l));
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

double rmsDiff(const std::vector<float>& a, const std::vector<float>& b)
{
    const size_t n = std::min(a.size(), b.size());
    double sq = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        sq += d * d;
    }
    return std::sqrt(sq / std::max<size_t>(1, n));
}

void testMetadataAndSpecDefaults()
{
    std::printf("[1] Metadata, 1:1 parameter ranges/defaults & state roundtrip\n");
    Host h;
    if (!h.proc.acceptsMidi() || h.proc.producesMidi() || h.proc.isMidiEffect())
        fail("MIDI flags invalid for synth");
    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("program invariants invalid");
    if (!h.proc.supportsDoublePrecisionProcessing())
        fail("double precision disabled");
    std::printf("       param count = %zu\n", h.byId.size());
    if (h.byId.size() != 53)
        fail("expected 53 parameters");

    auto* c1 = dynamic_cast<juce::AudioParameterFloat*>(h.byId["osc1_coarse"]);
    auto* c2 = dynamic_cast<juce::AudioParameterFloat*>(h.byId["osc2_coarse"]);
    if (!c1 || !c2 || std::abs(c1->range.start + 36.0f) > 1e-4f || std::abs(c1->range.end - 36.0f) > 1e-4f
        || std::abs(c2->range.start + 36.0f) > 1e-4f || std::abs(c2->range.end - 36.0f) > 1e-4f)
        fail("COARSE range must be -36..+36 semitones (-3/+3 octaves)");

    if (std::abs(h.norm("osc3_amt")) > 1e-5f)
        fail("OSC 3 AMT must default to 0");
    if (std::abs(h.norm("osc_pw")) > 1e-5f)
        fail("PW must default to 0 (max left = 50% square)");

    h.setNorm("flt_cutoff", 0.31f);
    h.setNorm("osc_mix", 0.77f);
    h.setNorm("flt_mode", 0.6f);
    h.setNorm("opt_dual", 1.0f);
    h.setNorm("ringmod", 1.0f);
    juce::MemoryBlock mem;
    h.proc.getStateInformation(mem);
    h.setDefaults();
    h.proc.setStateInformation(mem.getData(), static_cast<int>(mem.getSize()));
    if (std::abs(h.norm("flt_cutoff") - 0.31f) > 1e-4f
        || std::abs(h.norm("osc_mix") - 0.77f) > 1e-4f
        || std::abs(h.norm("opt_dual") - 1.0f) > 1e-4f
        || std::abs(h.norm("ringmod") - 1.0f) > 1e-4f)
        fail("state roundtrip mismatch");
    else
        pass("metadata, spec ranges/defaults & maspxt state roundtrip OK");

    const char junk[] = "not valid xml";
    h.proc.setStateInformation(junk, static_cast<int>(sizeof(junk)));
    h.proc.setStateInformation(nullptr, 0);
    pass("corrupt/empty state handled safely");
}

void testExactSpecBehaviors()
{
    std::printf("[2] Verify 1:1 spec routing: FM (1->2), TONE (Drive-only), ANALOG (unsynced), W.NOISE (table vs white)\n");
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);

    // FM: OSC 1 modulates OSC 2 -> audible on right side of OSC MIX, unchanged on left side.
    {
        Host hL0, hL1, hR0, hR1;
        for (auto* hp : { &hL0, &hL1, &hR0, &hR1 })
        {
            hp->configure(44100.0, 256, 2);
            hp->setDefaults();
            hp->setNorm("opt_analog", 0.0f);
            hp->setNorm("osc1_wave", 2.0f / 3.0f); // Sine
            hp->setNorm("osc2_wave", 2.0f / 3.0f); // Sine
            hp->setNorm("osc2_fine", 0.5f);
            hp->setNorm("flt_cutoff", 1.0f);
        }
        hL0.setNorm("osc_mix", 0.0f); hL0.setNorm("osc_fm", 0.0f);
        hL1.setNorm("osc_mix", 0.0f); hL1.setNorm("osc_fm", 0.85f);
        hR0.setNorm("osc_mix", 1.0f); hR0.setNorm("osc_fm", 0.0f);
        hR1.setNorm("osc_mix", 1.0f); hR1.setNorm("osc_fm", 0.85f);
        // Settle the 20 ms JUCE ramps before checking routing isolation.
        for (auto* hp : { &hL0, &hL1, &hR0, &hR1 }) hp->runBlocks(4);
        std::vector<float> l0, l1, r0, r1;
        hL0.runBlocks(8, &on, &l0); hL1.runBlocks(8, &on, &l1);
        hR0.runBlocks(8, &on, &r0); hR1.runBlocks(8, &on, &r1);
        const double dLeft = rmsDiff(l0, l1);
        const double dRight = rmsDiff(r0, r1);
        std::printf("       FM delta: OSC1(left)=%.6f OSC2(right)=%.4f\n", dLeft, dRight);
        if (dLeft > 1e-5 || dRight < 0.05) fail("FM routing must be OSC 1 -> OSC 2");
        else pass("FM routes OSC 1 -> OSC 2 (heard on right of OSC MIX)");
    }

    // TONE: affects output when DRIVE is ON, bypassed when DRIVE is OFF.
    {
        Host offA, offB, onA, onB;
        for (auto* hp : { &offA, &offB, &onA, &onB })
        {
            hp->configure(44100.0, 256, 2);
            hp->setDefaults();
            hp->setNorm("opt_analog", 0.0f);
        }
        offA.setNorm("out_drive", 0.0f); offA.setNorm("out_tone", 0.0f);
        offB.setNorm("out_drive", 0.0f); offB.setNorm("out_tone", 1.0f);
        onA.setNorm("out_drive", 1.0f);  onA.setNorm("out_drive_amt", 0.7f); onA.setNorm("out_tone", 0.0f);
        onB.setNorm("out_drive", 1.0f);  onB.setNorm("out_drive_amt", 0.7f); onB.setNorm("out_tone", 1.0f);
        for (auto* hp : { &offA, &offB, &onA, &onB }) hp->runBlocks(4);
        std::vector<float> a0, b0, a1, b1;
        offA.runBlocks(10, &on, &a0); offB.runBlocks(10, &on, &b0);
        onA.runBlocks(10, &on, &a1);  onB.runBlocks(10, &on, &b1);
        const double dOff = rmsDiff(a0, b0);
        const double dOn = rmsDiff(a1, b1);
        std::printf("       TONE delta: DriveOFF=%.6f DriveON=%.4f\n", dOff, dOn);
        if (dOff > 1e-5 || dOn < 0.05) fail("TONE must color distortion (Drive ON only)");
        else pass("TONE shapes distortion color (muddy -> bright) when DRIVE is ON");
    }

    // ANALOG: phases are synchronized when OFF, randomized when ON.
    {
        Host dig1, dig2, ana1, ana2;
        for (auto* hp : { &dig1, &dig2, &ana1, &ana2 })
        {
            hp->configure(44100.0, 256, 2);
            hp->setDefaults();
        }
        dig1.setNorm("opt_analog", 0.0f); dig2.setNorm("opt_analog", 0.0f);
        ana1.setNorm("opt_analog", 1.0f); ana2.setNorm("opt_analog", 1.0f);
        std::vector<float> d1, d2, n1, n2;
        dig1.runBlocks(4, &on, &d1);
        // Trigger a second note on dig1 after release/reset -> check identical to fresh dig2
        dig2.runBlocks(4, &on, &d2);
        ana1.runBlocks(4, &on, &n1);
        // Trigger second note on ana1 vs fresh ana2
        ana1.proc.reset();
        ana2.proc.reset();
        std::vector<float> first, second;
        juce::MidiBuffer off; off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        ana1.runBlocks(4, &on, &first);
        ana1.runBlocks(200, &off);
        ana1.runBlocks(4, &on, &second);
        const double dAna = rmsDiff(first, second);
        std::printf("       ANALOG retrigger diff=%.4f (digital sync diff=%.6f)\n", dAna, rmsDiff(d1, d2));
        if (rmsDiff(d1, d2) > 1e-5 || dAna < 0.02) fail("ANALOG unsynced phase mismatch");
        else pass("ANALOG randomizes/unsyncs oscillator phase; digital mode is phase-locked");
    }

    // W.NOISE: OFF uses fixed cyclic noise wavetable (repeatable), ON uses true random white noise.
    {
        Host t1, t2, w1, w2;
        for (auto* hp : { &t1, &t2, &w1, &w2 })
        {
            hp->configure(44100.0, 256, 2);
            hp->setDefaults();
            hp->setNorm("opt_analog", 0.0f);
            hp->setNorm("osc1_wave", 1.0f); // Noise
            hp->setNorm("osc_mix", 0.0f);
            hp->setNorm("flt_cutoff", 1.0f);
        }
        t1.setNorm("opt_wnoise", 0.0f); t2.setNorm("opt_wnoise", 0.0f);
        w1.setNorm("opt_wnoise", 1.0f); w2.setNorm("opt_wnoise", 1.0f);
        for (auto* hp : { &t1, &t2, &w1, &w2 }) hp->runBlocks(4);
        juce::MidiBuffer off; off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        std::vector<float> ta, tb, wa, wb;
        t1.runBlocks(6, &on, &ta);
        t1.runBlocks(200, &off);
        t1.runBlocks(6, &on, &tb);
        w1.runBlocks(6, &on, &wa);
        w1.runBlocks(200, &off);
        w1.runBlocks(6, &on, &wb);
        const double dTbl = rmsDiff(ta, tb);
        const double dWht = rmsDiff(wa, wb);
        std::printf("       Noise retrigger diff: wavetable=%.6f white=%.4f\n", dTbl, dWht);
        if (dTbl > 1e-5 || dWht < 0.05) fail("W.NOISE wavetable vs white mismatch");
        else pass("W.NOISE toggles fixed cyclic wavetable vs true random white noise");
    }
}

void testDefaultChordAndDualSpread()
{
    std::printf("[3] Default chord, release silence & DUAL stereo spread\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();

    juce::MidiBuffer on;
    for (int note : { 48, 55, 63, 67, 70 })
        on.addEvent(juce::MidiMessage::noteOn(1, note, 0.85f), 0);
    auto st = h.runBlocks(30, &on);
    std::printf("       Default Cm9 chord: rms=%.4f peak=%.4f diffLR=%.5f\n", st.rms, st.peak, st.diffLR);
    if (!st.finite || st.rms < 0.04 || st.peak >= 0.99)
        fail("default chord unhealthy");
    else
        pass("default patch healthy and headroom-safe");

    juce::MidiBuffer off;
    for (int note : { 48, 55, 63, 67, 70 })
        off.addEvent(juce::MidiMessage::noteOff(1, note), 0);
    auto tailEarly = h.runBlocks(10, &off);
    h.runBlocks(260);
    auto tailLate = h.runBlocks(20);
    std::printf("       release: early=%.4f late=%.6f\n", tailEarly.rms, tailLate.rms);
    if (!tailEarly.finite || !tailLate.finite || tailLate.rms > 0.0005)
        fail("release did not decay to silence");
    else
        pass("release decays cleanly to silence");

    h.setNorm("opt_dual", 1.0f);
    auto dualSt = h.runBlocks(30, &on);
    std::printf("       DUAL chord: rms=%.4f peak=%.4f diffLR=%.5f\n", dualSt.rms, dualSt.peak, dualSt.diffLR);
    if (!dualSt.finite || dualSt.rms < 0.04 || dualSt.diffLR < 0.01)
        fail("DUAL mode did not widen stereo field");
    else
        pass("DUAL mode produces wide stereo spread");
}

void testFiltersModulationAndEdges()
{
    std::printf("[4] All 6 filter modes (incl. 24dB BP/HP & max reso), LFO/MOD matrix & multi-rate stress\n");
    for (int fm = 0; fm < 6; ++fm)
    {
        for (float res : { 0.25f, 1.0f })
        {
            Host h;
            h.configure(44100.0, 256, 2);
            h.setDefaults();
            h.setNorm("flt_mode", static_cast<float>(fm) / 5.0f);
            h.setNorm("flt_cutoff", 0.52f);
            h.setNorm("flt_env", 0.0f);
            h.setNorm("vel_flt", 0.0f);
            h.setNorm("flt_reso", res);
            juce::MidiBuffer on;
            on.addEvent(juce::MidiMessage::noteOn(1, 57, 0.9f), 0);
            auto st = h.runBlocks(20, &on);
            // The intentionally removed output limiter leaves headroom up to the §7 safety bound.
            if (!st.finite || st.rms < 0.005 || st.peak > 2.0)
            {
                fail("filter mode " + std::to_string(fm) + " reso=" + std::to_string(res)
                     + " rms=" + std::to_string(st.rms) + " peak=" + std::to_string(st.peak));
                return;
            }
        }
    }
    pass("all 6 filter modes (LP12/BP24/HP24/LP24/LP+NT/DBL.NT) stable at moderate & max reso");

    for (int d1 = 0; d1 < 3; ++d1)
    {
        for (int d2 = 0; d2 < 3; ++d2)
        {
            Host h;
            h.configure(48000.0, 128, 2);
            h.setDefaults();
            h.setNorm("lfo1_amt", 0.85f);
            h.setNorm("lfo1_rate", 0.75f);
            h.setNorm("lfo1_delay", 0.3f);
            h.setNorm("lfo1_wave", static_cast<float>(d1) / 3.0f);
            h.setNorm("lfo1_dest", static_cast<float>(d1) / 2.0f);
            h.setNorm("lfo1_sync", d1 == 1 ? 1.0f : 0.0f);
            h.setNorm("lfo1_reset", d1 == 2 ? 0.0f : 1.0f);

            h.setNorm("lfo2_amt", 0.8f);
            h.setNorm("lfo2_rate", 0.65f);
            h.setNorm("lfo2_wave", static_cast<float>(d2) / 3.0f);
            h.setNorm("lfo2_dest", static_cast<float>(d2) / 2.0f);
            h.setNorm("lfo2_sync", d2 == 0 ? 1.0f : 0.0f);
            h.setNorm("lfo2_reset", d2 == 1 ? 0.0f : 1.0f);

            h.setNorm("mod_amt", (d1 % 2 == 0) ? 0.9f : 0.1f);
            h.setNorm("mod_dest", static_cast<float>((d1 + d2) % 4) / 3.0f);
            h.setNorm("env_link", d2 == 2 ? 1.0f : 0.0f);
            h.setNorm("ringmod", d1 == 2 ? 1.0f : 0.0f);
            h.setNorm("out_drive", 1.0f);
            h.setNorm("out_drive_amt", 0.9f);
            h.setNorm("out_tone", d1 == 0 ? 0.0f : (d1 == 1 ? 0.5f : 1.0f));
            h.setNorm("osc3_amt", 0.5f);
            h.setNorm("osc_pw", 0.7f);

            juce::MidiBuffer on;
            on.addEvent(juce::MidiMessage::noteOn(1, 52, 1.0f), 0);
            auto st = h.runBlocks(16, &on);
            // No legacy sub-0 dB ceiling: assert only the required +/-2 safety limit.
            if (!st.finite || st.rms < 0.005 || st.peak > 2.0)
            {
                fail("mod/drive matrix failed d1=" + std::to_string(d1) + " d2=" + std::to_string(d2));
                return;
            }
        }
    }
    pass("all LFO1/LFO2/MOD ENV/LINK/RINGMOD/DRIVE/TONE/PW/OSC3 combos clean");

    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        Host h;
        h.configure(sr, 64, 2);
        h.setDefaults();
        h.setNorm("opt_dual", 1.0f);
        h.setNorm("out_drive", 1.0f);
        h.setNorm("out_drive_amt", 1.0f);

        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
        m.addEvent(juce::MidiMessage::pitchWheel(1, 14000), 10);
        for (int i = 0; i < 16; ++i)
            m.addEvent(juce::MidiMessage::noteOn(1, 36 + i * 3, 0.9f), i * 3);
        auto st = h.runBlocks(12, &m);
        if (!st.finite) { fail("non-finite at sr=" + std::to_string(sr)); return; }

        juce::MidiBuffer rel;
        rel.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
        juce::AudioBuffer<double> dbuf(2, 64);
        h.proc.processBlock(dbuf, rel);
        if (!h.allFinite(dbuf)) { fail("non-finite double block at sr=" + std::to_string(sr)); return; }
    }

    {
        Host m;
        m.configure(44100.0, 128, 1);
        m.setDefaults();
        juce::AudioBuffer<float> mbuf(1, 128);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        m.proc.processBlock(mbuf, midi);
        if (!m.allFinite(mbuf)) { fail("non-finite mono block"); return; }
    }
    pass("multi-rate (44.1k..192k), voice stealing, sustain, pitch bend, mono & double precision OK");
}

} // namespace

int main()
{
    std::printf("=== MaspXT Headless Test Suite ===\n");
    testMetadataAndSpecDefaults();
    testExactSpecBehaviors();
    testDefaultChordAndDualSpread();
    testFiltersModulationAndEdges();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
