// Headless ASan+UBSan suite for CrimsonDemon.
//
// Drives the real PluginProcessor like a VST3 host: MIDI note/chord input,
// parameter endpoints, state save/load, sample-rate / block / layout churn,
// float and double precision, hostile input and long extreme renders.

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <string>

namespace
{
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void pass(const std::string& msg) { std::printf("  [PASS] %s\n", msg.c_str()); }
void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

// The parameter record from design/CrimsonDemon.md. Every default and every
// skew centre asserted here is transcribed from that note; the suite is what
// proves the code matches the record (docs/parameter-rules.md §9).
struct RecordRow
{
    const char* id;
    float defaultValue;
    float centre;      // raw value at normalised 0.5, or 0 if the range is linear
    float centreTol;   // relative tolerance on the centre
};

const RecordRow kRecord[] = {
    { "osc1_wave",    0.0f,    0.0f,   0.0f },
    { "osc1_semi",    0.0f,    0.0f,   0.0f },
    { "osc1_level",   0.65f,   0.0f,   0.0f },
    { "osc2_wave",    0.0f,    0.0f,   0.0f },
    { "osc2_semi",    0.0f,    0.0f,   0.0f },
    { "osc2_fine",    0.0f,    0.0f,   0.0f },
    { "osc2_level",   0.55f,   0.0f,   0.0f },
    { "detonate",     0.15f,   0.0f,   0.0f },
    { "flt_cutoff",   1200.0f, 1200.0f, 0.01f },
    { "flt_reso",     0.71f,   0.0f,   0.0f },
    { "flt_keytrk",   0.35f,   0.0f,   0.0f },
    { "flt_env",      0.25f,   0.0f,   0.0f },
    { "cho_rate",     0.8f,    0.8f,   0.01f },
    { "cho_depth",    0.25f,   0.0f,   0.0f },
    { "cho_mix",      0.30f,   0.0f,   0.0f },
    { "env_att",      8.0f,    8.0f,   0.01f },
    { "env_dec",      160.0f,  160.0f, 0.01f },
    { "env_sus",      0.70f,   0.0f,   0.0f },
    { "env_rel",      90.0f,   90.0f,  0.01f },
    { "glide",        0.0f,    45.0f,  0.01f },
    { "volume",       0.0f,    0.0f,   0.0f },
};

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int block = 256;
    std::map<std::string, juce::AudioProcessorParameterWithID*> byId;

    Host()
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = id;
    }

    void configure(double sampleRate, int blockSize, int channels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(false, 0) = channels == 1 ? juce::AudioChannelSet::mono()
                                                       : juce::AudioChannelSet::stereo();
        if (!proc.setBusesLayout(layout))
            fail("setBusesLayout failed");
        proc.setRateAndBufferSizeDetails(sr, block);
        proc.prepareToPlay(sr, block);
    }

    void setNorm(const std::string& id, float v)
    {
        auto it = byId.find(id);
        if (it == byId.end())
        {
            fail("missing param: " + id);
            return;
        }
        it->second->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    float norm(const std::string& id) const
    {
        auto it = byId.find(id);
        return it == byId.end() ? -1.0f : it->second->getValue();
    }

    // Real (non-normalised) value of a float parameter, through the JUCE API the
    // DSP itself uses (`AudioParameterFloat::get()`).
    float value(const std::string& id) const
    {
        auto it = byId.find(id);
        if (it == byId.end()) return -1.0f;
        if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(it->second)) return f->get();
        return it->second->getValue();
    }

    void setDefaults()
    {
        for (auto& [id, p] : byId)
            p->setValueNotifyingHost(p->getDefaultValue());
    }

    void setAll(float v)
    {
        for (auto& [id, p] : byId)
            p->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, v));
    }

    struct Stats
    {
        double rms = 0.0;
        double peak = 0.0;
        double dc = 0.0;
        double diffLR = 0.0;
        bool finite = true;
    };

    template <typename T>
    bool allFinite(const juce::AudioBuffer<T>& b)
    {
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int n = 0; n < b.getNumSamples(); ++n)
                if (!std::isfinite(b.getSample(c, n)))
                    return false;
        return true;
    }

    template <typename T>
    Stats runT(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        const int outCh = std::max(1, proc.getChannelCountOfBus(false, 0));
        double sq = 0.0, pk = 0.0, dc = 0.0, dl = 0.0;
        long total = 0;
        bool fin = true;

        for (int bi = 0; bi < numBlocks; ++bi)
        {
            juce::AudioBuffer<T> buf(outCh, block);
            buf.clear();

            juce::MidiBuffer midi;
            if (bi == 0 && firstMidi != nullptr)
                midi = *firstMidi;

            proc.processBlock(buf, midi);
            if (!allFinite(buf))
                fin = false;

            for (int n = 0; n < block; ++n)
            {
                const double l = buf.getSample(0, n);
                const double r = (outCh > 1) ? buf.getSample(1, n) : l;
                sq += 0.5 * (l * l + r * r);
                pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
                dc += 0.5 * (l + r);
                dl += std::abs(l - r);
            }
            total += block;
        }

        Stats s;
        s.rms = std::sqrt(sq / std::max(1L, total));
        s.peak = pk;
        s.dc = dc / std::max(1L, total);
        s.diffLR = dl / std::max(1L, total);
        s.finite = fin;
        return s;
    }

    Stats run(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        return runT<float>(numBlocks, firstMidi);
    }

    Stats runDouble(int numBlocks, const juce::MidiBuffer* firstMidi = nullptr)
    {
        return runT<double>(numBlocks, firstMidi);
    }
};

