// Full JUCE PluginProcessor ASan+UBSan headless test suite for DispersionPiano.
// Run via:
//   ./tools/headless-test/build.sh plugins/DispersionPiano
//   tools/headless-test/build/harness 1

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>

namespace
{
int gFailures = 0;

void fail(const std::string& msg)
{
    ++gFailures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

void pass(const std::string& msg)
{
    std::printf("  [OK]   %s\n", msg.c_str());
}

void testMetadataAndParameters()
{
    std::printf("\n[1] Metadata & 23-parameter contract\n");
    PluginProcessor proc;

    if (!proc.acceptsMidi() || proc.producesMidi() || proc.isMidiEffect())
        fail("MIDI flags mismatch for synth instrument");
    if (!proc.supportsDoublePrecisionProcessing())
        fail("supportsDoublePrecisionProcessing() must return true");
    if (proc.getNumPrograms() != 1 || proc.getProgramName(0) != "Default")
        fail("VST3 default program must be count=1, name=\"Default\"");
    if (!proc.hasEditor())
        fail("hasEditor() must return true");

    const auto& params = proc.getParameters();
    if (params.size() != 23)
    {
        char buf[80];
        std::snprintf(buf, sizeof(buf), "Expected 23 parameters, got %d", params.size());
        fail(buf);
        return;
    }

    // Every parameter must have stable non-empty ID, valid default in [0,1], and clean text round-trip
    for (auto* p : params)
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p);
        if (ranged == nullptr)
        {
            fail("Non-RangedAudioParameter found");
            continue;
        }
        const float def = ranged->getDefaultValue();
        if (!(def >= 0.0f && def <= 1.0f))
            fail("Default value out of [0,1] for " + ranged->paramID.toStdString());

        const auto text = ranged->getText(def, 32);
        if (text.isEmpty())
            fail("Empty text formatting for " + ranged->paramID.toStdString());

        const float parsed = ranged->getValueForText(text);
        if (!(parsed >= 0.0f && parsed <= 1.0f))
            fail("Parsed value out of [0,1] for " + ranged->paramID.toStdString());
    }

    // Verify Gain default is 0.0 dB exact
    if (proc.gainParam == nullptr || std::abs(proc.gainParam->get()) > 0.001f)
        fail("Gain default must be 0.0 dB");

    pass("Metadata and all 23 parameters verified (IDs, defaults, ranges, text parsing)");
}