void testMetadataAndState()
{
    std::printf("[1] metadata & state roundtrip\n");
    Host h;

    if (!h.proc.acceptsMidi()) fail("acceptsMidi should be true");
    if (h.proc.producesMidi()) fail("producesMidi should be false");
    if (h.proc.isMidiEffect()) fail("isMidiEffect should be false");
    if (!h.proc.hasEditor()) fail("hasEditor should be true");
    if (h.proc.getNumPrograms() != 1 || h.proc.getProgramName(0) != "Default")
        fail("program invariants invalid");
    if (!h.proc.supportsDoublePrecisionProcessing()) fail("double precision disabled");
    if (std::abs(h.proc.getTailLengthSeconds() - 6.0) > 1.0e-6) fail("unexpected tail length");
    if (h.byId.size() != 21) fail("expected 21 parameters, got " + std::to_string(h.byId.size()));

    h.setNorm("flt_cutoff", 0.31f);
    h.setNorm("osc1_wave", 1.0f);
    h.setNorm("detonate", 0.5f);
    juce::MemoryBlock mem;
    h.proc.getStateInformation(mem);
    h.setDefaults();
    h.proc.setStateInformation(mem.getData(), static_cast<int>(mem.getSize()));

    if (std::abs(h.norm("flt_cutoff") - 0.31f) > 1.0e-4f) fail("state roundtrip flt_cutoff");
    if (std::abs(h.norm("osc1_wave") - 1.0f) > 1.0e-4f) fail("state roundtrip osc1_wave");
    if (std::abs(h.norm("detonate") - 0.5f) > 1.0e-4f) fail("state roundtrip detonate");

    pass("metadata & state roundtrip OK");
}