void testAudioFloatDoubleAndMidi()
{
    std::printf("\n[2] Float & double processBlock, MIDI, sustain, pitch bend, UI queue\n");
    PluginProcessor proc;
    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);

    auto renderFloat = [&](juce::MidiBuffer& midi, int n)
    {
        juce::AudioBuffer<float> buf(2, n);
        buf.clear();
        proc.processBlock(buf, midi);
        double peak = 0.0;
        bool finite = true;
        for (int ch = 0; ch < 2; ++ch)
        {
            const float* d = buf.getReadPointer(ch);
            for (int i = 0; i < n; ++i)
            {
                if (!dispersion::isFiniteFloat(d[i])) finite = false;
                peak = std::max(peak, static_cast<double>(std::abs(d[i])));
            }
        }
        return std::pair<double, bool>{ peak, finite };
    };

    // Note on C3 via MIDI buffer
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(110)), 16);
    auto [p1, f1] = renderFloat(midi, 512);
    if (!f1 || p1 <= 0.001 || p1 > 2.0)
        fail("Float processBlock failed to produce valid bounded note-on output");
    else
        pass("Float processBlock produces finite, bounded audio on MIDI Note-On");

    // Double precision block continues sounding cleanly
    juce::AudioBuffer<double> dbuf(2, 512);
    dbuf.clear();
    juce::MidiBuffer emptyMidi;
    proc.processBlock(dbuf, emptyMidi);
    double dPeak = 0.0;
    bool dFinite = true;
    for (int ch = 0; ch < 2; ++ch)
    {
        const double* d = dbuf.getReadPointer(ch);
        for (int i = 0; i < 512; ++i)
        {
            if (!dispersion::isFiniteDouble(d[i])) dFinite = false;
            dPeak = std::max(dPeak, std::abs(d[i]));
        }
    }
    if (!dFinite || dPeak <= 0.001 || dPeak > 2.0)
        fail("Double processBlock failed");
    else
        pass("Double processBlock produces finite, bounded audio");

    // Zero-length & oversized block safety
    juce::AudioBuffer<float> zbuf(2, 0);
    proc.processBlock(zbuf, emptyMidi);
    auto [pBig, fBig] = renderFloat(emptyMidi, 4096);
    if (!fBig || pBig > 2.0)
        fail("Oversized block failed");
    else
        pass("Zero-length and oversized (4096) blocks safe");

    // Lock-free UI keyboard queue triggers sound & all-notes-off releases cleanly
    proc.reset();
    proc.prepareToPlay(48000.0, 512);
    dispersion::MidiEvent evOn;
    evOn.type = dispersion::MidiEvent::NoteOn;
    evOn.data1 = 60;
    evOn.data2 = 100;
    proc.enqueueUiMidiEvent(evOn);
    auto [pUi, fUi] = renderFloat(emptyMidi, 512);
    if (!fUi || pUi <= 0.001 || proc.getActiveVoiceCount() < 1)
        fail("UI lock-free MIDI queue note-on did not trigger voice");
    else
        pass("UI lock-free MIDI queue triggers voice without locks");

    // Mono output layout check
    PluginProcessor monoProc;
    juce::AudioProcessor::BusesLayout monoLayout;
    monoLayout.outputBuses.add(juce::AudioChannelSet::mono());
    if (!monoProc.isBusesLayoutSupported(monoLayout))
        fail("Mono output layout should be supported");
    monoProc.setPlayConfigDetails(0, 1, 44100.0, 256);
    monoProc.prepareToPlay(44100.0, 256);
    juce::AudioBuffer<float> mbuf(1, 256);
    mbuf.clear();
    juce::MidiBuffer mm;
    mm.addEvent(juce::MidiMessage::noteOn(1, 57, static_cast<juce::uint8>(100)), 0);
    monoProc.processBlock(mbuf, mm);
    double mPeak = 0.0;
    for (int i = 0; i < 256; ++i)
        mPeak = std::max(mPeak, static_cast<double>(std::abs(mbuf.getSample(0, i))));
    if (mPeak <= 0.001 || mPeak > 2.0)
        fail("Mono processBlock output invalid");
    else
        pass("Mono output layout works cleanly");
}