// docs/parameter-rules.md §9: endpoints, default and skew centre verified
// against the record, and the text conversion round-trips.
void testParameterRecord()
{
    std::printf("[1b] parameter record vs design note\n");
    Host h;

    for (const auto& row : kRecord)
    {
        auto it = h.byId.find(row.id);
        if (it == h.byId.end())
        {
            fail("record id not in plugin: " + std::string(row.id));
            continue;
        }

        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(it->second);
        if (ranged == nullptr)
        {
            fail("not a RangedAudioParameter: " + std::string(row.id));
            continue;
        }

        const auto& range = ranged->getNormalisableRange();
        const float start = range.start;
        const float end = range.end;

        // Endpoints must map to exactly 0 and 1.
        if (std::abs(range.convertTo0to1(start)) > 1.0e-6f)
            fail(row.id + std::string(": start does not map to 0"));
        if (std::abs(range.convertTo0to1(end) - 1.0f) > 1.0e-6f)
            fail(row.id + std::string(": end does not map to 1"));

        // Default must be inside the range and equal to the record. JUCE's
        // getDefaultValue() is normalised, so denormalise before comparing.
        const float def = range.convertFrom0to1(ranged->getDefaultValue());
        if (def < start || def > end)
            fail(row.id + std::string(": default outside range"));
        if (std::abs(def - row.defaultValue) > 1.0e-4f * std::max(1.0f, std::abs(row.defaultValue)))
            fail(row.id + std::string(": default ") + std::to_string(def)
                 + " != record " + std::to_string(row.defaultValue));

        // Skew centre: strictly interior and equal to the recorded value.
        if (row.centre != 0.0f || row.centreTol != 0.0f)
        {
            const float centre = range.convertFrom0to1(0.5f);
            if (centre <= start || centre >= end)
                fail(row.id + std::string(": skew centre not interior"));
            const float tol = row.centreTol * std::max(1.0f, std::abs(row.centre));
            if (std::abs(centre - row.centre) > tol)
                fail(row.id + std::string(": centre ") + std::to_string(centre)
                     + " != record " + std::to_string(row.centre));
            std::printf("       %-11s centre %.3f (skew %.4f)\n",
                        row.id, centre, range.skew);
        }

        // Neutral points must be exact by branch/clamp, not by cancellation.
        if (std::strcmp(row.id, "detonate") == 0)
        {
            if (range.convertFrom0to1(0.0f) != 0.0f)
                fail("detonate 0 % is not exactly the dry signal");
        }

        // Display text must parse back to the same raw value.
        const float probe = row.defaultValue;
        const auto text = ranged->getText(range.convertTo0to1(probe), 0);
        const float back = ranged->getValueForText(text);
        if (std::abs(back - range.convertTo0to1(probe)) > 1.0e-4f)
            fail(row.id + std::string(": text round-trip failed (") + text.toStdString() + ")");
    }

    pass("parameter record matches the design note");
}