void testStatePresetsAndCorruptXml()
{
    std::printf("\n[3] State round-trip, presets, corrupt XML safety\n");
    PluginProcessor src;
    src.applyPreset(2); // Stiff Bass Growl
    const float expectedStiff = src.stiffnessParam->get();
    const int expectedStages = src.dispersionOrderParam->get();
    const int expectedTrans = src.transposeParam->get();

    juce::MemoryBlock state;
    src.getStateInformation(state);

    PluginProcessor dst;
    dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    if (std::abs(dst.stiffnessParam->get() - expectedStiff) > 0.002f
        || dst.dispersionOrderParam->get() != expectedStages
        || dst.transposeParam->get() != expectedTrans
        || dst.getLastAppliedPreset() != 2)
        fail("State round-trip mismatch (params or lastPresetIndex)");
    else
        pass("XML state save/restore round-trip matches preset values and lastPresetIndex");

    // Verify O(1) getParamByID lookup for all 23 parameters + nullptr/unknown guards
    {
        bool lookupOk = (dst.getParamByID(nullptr) == nullptr)
                     && (dst.getParamByID("nonexistent_param") == nullptr);
        for (auto* p : dst.getParameters())
        {
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*>(p))
            {
                if (dst.getParamByID(r->paramID.toRawUTF8()) != r)
                    lookupOk = false;
            }
        }
        if (lookupOk)
            pass("O(1) getParamByID() resolves all 23 params and safely rejects null/unknown");
        else
            fail("getParamByID() lookup mismatch");
    }

    // Corrupt / hostile XML values must clamp cleanly without crash or NaN
    auto badXml = std::make_unique<juce::XmlElement>("dispersionpiano");
    badXml->setAttribute("gain", 99999.0);
    badXml->setAttribute("stiffness", -500.0);
    badXml->setAttribute("decay", "not-a-number");
    badXml->setAttribute("presetIndex", 999);
    juce::MemoryBlock badData;
    juce::AudioProcessor::copyXmlToBinary(*badXml, badData);
    dst.setStateInformation(badData.getData(), static_cast<int>(badData.getSize()));
    if (!(dst.gainParam->get() >= -60.0f && dst.gainParam->get() <= 12.0f)
        || !(dst.stiffnessParam->get() >= 0.0f && dst.stiffnessParam->get() <= 1.0f)
        || dst.getLastAppliedPreset() != PluginProcessor::kNumPresets - 1)
        fail("Corrupt XML values or presetIndex were not clamped safely");
    else
        pass("Corrupt XML state and out-of-range presetIndex safely repaired and clamped");

    // Legacy XML without presetIndex defaults cleanly to 0
    auto legacyXml = std::make_unique<juce::XmlElement>("dispersionpiano");
    legacyXml->setAttribute("version", 1);
    juce::MemoryBlock legacyData;
    juce::AudioProcessor::copyXmlToBinary(*legacyXml, legacyData);
    dst.setStateInformation(legacyData.getData(), static_cast<int>(legacyData.getSize()));
    if (dst.getLastAppliedPreset() == 0)
        pass("Legacy XML without presetIndex defaults lastPresetIndex to 0");
    else
        fail("Legacy XML did not default lastPresetIndex to 0");

    // Reset all parameters restores defaults
    dst.resetAllParametersToDefault();
    if (std::abs(dst.gainParam->get() - dispersion::Defaults::gainDb) > 0.01f
        || std::abs(dst.hardnessParam->get() - dispersion::Defaults::hardnessPct) > 0.2f)
        fail("resetAllParametersToDefault() did not restore defaults");
    else
        pass("resetAllParametersToDefault() restores canonical defaults");

    // Curve text round-trip: "Cubic 25%" must stay at 25%, bare "hard" maps to 100%
    {
        auto* rp = static_cast<juce::RangedAudioParameter*>(dst.curveParam);
        const float parsed25 = rp->convertFrom0to1(rp->getValueForText("Cubic 25%"));
        const float parsedHard = rp->convertFrom0to1(rp->getValueForText("hard"));
        const float parsedSoft = rp->convertFrom0to1(rp->getValueForText("Soft"));
        if (std::abs(parsed25 - 25.0f) < 0.2f && std::abs(parsedHard - 100.0f) < 0.2f && std::abs(parsedSoft - 0.0f) < 0.2f)
            pass("Curve valueFromStringFunction preserves exact numeric text & keywords");
        else
            fail("Curve valueFromStringFunction snapped numeric text incorrectly");
    }

    // All 6 presets apply cleanly
    for (int i = 0; i < PluginProcessor::kNumPresets; ++i)
    {
        dst.applyPreset(i);
        dst.prepareToPlay(48000.0, 256);
        juce::AudioBuffer<float> buf(2, 256);
        buf.clear();
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
        dst.processBlock(buf, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int s = 0; s < 256; ++s)
                if (!dispersion::isFiniteFloat(buf.getSample(ch, s)) || std::abs(buf.getSample(ch, s)) > 2.0f)
                    fail("Preset produced invalid audio");
    }
    pass("All 6 factory presets render finite, bounded audio");
}

void testMidiSpecAndAllParamSweep()
{
    std::printf("\n[4] MIDI spec (vel=0 off, CC64, pitch bend, CC120/123) & 23-param extreme sweep\n");
    PluginProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    auto renderBlocks = [&](juce::MidiBuffer& firstMidi, int blocks, int blockSize = 256)
    {
        double peak = 0.0;
        bool finite = true;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer empty;
        for (int b = 0; b < blocks; ++b)
        {
            buf.clear();
            proc.processBlock(buf, b == 0 ? firstMidi : empty);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* d = buf.getReadPointer(ch);
                for (int i = 0; i < blockSize; ++i)
                {
                    if (!dispersion::isFiniteFloat(d[i])) finite = false;
                    peak = std::max(peak, static_cast<double>(std::abs(d[i])));
                }
            }
        }
        return std::pair<double, bool>{ peak, finite };
    };

    // 1. MIDI note-on velocity 0 acts as note-off
    {
        proc.prepareToPlay(48000.0, 256);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        renderBlocks(on, 8);
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(0)), 0);
        renderBlocks(off, 160); // ~0.85 s
        if (proc.getActiveVoiceCount() == 0)
            pass("MIDI Note-On velocity 0 behaves as Note-Off");
        else
            fail("MIDI Note-On velocity 0 did not release voice");
    }

    // 2. CC 64 Sustain pedal holds note after note-off, then releases on pedal up
    {
        proc.prepareToPlay(48000.0, 256);
        juce::MidiBuffer m1;
        m1.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
        m1.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 8);
        renderBlocks(m1, 8);
        juce::MidiBuffer m2;
        m2.addEvent(juce::MidiMessage::noteOff(1, 48), 0);
        renderBlocks(m2, 40);
        const int heldVoices = proc.getActiveVoiceCount();
        const bool pedalWasDown = proc.isSustainPedalDown();
        juce::MidiBuffer m3;
        m3.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), 0);
        renderBlocks(m3, 180);
        if (heldVoices > 0 && pedalWasDown && !proc.isSustainPedalDown() && proc.getActiveVoiceCount() == 0)
            pass("CC 64 Sustain holds note after Note-Off, mirrors isSustainPedalDown(), and releases on pedal up");
        else
            fail("CC 64 Sustain behavior or atomic mirror invalid");
    }

    // 3. CC 123 (All Notes Off) & CC 120 (All Sound Off) silence cleanly
    {
        proc.prepareToPlay(48000.0, 256);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
        on.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
        on.addEvent(juce::MidiMessage::noteOn(1, 55, static_cast<juce::uint8>(100)), 0);
        renderBlocks(on, 6);
        juce::MidiBuffer panic120;
        panic120.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
        renderBlocks(panic120, 4);
        const int after120 = proc.getActiveVoiceCount();
        on.clear();
        on.addEvent(juce::MidiMessage::noteOn(1, 52, static_cast<juce::uint8>(100)), 0);
        renderBlocks(on, 6);
        juce::MidiBuffer panic123;
        panic123.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 0);
        renderBlocks(panic123, 180);
        if (after120 == 0 && proc.getActiveVoiceCount() == 0)
            pass("CC 120 All Sound Off & CC 123 All Notes Off work cleanly");
        else
            fail("CC 120 / CC 123 failed to silence voices");
    }

    // 4. Pitch bend wheel executes cleanly & remains finite/bounded
    {
        proc.prepareToPlay(48000.0, 256);
        juce::MidiBuffer pb;
        pb.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        pb.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 32);
        auto [pk, fin] = renderBlocks(pb, 10);
        if (fin && pk > 0.01 && pk <= 2.0)
            pass("14-bit Pitch Bend renders finite, bounded audio");
        else
            fail("Pitch Bend output invalid");
    }

    // 5. Every JUCE parameter swept individually to 0.0 and 1.0
    {
        bool ok = true;
        const auto& params = proc.getParameters();
        for (auto* p : params)
        {
            const float orig = p->getValue();
            for (float ext : { 0.0f, 1.0f })
            {
                p->setValue(ext);
                proc.prepareToPlay(48000.0, 256);
                juce::MidiBuffer m;
                m.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
                auto [pk, fin] = renderBlocks(m, 6);
                if (!fin || pk > 2.0)
                    ok = false;
            }
            p->setValue(orig);
        }
        if (ok)
            pass("All 23 JUCE parameters swept to 0.0 and 1.0 cleanly");
        else
            fail("Parameter extreme sweep produced invalid audio");
    }
}