void testDefaultPatch()
{
    std::printf("[2] default patch health, stereo image, release decay\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();

    juce::MidiBuffer on;
    const int notes[] = { 48, 55, 63, 67, 70 };
    for (int n : notes)
        on.addEvent(juce::MidiMessage::noteOn(1, n, 0.85f), 0);

    const auto chord = h.run(40, &on);
    std::printf("       chord rms=%.4f peak=%.4f dc=%.5f diffLR=%.4f\n",
                chord.rms, chord.peak, chord.dc, chord.diffLR);

    if (!chord.finite) fail("default chord non-finite");
    if (chord.rms < 0.02) fail("default chord too quiet");
    if (chord.peak > 0.99) fail("default chord clips");
    if (chord.diffLR < 0.002) fail("default chord has no stereo image");
    if (std::abs(chord.dc) > 0.01) fail("default chord DC offset");

    juce::MidiBuffer off;
    for (int n : notes)
        off.addEvent(juce::MidiMessage::noteOff(1, n), 0);

    const auto early = h.run(10, &off);
    const auto late = h.run(600);
    std::printf("       tail early=%.5f late=%.6f\n", early.rms, late.rms);

    if (!early.finite || !late.finite) fail("release tail non-finite");
    if (early.rms < 0.002) fail("release tail starts too quiet");
    if (late.rms > early.rms * 0.25) fail("release tail did not decay");
    if (late.rms > 1.0e-3) fail("release tail did not reach silence");

    // The release knob is a *time*: a full-scale release must reach about -54 dB
    // in exactly the reported number of milliseconds (time constant ms/4500).
    // The note is held until the envelope reaches the sustain plateau, so the
    // release starts from a defined level rather than from mid-attack.
    for (const float relNorm : { 0.0f, 0.2f, 0.5f, 1.0f })
    {
        Host t;
        t.configure(44100.0, 256, 2);
        t.setDefaults();
        t.setNorm("env_rel", relNorm);
        const float ms = t.value("env_rel");

        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
        t.run(80, &on); // attack + decay + sustain plateau

        // Measure the level at a precise time after note-off with a
        // single-sample read, so the result does not depend on block counts.
        auto levelAtSeconds = [&](float seconds) -> double
        {
            const int totalSamples = static_cast<int>(std::round(seconds * 44100.0));
            const int blocks = totalSamples / 256;
            const int remainder = totalSamples % 256;
            juce::MidiBuffer m;
            if (blocks == 0)
                m.addEvent(juce::MidiMessage::noteOff(1, 60), 0);

            for (int b = 0; b < blocks; ++b)
            {
                juce::AudioBuffer<float> b2(2, 256);
                juce::MidiBuffer m2;
                if (b == 0) m2 = m;
                t.proc.processBlock(b2, m2);
            }

            juce::AudioBuffer<float> last(2, 256);
            juce::MidiBuffer m3;
            if (blocks == 0)
                m3.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            t.proc.processBlock(last, m3);
            return static_cast<double>(std::abs(last.getSample(0, remainder)));
        };

        const int releaseSamples = static_cast<int>(std::round(ms * 0.001 * 44100.0));
        const int releaseBlocks = releaseSamples / 256;
        const int remainder = releaseSamples % 256;
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        double sustainLevel = 0.0, atReleaseEnd = 0.0, later = 0.0;
        {
            // Sustain reference: hold the note and read the plateau.
            juce::MidiBuffer hold;
            hold.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
            t.run(80, &hold);
            juce::AudioBuffer<float> ref(2, 256);
            juce::MidiBuffer m4;
            t.proc.processBlock(ref, m4);
            double pk = 0.0;
            for (int i = 0; i < 256; ++i)
                pk = std::max(pk, (double)std::abs(ref.getSample(0, i)));
            sustainLevel = pk;
        }
        {
            juce::MidiBuffer hold;
            hold.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
            t.run(80, &hold);
            for (int b = 0; b < releaseBlocks; ++b)
            {
                juce::AudioBuffer<float> b2(2, 256);
                juce::MidiBuffer m5;
                if (b == 0) m5 = off;
                t.proc.processBlock(b2, m5);
            }
            juce::AudioBuffer<float> last(2, 256);
            juce::MidiBuffer m6;
            if (releaseBlocks == 0) m6 = off;
            t.proc.processBlock(last, m6);
            atReleaseEnd = std::abs(last.getSample(0, remainder));
            later = levelAtSeconds(2.0f);
        }

        // At the knob's own release time a full-scale release should be near
        // -54 dB of the sustain peak, and 2 s later it must be below -60 dB.
        if (atReleaseEnd > sustainLevel * 0.005)
            fail("release does not track env_rel ms (norm " + std::to_string(relNorm) + ")");
        if (later > sustainLevel * 0.002)
            fail("release never reaches silence (norm " + std::to_string(relNorm) + ")");
        std::printf("       env_rel %5.0f ms -> sustain peak=%.4f, at release end=%.6f (%.1f dB), +2 s=%.6f (%.1f dB)\n",
                    ms, sustainLevel, atReleaseEnd,
                    20.0 * std::log10(std::max(1.0e-9, atReleaseEnd / sustainLevel)),
                    later, 20.0 * std::log10(std::max(1.0e-9, later / sustainLevel)));
    }

    // Lock-free editor readouts. The ring is 256 samples and the last run above
    // was 600 blocks (153 600 samples), so the ring is *all zero* again at the
    // note-off tail. Assert that contract: it must be finite, power-of-two sized
    // and silent once the excitation has stopped, and lit while notes sound.
    if (h.proc.getActiveVoiceMask() != 0) fail("voice mask still lit after release");
    const int head = h.proc.getScopeHead();
    if (head < 0 || head >= PluginProcessor::scopeCapacity) fail("scope head out of range");
    bool sawNonZeroTail = false;
    for (int i = 0; i < PluginProcessor::scopeCapacity; ++i)
    {
        const float s = h.proc.getScopeSample((head + i) & (PluginProcessor::scopeCapacity - 1));
        if (!std::isfinite(s)) fail("scope ring sample non-finite");
        if (s != 0.0f) sawNonZeroTail = true;
    }
    if (sawNonZeroTail) fail("scope ring should be silent after the tail");

    juce::MidiBuffer oneNote;
    oneNote.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    h.run(2, &oneNote);
    if (h.proc.getActiveVoiceMask() == 0) fail("voice mask not lit while a note sounds");
    const int head2 = h.proc.getScopeHead();
    bool sawLiveSample = false;
    for (int i = 0; i < PluginProcessor::scopeCapacity; ++i)
    {
        const float s = h.proc.getScopeSample((head2 + i) & (PluginProcessor::scopeCapacity - 1));
        if (!std::isfinite(s)) fail("live scope sample non-finite");
        if (s != 0.0f) sawLiveSample = true;
    }
    if (!sawLiveSample) fail("scope ring is all zero while a note sounds");

    pass("default patch healthy and excitation-bound");
}

void testParamSweep()
{
    std::printf("[3] parameter sweep endpoints\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();

    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);

    for (auto& [id, p] : h.byId)
    {
        for (const float extreme : { 0.0f, 1.0f })
        {
            h.setDefaults();
            p->setValueNotifyingHost(extreme);
            const auto st = h.run(8, &on);
            if (!st.finite)
                fail("sweep " + id + "=" + std::to_string(extreme) + " non-finite");
            if (st.peak > 2.0)
                fail("sweep " + id + "=" + std::to_string(extreme) + " exceeded the safety clamp");
        }
    }

    h.setDefaults();
    h.setAll(1.0f);
    const auto maxStats = h.run(30, &on);
    if (!maxStats.finite || maxStats.peak > 2.0) fail("all-max render unsafe");
    else note("all-max peak=" + std::to_string(maxStats.peak));

    h.setDefaults();
    h.setAll(0.0f);
    const auto minStats = h.run(30, &on);
    if (!minStats.finite) fail("all-min render non-finite");
    else note("all-min rms=" + std::to_string(minStats.rms));

    pass("parameter sweep clean");
}

void testMidiStress()
{
    std::printf("[4] MIDI stress, rates, layouts, precision\n");

    for (const double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (const int ch : { 1, 2 })
        {
            Host h;
            h.configure(sr, 256, ch);
            h.setDefaults();

            for (int b = 0; b < 24; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0)
                    for (int k = 0; k < 20; ++k) // force voice stealing
                        midi.addEvent(juce::MidiMessage::noteOn(1, 36 + k * 2, 0.8f), k * 4);
                if (b == 4) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 8);
                if (b == 8) midi.addEvent(juce::MidiMessage::pitchWheel(1, 14000), 12);
                if (b == 12) midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 16);
                if (b == 16) midi.addEvent(juce::MidiMessage::allNotesOff(1), 4);
                if (b == 18) midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);

                if (b % 2 == 0)
                {
                    const auto st = h.run(1, &midi);
                    if (!st.finite) fail("non-finite float sr=" + std::to_string(sr));
                }
                else
                {
                    const auto st = h.runDouble(1, &midi);
                    if (!st.finite) fail("non-finite double sr=" + std::to_string(sr));
                }
            }

            h.proc.releaseResources();
            h.proc.prepareToPlay(sr, 256);
        }
    }

    pass("MIDI / rate / layout / precision stress clean");
}