void testLifecycleChurnAndFullStateRoundTrip()
{
    std::printf("\n[5] Lifecycle churn & full 23-parameter XML state round-trip\n");
    PluginProcessor src;
    const auto& srcParams = src.getParameters();
    // Set every parameter to a distinct non-default normalized value
    for (int i = 0; i < srcParams.size(); ++i)
        srcParams[i]->setValue(0.15f + 0.032f * static_cast<float>(i));

    juce::MemoryBlock state;
    src.getStateInformation(state);

    // Churn prepare -> play -> release -> re-prepare(96k) -> setStateInformation while ringing
    src.prepareToPlay(44100.0, 256);
    {
        juce::AudioBuffer<float> buf(2, 256);
        buf.clear();
        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
        src.processBlock(buf, m);
    }
    src.releaseResources();
    src.prepareToPlay(96000.0, 512);
    {
        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        src.processBlock(buf, m);
        src.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        buf.clear();
        juce::MidiBuffer empty;
        src.processBlock(buf, empty);
        bool ok = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                if (!dispersion::isFiniteFloat(buf.getSample(ch, i)) || std::abs(buf.getSample(ch, i)) > 2.0f)
                    ok = false;
        if (ok)
            pass("Lifecycle churn (44.1k -> release -> 96k -> live state load) safe");
        else
            fail("Lifecycle churn produced invalid output");
    }

    // Verify ALL 23 parameters round-trip accurately (allowing step quantization on ints)
    PluginProcessor dst;
    dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const auto& dstParams = dst.getParameters();
    bool allMatch = (srcParams.size() == dstParams.size());
    for (int i = 0; i < srcParams.size() && allMatch; ++i)
    {
        const float diff = std::abs(srcParams[i]->getValue() - dstParams[i]->getValue());
        if (diff > 0.02f)
        {
            fail("Full round-trip mismatch at param index " + std::to_string(i)
                 + " diff=" + std::to_string(diff));
            allMatch = false;
        }
    }
    if (allMatch)
        pass("All 23 parameters round-trip through XML state accurately");
}

void testProcessorHeadroomAndSafetyClamp()
{
    std::printf("\n[6] Processor headroom (>0 dBFS) & mandatory +/-2.0 hard safety clamp (float/double)\n");
    auto checkPrecision = [&](auto dummySample, const char* label)
    {
        using Sample = decltype(dummySample);
        PluginProcessor proc;
        proc.resetAllParametersToDefault();
        proc.prepareToPlay(48000.0, 256);
        // Set clean 0 dB fortissimo 6-note chord
        proc.driveParam->setValueNotifyingHost(0.0f);
        proc.asymmetryParam->setValueNotifyingHost(0.5f);
        proc.unisonDetuneParam->setValueNotifyingHost(0.0f);
        proc.gainParam->setValueNotifyingHost(proc.gainParam->convertTo0to1(0.0f));
        juce::MidiBuffer chord;
        for (int n : { 36, 43, 48, 52, 55, 60 })
            chord.addEvent(juce::MidiMessage::noteOn(1, n, static_cast<juce::uint8>(127)), 0);

        double peak0dB = 0.0;
        juce::AudioBuffer<Sample> buf(2, 256);
        juce::MidiBuffer empty;
        for (int b = 0; b < 30; ++b)
        {
            buf.clear();
            proc.processBlock(buf, b == 0 ? chord : empty);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 256; ++i)
                    peak0dB = std::max(peak0dB, static_cast<double>(std::abs(buf.getSample(ch, i))));
        }

        // Now push +12 dB -> must clamp strictly at 2.0 (+6 dBFS) without exceeding
        proc.gainParam->setValueNotifyingHost(proc.gainParam->convertTo0to1(12.0f));
        double peakMax = 0.0;
        bool finite = true;
        for (int b = 0; b < 30; ++b)
        {
            buf.clear();
            proc.processBlock(buf, b == 0 ? chord : empty);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 256; ++i)
                {
                    const double v = static_cast<double>(buf.getSample(ch, i));
                    if (!dispersion::isFiniteDouble(v)) finite = false;
                    peakMax = std::max(peakMax, std::abs(v));
                }
        }
        if (finite && peak0dB < 1.0 && peak0dB > 0.25 && peakMax > 1.0 && peakMax <= 2.0)
            pass(std::string(label) + ": clean 0 dB chord staging, >0 dBFS headroom preserved, strictly <= +/-2.0");
        else
            fail(std::string(label) + ": headroom/clamp check failed (0dB="
                 + std::to_string(peak0dB) + " +12dB=" + std::to_string(peakMax) + ")");
    };

    checkPrecision(0.0f, "float");
    checkPrecision(0.0, "double");
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    std::printf("=== Dispersion Piano JUCE PluginProcessor ASan+UBSan Suite ===\n");
    testMetadataAndParameters();
    testAudioFloatDoubleAndMidi();
    testStatePresetsAndCorruptXml();
    testMidiSpecAndAllParamSweep();
    testLifecycleChurnAndFullStateRoundTrip();
    testProcessorHeadroomAndSafetyClamp();

    std::printf("\nResult: %d failure(s)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