void testHostileInput()
{
    std::printf("[5] hostile input, zero-length block, corrupt state\n");
    Host h;
    h.configure(44100.0, 256, 2);
    h.setDefaults();

    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);
    h.run(4, &on);

    // The synth ignores its audio input, but NaN/Inf must never leak through.
    juce::AudioBuffer<float> buf(2, 256);
    for (int n = 0; n < 256; ++n)
    {
        buf.setSample(0, n, (n % 97 == 0) ? std::nanf("") : 0.3f * std::sin(0.1 * n));
        buf.setSample(1, n, (n % 89 == 0) ? std::numeric_limits<float>::infinity()
                                          : 0.3f * std::cos(0.1 * n));
    }
    juce::MidiBuffer midi;
    h.proc.processBlock(buf, midi);
    for (int n = 0; n < 256; ++n)
        if (!std::isfinite(buf.getSample(0, n)) || !std::isfinite(buf.getSample(1, n)))
            fail("hostile input leaked non-finite output");

    juce::AudioBuffer<float> empty(2, 0);
    h.proc.processBlock(empty, midi);

    const char garbage[] = "this is not plugin state";
    h.proc.setStateInformation(garbage, static_cast<int>(std::strlen(garbage)));

    auto xml = std::make_unique<juce::XmlElement>("crimsondemon");
    xml->setAttribute("detonate", 7.0);
    xml->setAttribute("flt_cutoff", -3.0);
    juce::MemoryBlock blob;
    h.proc.copyXmlToBinary(*xml, blob);
    h.proc.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

    if (h.norm("detonate") < 0.0f || h.norm("detonate") > 1.0f)
        fail("out-of-range state was not clamped");
    if (h.norm("flt_cutoff") < 0.0f || h.norm("flt_cutoff") > 1.0f)
        fail("negative state was not clamped");

    pass("hostile input & state handled");
}

void testLongRun()
{
    std::printf("[6] long-run extremes\n");

    for (const double sr : { 8000.0, 44100.0, 192000.0 })
    {
        Host h;
        h.configure(sr, 256, 2);
        h.setDefaults();
        h.setAll(1.0f);

        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, 1.0f), 0);

        const auto st = h.run(static_cast<int>(5.0 * sr / 256.0), &on);
        std::printf("       sr=%.0f peak=%.3f rms=%.3f dc=%.5f\n", sr, st.peak, st.rms, st.dc);

        if (!st.finite) fail("long-run non-finite at sr=" + std::to_string(sr));
        if (st.peak > 2.0) fail("long-run exceeded the safety clamp");
        if (std::abs(st.dc) > 0.02) fail("long-run DC offset at sr=" + std::to_string(sr));
    }

    pass("long-run extremes bounded");
}

// docs/realtime-safety-rules.md bar B1: the render must be invariant to the
// host's block size. Every block size here must null against the 512-sample
// render to well below -80 dB; a per-call restarted control ramp would fail.
void testPartitionInvariance()
{
    std::printf("[7] B1 partition invariance (block size)\n");

    const int totalSamples = 8192;
    const int noteOffAt = 4096;

    auto render = [&](int block) -> std::vector<float>
    {
        Host h;
        h.configure(44100.0, block, 2);
        h.setDefaults();
        h.setNorm("detonate", 0.6f);
        h.setNorm("flt_reso", 0.8f);
        h.setNorm("cho_rate", 0.35f);

        std::vector<float> out;
        out.reserve(totalSamples);

        // MIDI sample positions are relative to the block that carries them.
        const auto addIn = [&](juce::MidiBuffer& midi, int absolutePos,
                               const juce::MidiMessage& m, int base)
        {
            const int rel = absolutePos - base;
            if (rel >= 0 && rel < block)
                midi.addEvent(m, rel);
        };

        for (int base = 0; base < totalSamples; base += block)
        {
            const int thisBlock = std::min(block, totalSamples - base);
            juce::AudioBuffer<float> buf(2, thisBlock);
            juce::MidiBuffer midi;
            addIn(midi, 0, juce::MidiMessage::noteOn(1, 55, 0.9f), base);
            addIn(midi, 3, juce::MidiMessage::noteOn(1, 67, 0.7f), base);
            addIn(midi, noteOffAt, juce::MidiMessage::noteOff(1, 55), base);
            addIn(midi, noteOffAt, juce::MidiMessage::noteOff(1, 67), base);

            h.proc.processBlock(buf, midi);
            for (int n = 0; n < thisBlock; ++n)
                out.push_back(buf.getSample(0, n));
        }
        return out;
    };

    const auto reference = render(512);

    for (const int block : { 1, 3, 17, 64, 128, 255, 511, 1024, 2048 })
    {
        const auto other = render(block);
        if (other.size() != reference.size())
        {
            fail("block " + std::to_string(block) + ": length mismatch");
            continue;
        }

        double signalSq = 0.0, diffSq = 0.0, worst = 0.0;
        for (size_t i = 0; i < reference.size(); ++i)
        {
            signalSq += reference[i] * reference[i];
            const double d = other[i] - reference[i];
            diffSq += d * d;
            worst = std::max(worst, std::abs(d));
        }
        const double nullDb = 10.0 * std::log10(diffSq / std::max(1.0e-12, signalSq));
        std::printf("       block %4d: null %.1f dB, worst sample %.2e\n", block, nullDb, worst);

        if (nullDb > -80.0)
            fail("block " + std::to_string(block) + " does not null to -80 dB ("
                 + std::to_string(nullDb) + " dB)");
    }

    pass("partition invariance holds");
}
} // namespace

int main()
{
    // Pin FTZ/DAZ for the whole run so results do not flip between CPUs
    // (docs/architecture-layers.md, docs/realtime-safety-rules.md).
    juce::ScopedNoDenormals noDenormals;

    std::printf("=== CrimsonDemon headless ASan+UBSan suite ===\n");
    testMetadataAndState();
    testParameterRecord();
    testDefaultPatch();
    testParamSweep();
    testMidiStress();
    testHostileInput();
    testLongRun();
    testPartitionInvariance();
    std::printf("=== %d failure(s) ===\n", failures);
    return failures == 0 ? 0 : 1;
}
