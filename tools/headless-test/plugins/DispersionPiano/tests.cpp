// Full JUCE PluginProcessor ASan+UBSan headless test suite for DispersionPiano.
// Run via:
//   ./tools/headless-test/build.sh plugins/DispersionPiano
//   tools/headless-test/build/harness 1

#include "PluginProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <thread>
#include <memory>
#include <random>
#include <string>
#include <vector>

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

void note(const std::string& msg)
{
    std::printf("  [..]   %s\n", msg.c_str());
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

void testJuceDspModernizationAndStateGuards()
{
    std::printf("\n[7] juce::dsp post-core chain (SVF DC blocker, DelayLine wear drift, smoothed ramps) & state guards\n");

    // Null / empty / non-XML state must be rejected without touching parameters
    {
        PluginProcessor proc;
        const float gainBefore = proc.gainParam->get();
        const float stiffBefore = proc.stiffnessParam->get();
        proc.setStateInformation(nullptr, 0);
        proc.setStateInformation(nullptr, 16);
        char dummy[4] = { 1, 2, 3, 4 };
        proc.setStateInformation(dummy, 0);
        proc.setStateInformation(dummy, 4);
        if (proc.gainParam->get() == gainBefore && proc.stiffnessParam->get() == stiffBefore)
            pass("setStateInformation rejects null/empty/non-XML data without touching parameters");
        else
            fail("setStateInformation null/empty guards altered parameters");
    }

    auto renderMono = [&](PluginProcessor& proc, int numBlocks, int blockSize,
                          juce::MidiBuffer* firstMidi) {
        std::vector<double> out;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer empty;
        for (int b = 0; b < numBlocks; ++b)
        {
            buf.clear();
            proc.processBlock(buf, (b == 0 && firstMidi != nullptr) ? *firstMidi : empty);
            for (int i = 0; i < blockSize; ++i)
                out.push_back(0.5 * (static_cast<double>(buf.getSample(0, i))
                                     + static_cast<double>(buf.getSample(1, i))));
        }
        return out;
    };

    auto finiteBounded = [](const std::vector<double>& sig) {
        for (double v : sig)
        {
            if (!dispersion::isFiniteDouble(v) || std::abs(v) > 2.0)
                return false;
        }
        return true;
    };

    // prepareToPlay must plumb the host block size into the juce::dsp preparation:
    // tiny and oversized blocks both render finite, bounded, sounding audio
    {
        bool ok = true;
        for (int blockSize : { 64, 4096 })
        {
            PluginProcessor proc;
            proc.setPlayConfigDetails(0, 2, 48000.0, blockSize);
            proc.prepareToPlay(48000.0, blockSize);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
            const auto sig = renderMono(proc, 4, blockSize, &midi);
            double peak = 0.0;
            for (double v : sig)
                peak = std::max(peak, std::abs(v));
            ok = ok && finiteBounded(sig) && peak > 0.001;
        }
        if (ok)
            pass("prepareToPlay block sizes 64 and 4096 render cleanly through the juce::dsp chain");
        else
            fail("prepareToPlay block-size plumbing produced invalid audio");
    }

    // Wear pitch drift must audibly modulate the render through the DelayLine path,
    // and max asymmetric drive must still leave ~zero output DC through the SVF blockers
    {
        auto renderWithParams = [&](bool wearMax, bool driveMax) {
            PluginProcessor proc;
            proc.setPlayConfigDetails(0, 2, 48000.0, 512);
            proc.resetAllParametersToDefault();
            auto setPct = [](juce::AudioParameterFloat* p, float rawPct) {
                p->setValueNotifyingHost(p->convertTo0to1(rawPct));
            };
            setPct(proc.wearParam, wearMax ? 100.0f : 0.0f);
            setPct(proc.pitchDriftParam, wearMax ? 100.0f : 0.0f);
            setPct(proc.dampDriftParam, wearMax ? 100.0f : 0.0f);
            proc.chaosRateParam->setValueNotifyingHost(proc.chaosRateParam->convertTo0to1(3.5f));
            setPct(proc.driveParam, driveMax ? 100.0f : 0.0f);
            setPct(proc.asymmetryParam, driveMax ? 100.0f : 0.0f);
            setPct(proc.curveParam, driveMax ? 100.0f : 25.0f);
            proc.prepareToPlay(48000.0, 512);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
            return renderMono(proc, 48, 512, &midi);
        };

        const auto clean = renderWithParams(false, false);
        const auto worn = renderWithParams(true, false);
        double diffSq = 0.0;
        for (std::size_t i = 0; i < clean.size() && i < worn.size(); ++i)
        {
            const double d = clean[i] - worn[i];
            diffSq += d * d;
        }
        const double diffRms = clean.empty() ? 0.0 : std::sqrt(diffSq / static_cast<double>(clean.size()));
        if (finiteBounded(worn) && diffRms > 0.005)
            pass("Wear drift DelayLine path audibly modulates the processor render");
        else
            fail("Wear drift path produced negligible or invalid difference");

        const auto driven = renderWithParams(false, true);
        double dcSum = 0.0;
        for (double v : driven)
            dcSum += v;
        const double dcMean = driven.empty() ? 0.0 : dcSum / static_cast<double>(driven.size());
        if (finiteBounded(driven) && std::abs(dcMean) <= 0.03)
            pass("SVF output DC blockers keep DC near zero under max asymmetric drive");
        else
            fail("Output DC too high under max asymmetric drive");
    }
}

//==============================================================================
// DAW life-simulation helpers: host-contract abuse a headless pass must catch
// Runs the JUCE dispatch loop on a helper thread for the whole group so
// juce::Timer callbacks (the 10 Hz stiffness poll) fire concurrently with
// block rendering, exactly like a real host message thread. This build sets
// JUCE_MODAL_LOOPS_PERMITTED=0 (no runDispatchLoopUntil) and JUCE's quit
// flag is one-shot, so a single long-lived loop is the only option.
struct DawMessagePump
{
    std::thread thread;

    DawMessagePump()
    {
        thread = std::thread([] {
            auto* mm = juce::MessageManager::getInstance();
            mm->setCurrentThreadAsMessageThread();
            mm->runDispatchLoop();
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }

    ~DawMessagePump()
    {
        juce::MessageManager::getInstance()->stopDispatchLoop();
        if (thread.joinable())
            thread.join();
    }

    DawMessagePump(const DawMessagePump&) = delete;
    DawMessagePump& operator=(const DawMessagePump&) = delete;
};

void dawSleepMs(int milliseconds)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}
std::vector<double> dawRenderMono(PluginProcessor& proc, int numBlocks, int blockSize,
                                  juce::MidiBuffer* firstMidi = nullptr, double* peakOut = nullptr)
{
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(std::max(0, numBlocks * blockSize)));
    juce::AudioBuffer<float> buf(2, blockSize);
    juce::MidiBuffer empty;
    double peak = 0.0;
    for (int b = 0; b < numBlocks; ++b)
    {
        buf.clear();
        proc.processBlock(buf, (b == 0 && firstMidi != nullptr) ? *firstMidi : empty);
        for (int i = 0; i < blockSize; ++i)
        {
            const double v = 0.5 * (static_cast<double>(buf.getSample(0, i))
                                    + static_cast<double>(buf.getSample(1, i)));
            peak = std::max(peak, std::abs(v));
            out.push_back(v);
        }
    }
    if (peakOut != nullptr)
        *peakOut = peak;
    return out;
}

bool dawFiniteBounded(const std::vector<double>& sig)
{
    for (double v : sig)
    {
        if (!dispersion::isFiniteDouble(v) || std::abs(v) > 2.0)
            return false;
    }
    return true;
}

double dawDftMag(const std::vector<double>& sig, int start, int len, double freqHz, double sr)
{
    double re = 0.0;
    double im = 0.0;
    const double w = dispersion::kTwoPi * freqHz / sr;
    for (int i = 0; i < len; ++i)
    {
        const double hann = 0.5 * (1.0 - std::cos(dispersion::kTwoPi * static_cast<double>(i) / static_cast<double>(len - 1)));
        const double x = sig[static_cast<std::size_t>(start + i)] * hann;
        const double ang = w * static_cast<double>(i);
        re += x * std::cos(ang);
        im -= x * std::sin(ang);
    }
    return std::sqrt(re * re + im * im) * (2.0 / static_cast<double>(len));
}

double dawFundamentalHz(const std::vector<double>& sig, int start, int len, double sr,
                        double fMin, double fMax, double stepHz)
{
    double bestFreq = fMin;
    double bestMag = -1.0;
    for (double f = fMin; f <= fMax; f += stepHz)
    {
        const double m = dawDftMag(sig, start, len, f, sr);
        if (m > bestMag)
        {
            bestMag = m;
            bestFreq = f;
        }
    }
    return bestFreq;
}


//==============================================================================
// Group [9] per-parameter effect audit helpers: every knob must measurably work
std::vector<double> knobRender(PluginProcessor& proc, double seconds,
                               const std::vector<std::pair<int, juce::MidiMessage>>& eventsAbs)
{
    constexpr int blockSize = 512;
    constexpr double sr = 48000.0;
    const int totalBlocks = std::max(1, static_cast<int>(std::ceil(seconds * sr / static_cast<double>(blockSize))));
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(totalBlocks * blockSize));
    juce::AudioBuffer<float> buf(2, blockSize);
    std::size_t ei = 0;
    for (int b = 0; b < totalBlocks; ++b)
    {
        const int blockStart = b * blockSize;
        juce::MidiBuffer mb;
        while (ei < eventsAbs.size() && eventsAbs[ei].first < blockStart + blockSize)
        {
            mb.addEvent(eventsAbs[ei].second, eventsAbs[ei].first - blockStart);
            ++ei;
        }
        buf.clear();
        proc.processBlock(buf, mb);
        for (int i = 0; i < blockSize; ++i)
            out.push_back(0.5 * (static_cast<double>(buf.getSample(0, i))
                                 + static_cast<double>(buf.getSample(1, i))));
    }
    return out;
}

double knobRms(const std::vector<double>& s, double t0, double t1)
{
    const int i0 = std::max(0, static_cast<int>(t0 * 48000.0));
    const int i1 = std::min(static_cast<int>(s.size()), static_cast<int>(t1 * 48000.0));
    if (i1 <= i0)
        return 0.0;
    double acc = 0.0;
    for (int i = i0; i < i1; ++i)
        acc += s[static_cast<std::size_t>(i)] * s[static_cast<std::size_t>(i)];
    return std::sqrt(acc / static_cast<double>(i1 - i0));
}

double knobRelDiff(const std::vector<double>& a, const std::vector<double>& b, double t0, double t1)
{
    const int i0 = std::max(0, static_cast<int>(t0 * 48000.0));
    const int lim = std::min(static_cast<int>(a.size()), static_cast<int>(b.size()));
    const int i1 = std::min(lim, static_cast<int>(t1 * 48000.0));
    if (i1 <= i0)
        return 0.0;
    double accD = 0.0;
    double accB = 0.0;
    for (int i = i0; i < i1; ++i)
    {
        const double bv = b[static_cast<std::size_t>(i)];
        const double d = a[static_cast<std::size_t>(i)] - bv;
        accD += d * d;
        accB += bv * bv;
    }
    const double ref = std::sqrt(accB / static_cast<double>(i1 - i0));
    return ref > 1e-12 ? std::sqrt(accD / static_cast<double>(i1 - i0)) / ref : 0.0;
}

double knobHfRms(const std::vector<double>& s, double t0, double t1)
{
    const int i0 = std::max(0, static_cast<int>(t0 * 48000.0));
    const int i1 = std::min(static_cast<int>(s.size()), static_cast<int>(t1 * 48000.0));
    if (i1 <= i0 + 1)
        return 0.0;
    double acc = 0.0;
    for (int i = i0; i + 1 < i1; ++i)
    {
        const double d = s[static_cast<std::size_t>(i + 1)] - s[static_cast<std::size_t>(i)];
        acc += d * d;
    }
    return std::sqrt(acc / static_cast<double>(i1 - i0 - 1));
}

double knobDropDb(const std::vector<double>& s) // held-note decay: RMS [0.30,0.55] -> [1.50,1.95]
{
    const double a = knobRms(s, 0.30, 0.55);
    const double b = knobRms(s, 1.50, 1.95);
    if (a <= 1e-12 || b <= 1e-12)
        return 0.0;
    return 20.0 * std::log10(a / b);
}

// Instantaneous pitch track (cents vs nominal) via sliding-DFT phase advance.
std::vector<double> knobCentsTrack(const std::vector<double>& s, double fNominal, double t0, double t1)
{
    constexpr double sr = 48000.0;
    constexpr int win = 4096;
    constexpr int hop = 512;
    const int i0 = std::max(0, static_cast<int>(t0 * sr));
    const int i1 = std::min(static_cast<int>(s.size()), static_cast<int>(t1 * sr));
    std::vector<double> cents;
    const double w = dispersion::kTwoPi * fNominal / sr;
    double prevRe = 0.0;
    double prevIm = 0.0;
    bool havePrev = false;
    for (int start = i0; start + win <= i1; start += hop)
    {
        double re = 0.0;
        double im = 0.0;
        for (int n = 0; n < win; ++n)
        {
            const double hann = 0.5 * (1.0 - std::cos(dispersion::kTwoPi * static_cast<double>(n) / static_cast<double>(win - 1)));
            const double x = s[static_cast<std::size_t>(start + n)] * hann;
            const double ang = w * static_cast<double>(n);
            re += x * std::cos(ang);
            im -= x * std::sin(ang);
        }
        if (havePrev)
        {
            const double crossRe = re * prevRe + im * prevIm;
            const double crossIm = im * prevRe - re * prevIm;
            const double dphi = std::atan2(crossIm, crossRe);
            const double offHz = dphi * sr / (dispersion::kTwoPi * static_cast<double>(hop));
            cents.push_back(1200.0 * std::log2((fNominal + offHz) / fNominal));
        }
        prevRe = re;
        prevIm = im;
        havePrev = true;
    }
    return cents;
}

double knobSeriesStd(const std::vector<double>& v)
{
    if (v.size() < 2)
        return 0.0;
    double mean = 0.0;
    for (double x : v)
        mean += x;
    mean /= static_cast<double>(v.size());
    double acc = 0.0;
    for (double x : v)
        acc += (x - mean) * (x - mean);
    return std::sqrt(acc / static_cast<double>(v.size()));
}

double knobSeriesMean(const std::vector<double>& v)
{
    if (v.empty())
        return 0.0;
    double mean = 0.0;
    for (double x : v)
        mean += x;
    return mean / static_cast<double>(v.size());
}

// Peak frequency (Hz) of a uniformly sampled series, Hann-windowed DFT scan.
double knobSeriesPeakHz(const std::vector<double>& v, double seriesRateHz, double fMin, double fMax)
{
    if (v.size() < 16)
        return 0.0;
    const double mean = knobSeriesMean(v);
    double bestF = fMin;
    double bestMag = -1.0;
    const int n = static_cast<int>(v.size());
    for (double f = fMin; f <= fMax; f += 0.05)
    {
        const double w = dispersion::kTwoPi * f / seriesRateHz;
        double re = 0.0;
        double im = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double hann = 0.5 * (1.0 - std::cos(dispersion::kTwoPi * static_cast<double>(i) / static_cast<double>(n - 1)));
            const double x = (v[static_cast<std::size_t>(i)] - mean) * hann;
            const double ang = w * static_cast<double>(i);
            re += x * std::cos(ang);
            im -= x * std::sin(ang);
        }
        const double mag = std::sqrt(re * re + im * im);
        if (mag > bestMag)
        {
            bestMag = mag;
            bestF = f;
        }
    }
    return bestF;
}

// Envelope wobble: std of the linearly detrended windowed-RMS series (dB).
double knobEnvWobbleDb(const std::vector<double>& s, double t0, double t1)
{
    constexpr double sr = 48000.0;
    constexpr int win = 1024;
    constexpr int hop = 512;
    const int i0 = std::max(0, static_cast<int>(t0 * sr));
    const int i1 = std::min(static_cast<int>(s.size()), static_cast<int>(t1 * sr));
    std::vector<double> db;
    for (int start = i0; start + win <= i1; start += hop)
    {
        double acc = 0.0;
        for (int i = 0; i < win; ++i)
        {
            const double x = s[static_cast<std::size_t>(start + i)];
            acc += x * x;
        }
        const double rms = std::sqrt(acc / static_cast<double>(win));
        db.push_back(20.0 * std::log10(std::max(rms, 1e-9)));
    }
    if (db.size() < 8)
        return 0.0;
    const double n = static_cast<double>(db.size());
    double sx = 0.0;
    double sy = 0.0;
    double sxx = 0.0;
    double sxy = 0.0;
    for (std::size_t i = 0; i < db.size(); ++i)
    {
        const double x = static_cast<double>(i);
        sx += x;
        sy += db[i];
        sxx += x * x;
        sxy += x * db[i];
    }
    const double denom = n * sxx - sx * sx;
    const double slope = (std::abs(denom) > 1e-12) ? (n * sxy - sx * sy) / denom : 0.0;
    const double intercept = (sy - slope * sx) / n;
    double acc = 0.0;
    for (std::size_t i = 0; i < db.size(); ++i)
    {
        const double r = db[i] - (intercept + slope * static_cast<double>(i));
        acc += r * r;
    }
    return std::sqrt(acc / n);
}

// Envelope-difference isolation: std of (envA_dB - envB_dB) over matching
// windows. Two renders differing by exactly one path (all else deterministic:
// same strike, same chaos seed) cancel shared structure such as chorus
// beating, isolating the tested knob's envelope effect.
double knobEnvDiffStd(const std::vector<double>& a, const std::vector<double>& b, double t0, double t1)
{
    constexpr double sr = 48000.0;
    constexpr int win = 1024;
    constexpr int hop = 512;
    const int i0 = std::max(0, static_cast<int>(t0 * sr));
    const int i1 = std::min({ static_cast<int>(a.size()), static_cast<int>(b.size()), static_cast<int>(t1 * sr) });
    std::vector<double> diff;
    for (int start = i0; start + win <= i1; start += hop)
    {
        double accA = 0.0;
        double accB = 0.0;
        for (int i = 0; i < win; ++i)
        {
            const double xa = a[static_cast<std::size_t>(start + i)];
            const double xb = b[static_cast<std::size_t>(start + i)];
            accA += xa * xa;
            accB += xb * xb;
        }
        const double da = 20.0 * std::log10(std::max(std::sqrt(accA / static_cast<double>(win)), 1e-9));
        const double dbv = 20.0 * std::log10(std::max(std::sqrt(accB / static_cast<double>(win)), 1e-9));
        diff.push_back(da - dbv);
    }
    return knobSeriesStd(diff);
}

void testDawLifeSimulation()
{
    std::printf("\n[8] DAW life simulation (host contract abuse, automation, concurrency)\n");
    DawMessagePump pump; // timers fire concurrently with rendering from here on

    // Tail must cover the longest Decay parameter / preset the host can request
    {
        PluginProcessor proc;
        if (proc.getTailLengthSeconds() >= 60.0)
            pass("getTailLengthSeconds() covers the 60 s maximum Decay");
        else
            fail("getTailLengthSeconds() truncates long-decay tails in host bounce/render");
    }

    // Bypassed processing must silence a garbage-filled buffer (both precisions)
    {
        PluginProcessor proc;
        proc.prepareToPlay(48000.0, 256);
        juce::MidiBuffer empty;
        juce::AudioBuffer<float> fbuf(2, 256);
        fbuf.setSample(0, 0, 0.5f);
        juce::AudioBuffer<double> dbuf(2, 256);
        dbuf.setSample(1, 10, -0.5);
        proc.processBlockBypassed(fbuf, empty);
        proc.processBlockBypassed(dbuf, empty);
        bool ok = true;
        for (int i = 0; i < 256; ++i)
            ok = ok && fbuf.getSample(0, i) == 0.0f && fbuf.getSample(1, i) == 0.0f
                      && dbuf.getSample(0, i) == 0.0 && dbuf.getSample(1, i) == 0.0;
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        const auto after = dawRenderMono(proc, 2, 256, &on);
        ok = ok && dawFiniteBounded(after);
        if (ok)
            pass("processBlockBypassed silences garbage buffers (float+double) without corrupting state");
        else
            fail("processBlockBypassed left garbage audible or corrupted following renders");
    }

    // Zero-length blocks must not swallow MIDI: hosts may preroll with empty blocks
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        juce::AudioBuffer<float> zbuf(2, 0);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        proc.processBlock(zbuf, on);
        double peak = 0.0;
        const auto sig = dawRenderMono(proc, 2, 512, nullptr, &peak);
        const bool onOk = dawFiniteBounded(sig) && peak > 0.001 && proc.getActiveVoiceCount() >= 1;
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        proc.processBlock(zbuf, off);
        dawRenderMono(proc, 16, 512);
        if (onOk && proc.getActiveVoiceCount() == 0)
            pass("Zero-length blocks deliver their MIDI note-on/note-off instead of swallowing them");
        else
            fail("Zero-length block MIDI was lost (stuck or missing notes)");
    }

    // CC 121 Reset All Controllers: pitch bend returns to centre, sustain releases
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(110)), 0);
        dawRenderMono(proc, 12, 512, &on);
        juce::MidiBuffer bend;
        bend.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 0);
        const auto bent = dawRenderMono(proc, 30, 512, &bend);
        const double bentHz = dawFundamentalHz(bent, 7200, 7200, 48000.0, 400.0, 540.0, 1.0);
        juce::MidiBuffer reset121;
        reset121.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
        const auto unbent = dawRenderMono(proc, 30, 512, &reset121);
        const double unbentHz = dawFundamentalHz(unbent, 7200, 7200, 48000.0, 400.0, 540.0, 1.0);
        char buf[160];
        std::snprintf(buf, sizeof(buf), "bent=%.1f Hz, after CC121=%.1f Hz (A4=440, +2st=493.9)", bentHz, unbentHz);
        note(buf);
        bool ok = bentHz > 470.0 && unbentHz > 425.0 && unbentHz < 455.0
                  && dawFiniteBounded(bent) && dawFiniteBounded(unbent);

        juce::MidiBuffer off69;
        off69.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
        dawRenderMono(proc, 16, 512, &off69);
        juce::MidiBuffer pedal;
        pedal.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
        pedal.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 8);
        dawRenderMono(proc, 8, 512, &pedal);
        juce::MidiBuffer off48;
        off48.addEvent(juce::MidiMessage::noteOff(1, 48), 0);
        dawRenderMono(proc, 24, 512, &off48);
        const bool sustainedHeld = proc.getActiveVoiceCount() > 0 && proc.isSustainPedalDown();
        juce::MidiBuffer reset121b;
        reset121b.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
        dawRenderMono(proc, 16, 512, &reset121b);
        ok = ok && sustainedHeld && proc.getActiveVoiceCount() == 0 && !proc.isSustainPedalDown();
        if (ok)
            pass("CC 121 Reset All Controllers recentres pitch bend and releases the sustain pedal");
        else
            fail("CC 121 Reset All Controllers left bend/pedal stuck");
    }

    // Panic after a huge same-timestamp chord: no note-off may be dropped (stuck drone)
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        juce::MidiBuffer chord;
        for (int n = 21; n <= 100; ++n)
            chord.addEvent(juce::MidiMessage::noteOn(1, n, static_cast<juce::uint8>(127)), 0);
        chord.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 0);
        const auto sig = dawRenderMono(proc, 235, 512, &chord); // ~2.5 s
        double tailPeak = 0.0;
        for (std::size_t i = sig.size() - 12000; i < sig.size(); ++i)
            tailPeak = std::max(tailPeak, std::abs(sig[i]));
        char buf[120];
        std::snprintf(buf, sizeof(buf), "post-panic tail peak (last 0.25 s) = %.5f", tailPeak);
        note(buf);
        if (dawFiniteBounded(sig) && tailPeak < 0.01 && proc.getActiveVoiceCount() == 0)
            pass("All-notes-off after an 80-note chord damps every string (no dropped note-offs)");
        else
            fail("All-notes-off after a large chord left strings ringing (dropped note-offs)");
    }

    // Block-partition invariance at processor level (37 vs 512), wear+drive+bend on
    {
        auto renderPartition = [&](int blockSize) {
            PluginProcessor proc;
            proc.setPlayConfigDetails(0, 2, 48000.0, blockSize);
            proc.wearParam->setValueNotifyingHost(proc.wearParam->convertTo0to1(100.0f));
            proc.pitchDriftParam->setValueNotifyingHost(proc.pitchDriftParam->convertTo0to1(100.0f));
            proc.driveParam->setValueNotifyingHost(proc.driveParam->convertTo0to1(50.0f));
            proc.prepareToPlay(48000.0, blockSize);
            dispersion::MidiEvent ui;
            ui.type = dispersion::MidiEvent::NoteOn;
            ui.data1 = 60;
            ui.data2 = 100;
            proc.enqueueUiMidiEvent(ui);
            std::vector<double> out;
            juce::AudioBuffer<float> buf(2, blockSize);
            juce::MidiBuffer empty;
            juce::MidiBuffer first;
            first.addEvent(juce::MidiMessage::pitchWheel(1, 10000), 0);
            first.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 100);
            int rendered = 0;
            bool firstBlock = true;
            while (rendered < 8192)
            {
                buf.clear();
                if (firstBlock)
                {
                    // Rebase the absolute-100 note into whichever block contains it
                    juce::MidiBuffer rebased;
                    const int posInBlock = 100 - rendered;
                    if (posInBlock >= 0 && posInBlock < blockSize)
                        rebased.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), posInBlock);
                    rebased.addEvent(juce::MidiMessage::pitchWheel(1, 10000), 0);
                    proc.processBlock(buf, rebased);
                    firstBlock = false;
                }
                else
                {
                    juce::MidiBuffer m;
                    const int posInBlock = 100 - rendered;
                    if (posInBlock >= 0 && posInBlock < blockSize)
                        m.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), posInBlock);
                    proc.processBlock(buf, m);
                }
                for (int i = 0; i < blockSize && rendered < 8192; ++i, ++rendered)
                    out.push_back(0.5 * (static_cast<double>(buf.getSample(0, i))
                                         + static_cast<double>(buf.getSample(1, i))));
            }
            return out;
        };
        const auto a = renderPartition(512);
        const auto b = renderPartition(37);
        double maxDiff = 0.0;
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
            maxDiff = std::max(maxDiff, std::abs(a[i] - b[i]));
        char buf[120];
        std::snprintf(buf, sizeof(buf), "partition 512-vs-37 max sample diff = %.3g", maxDiff);
        note(buf);
        if (a.size() == b.size() && maxDiff < 1.0e-6)
            pass("Processor render is block-partition invariant (37 vs 512, wear/drive/bend on)");
        else
            fail("Processor render depends on host block size");
    }

    // Sample-rate x block-size matrix: pitch stays in tune, audio stays alive
    {
        bool ok = true;
        for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            PluginProcessor proc;
            proc.setPlayConfigDetails(0, 2, sr, 512);
            proc.prepareToPlay(sr, 512);
            juce::MidiBuffer on;
            on.addEvent(juce::MidiMessage::noteOn(1, 57, static_cast<juce::uint8>(100)), 0);
            const int blocks = static_cast<int>(sr * 0.3 / 512.0) + 1;
            const auto sig = dawRenderMono(proc, blocks, 512, &on);
            const int start = static_cast<int>(sr * 0.05);
            const int len = static_cast<int>(sr * 0.2);
            const double f = (static_cast<int>(sig.size()) > start + len)
                                 ? dawFundamentalHz(sig, start, len, sr, 205.0, 235.0, 0.5)
                                 : 0.0;
            char buf[140];
            std::snprintf(buf, sizeof(buf), "sr=%.0f A3 measured=%.2f Hz", sr, f);
            note(buf);
            ok = ok && dawFiniteBounded(sig) && f > 215.0 && f < 225.0;
        }
        if (ok)
            pass("44.1/48/96/192 kHz renders keep A3 in tune and bounded");
        else
            fail("Sample-rate matrix broke pitch or produced invalid audio");
    }

    // Mid-note parameter steps must not click (automation while ringing, no reprepare)
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        struct StepCase { const char* name; std::function<void(PluginProcessor&)> apply; };
        const std::vector<StepCase> cases {
            { "strikePos->1.0",  [](PluginProcessor& p) { p.strikePosParam->setValueNotifyingHost(p.strikePosParam->convertTo0to1(1.0f)); } },
            { "unison->50ct",    [](PluginProcessor& p) { p.unisonDetuneParam->setValueNotifyingHost(p.unisonDetuneParam->convertTo0to1(50.0f)); } },
            { "stages->8",       [](PluginProcessor& p) { p.dispersionOrderParam->setValueNotifyingHost(p.dispersionOrderParam->convertTo0to1(8.0f)); } },
            { "decay->60s",      [](PluginProcessor& p) { p.decayParam->setValueNotifyingHost(p.decayParam->convertTo0to1(60.0f)); } },
            { "damping->0%",     [](PluginProcessor& p) { p.dampingParam->setValueNotifyingHost(p.dampingParam->convertTo0to1(0.0f)); } },
            { "hardness->100%",  [](PluginProcessor& p) { p.hardnessParam->setValueNotifyingHost(p.hardnessParam->convertTo0to1(100.0f)); } },
            { "drive->100%",     [](PluginProcessor& p) { p.driveParam->setValueNotifyingHost(p.driveParam->convertTo0to1(100.0f)); } },
        };
        bool ok = true;
        for (const auto& c : cases)
        {
            proc.resetAllParametersToDefault();
            proc.reset();
            juce::MidiBuffer on;
            on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
            const auto ring = dawRenderMono(proc, 34, 512, &on);
            double prev = ring.empty() ? 0.0 : ring.back();
            c.apply(proc);
            const auto after = dawRenderMono(proc, 1, 512);
            double jump = 0.0;
            for (double v : after)
            {
                jump = std::max(jump, std::abs(v - prev));
                prev = v;
                if (jump > 0.35)
                    break;
            }
            char buf[160];
            std::snprintf(buf, sizeof(buf), "step %-16s max jump near change = %.4f", c.name, jump);
            note(buf);
            ok = ok && jump < 0.35 && dawFiniteBounded(after);
        }
        if (ok)
            pass("Mid-note parameter steps stay click-free");
        else
            fail("Mid-note parameter step clicked (unsmoothed automation)");
    }

    // Retune-heavy single blocks must stay within a generous latency bound
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
        dawRenderMono(proc, 24, 512, &on);
        auto timeOneBlock = [&](juce::MidiBuffer* midi) {
            juce::AudioBuffer<float> buf(2, 512);
            juce::MidiBuffer empty;
            const auto t0 = std::chrono::steady_clock::now();
            proc.processBlock(buf, midi != nullptr ? *midi : empty);
            const auto t1 = std::chrono::steady_clock::now();
            return std::chrono::duration<double, std::milli>(t1 - t0).count();
        };
        const double steadyMs = timeOneBlock(nullptr);
        proc.strikePosParam->setValueNotifyingHost(proc.strikePosParam->convertTo0to1(0.05f));
        const double strikeMs = timeOneBlock(nullptr);
        proc.unisonDetuneParam->setValueNotifyingHost(proc.unisonDetuneParam->convertTo0to1(40.0f));
        const double unisonMs = timeOneBlock(nullptr);
        juce::MidiBuffer bend;
        bend.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 0);
        const double bendMs = timeOneBlock(&bend);
        char buf[220];
        std::snprintf(buf, sizeof(buf), "block ms: steady=%.2f strike=%.2f unison=%.2f bend=%.2f",
                      steadyMs, strikeMs, unisonMs, bendMs);
        note(buf);
        if (strikeMs < 100.0 && unisonMs < 100.0 && bendMs < 100.0)
            pass("Retune-triggering blocks stay below 100 ms (no pathological audio-thread stall)");
        else
            fail("Retune-triggering block stalled the audio thread");
    }

    // Seeded mid-play automation/MIDI fuzz, then panic must leave silence
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        std::mt19937 rng(0xD15EA5Eu);
        std::uniform_real_distribution<float> unit(0.0f, 1.0f);
        std::uniform_int_distribution<int> noteDist(24, 96);
        const auto& params = proc.getParameters();
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(100)), 0);
        dawRenderMono(proc, 4, 256, &on);
        bool ok = true;
        bool pedal = false;
        for (int block = 0; block < 600 && ok; ++block)
        {
            if (block % 3 == 0)
            {
                for (int k = 0; k < 3; ++k)
                {
                    auto* p = params[rng() % params.size()];
                    if (p != nullptr)
                        p->setValueNotifyingHost(unit(rng));
                }
            }
            juce::MidiBuffer m;
            if (block % 37 == 0)
                m.addEvent(juce::MidiMessage::noteOn(1, noteDist(rng), static_cast<juce::uint8>(40 + static_cast<int>(rng() % 88))), 0);
            if (block % 41 == 0)
                m.addEvent(juce::MidiMessage::noteOff(1, noteDist(rng)), 0);
            if (block % 113 == 0)
                m.addEvent(juce::MidiMessage::pitchWheel(1, static_cast<int>(rng() % 16384)), 0);
            if (block % 211 == 0)
            {
                pedal = !pedal;
                m.addEvent(juce::MidiMessage::controllerEvent(1, 64, pedal ? 127 : 0), 0);
            }
            const auto sig = dawRenderMono(proc, 1, 256, &m);
            ok = dawFiniteBounded(sig);
        }
        // Let the stiffness timer/debounce fire and any redesign adopt while rendering
        dawSleepMs(1500);
        const auto adopted = dawRenderMono(proc, 40, 256);
        ok = ok && dawFiniteBounded(adopted);
        juce::MidiBuffer panic;
        panic.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
        const auto tail = dawRenderMono(proc, 48, 256, &panic);
        double tailPeak = 0.0;
        for (std::size_t i = tail.size() / 2; i < tail.size(); ++i)
            tailPeak = std::max(tailPeak, std::abs(tail[i]));
        ok = ok && dawFiniteBounded(tail) && tailPeak < 0.01 && proc.getActiveVoiceCount() == 0;
        if (ok)
            pass("Seeded automation/MIDI fuzz stays finite/bounded and panics to silence");
        else
            fail("Automation/MIDI fuzz produced invalid audio or a stuck drone");
    }

    // State/preset loads mid-note must keep note ownership consistent
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        juce::MemoryBlock baseState;
        proc.getStateInformation(baseState);
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        dawRenderMono(proc, 4, 512, &on);
        proc.transposeParam->setValueNotifyingHost(proc.transposeParam->convertTo0to1(12.0f));
        dawRenderMono(proc, 2, 512);
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        const auto rel1 = dawRenderMono(proc, 8, 512, &off);
        bool ok = dawFiniteBounded(rel1) && proc.getActiveVoiceCount() == 0;

        dawRenderMono(proc, 2, 512, &on); // retrigger, now transposed +12
        proc.setStateInformation(baseState.getData(), static_cast<int>(baseState.getSize()));
        dawRenderMono(proc, 2, 512);
        const auto rel2 = dawRenderMono(proc, 8, 512, &off);
        ok = ok && dawFiniteBounded(rel2) && proc.getActiveVoiceCount() == 0;
        if (ok)
            pass("Transpose changes and mid-note state loads keep note-off ownership correct");
        else
            fail("Mid-note state/transpose change stuck a voice");
    }

    // Parameter text must round-trip and hostile text must stay finite/in-range
    {
        PluginProcessor proc;
        bool ok = true;
        for (auto* p : proc.getParameters())
        {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p);
            if (ranged == nullptr)
            {
                ok = false;
                continue;
            }
            const auto range = ranged->getNormalisableRange();
            const float tol = std::max((range.end - range.start) * 0.0025f, range.interval * 1.6f);
            const float raws[] = { range.start, ranged->convertFrom0to1(ranged->getDefaultValue()),
                                   0.5f * (range.start + range.end), range.end };
            for (float raw : raws)
            {
                const float norm = ranged->convertTo0to1(raw);
                const juce::String text = ranged->getText(norm, 32);
                const float back = ranged->convertFrom0to1(ranged->getValueForText(text));
                if (!dispersion::isFiniteFloat(back) || std::abs(back - raw) > tol)
                {
                    char buf[200];
                    std::snprintf(buf, sizeof(buf), "param %s text '%s' -> %.4f (raw %.4f, tol %.4f)",
                                  ranged->paramID.toRawUTF8(), text.toRawUTF8(), back, raw, tol);
                    fail(buf);
                    ok = false;
                }
            }
            for (const char* hostile : { "", "abc", "NaN", "--5", "inf", "999999999999999999999" })
            {
                const float parsed = ranged->getValueForText(hostile);
                if (!dispersion::isFiniteFloat(parsed) || parsed < 0.0f || parsed > 1.0f)
                {
                    fail(std::string("hostile text escaped range for ") + ranged->paramID.toStdString());
                    ok = false;
                }
            }
        }
        if (ok)
            pass("All parameter texts round-trip and hostile text stays finite/in-range");
    }

    // Stiffness redesign racing a host reprepare (sample-rate change) must be safe
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);
        proc.stiffnessParam->setValueNotifyingHost(proc.stiffnessParam->convertTo0to1(1.0f));
        // Timer poll (<=100 ms) + worker debounce (150 ms) puts the rebuild
        // worker inside its multi-second designAll by ~300 ms. Reprepare
        // underneath it: Engine::prepare replaces every CoeffSet slot, the
        // exact ownership the in-flight designAll is writing through.
        dawSleepMs(400);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 3; ++i)
        {
            proc.prepareToPlay(i % 2 == 0 ? 96000.0 : 48000.0, 512);
            dawRenderMono(proc, 2, 512);
        }
        const auto t1 = std::chrono::steady_clock::now();
        juce::MidiBuffer on;
        on.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        double peak = 0.0;
        const auto sig = dawRenderMono(proc, 8, 512, &on, &peak);
        char buf[200];
        std::snprintf(buf, sizeof(buf), "reprepare during stiffness redesign took %.0f ms, peak=%.4f",
                      std::chrono::duration<double, std::milli>(t1 - t0).count(), peak);
        note(buf);
        if (dawFiniteBounded(sig) && peak > 0.001)
            pass("prepareToPlay during an in-flight stiffness redesign renders cleanly afterwards");
        else
            fail("prepareToPlay during stiffness redesign produced invalid audio");
    }

    //==========================================================================
    // [9] Per-parameter effect audit: every one of the 23 knobs must
    // measurably change the rendered sound from neutral fixtures. Thresholds
    // are first-principles audibility bars (relative RMS difference >= ~-20 dB,
    // decay/wobble ratios, exact gain ratios), fixed before seeing results.
    std::printf("\n[9] Per-parameter effect audit (all 23 knobs measured)\n");
    {
        PluginProcessor proc;
        proc.setPlayConfigDetails(0, 2, 48000.0, 512);
        proc.prepareToPlay(48000.0, 512);

        auto setF = [&](juce::AudioParameterFloat* p, float v) {
            if (p != nullptr)
                p->setValueNotifyingHost(p->convertTo0to1(v));
        };
        auto setI = [&](juce::AudioParameterInt* p, int v) {
            if (p != nullptr)
                p->setValueNotifyingHost(p->convertTo0to1(v));
        };
        auto settle = [&]() {
            knobRender(proc, 0.12, { { 0, juce::MidiMessage::controllerEvent(1, 120, 0) } });
        };
        auto defaults = [&]() {
            proc.resetAllParametersToDefault();
            settle();
        };
        auto evNote = [](double atSec, int note, int vel) {
            return std::pair<int, juce::MidiMessage> { static_cast<int>(atSec * 48000.0),
                                                       juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(vel)) };
        };
        bool allFinite = true;
        auto checked = [&](std::vector<double>&& s) {
            allFinite = allFinite && dawFiniteBounded(s);
            return std::move(s);
        };
        char buf[300];

        defaults();
        const auto baseA = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
        const auto baseHeld = checked(knobRender(proc, 2.2, { evNote(0.0, 57, 100) }));
        const double baseDrop = knobDropDb(baseHeld);

        auto attackCheck = [&](const char* name, juce::AudioParameterFloat* p, float lo, float hi, double thresh) {
            defaults();
            setF(p, lo);
            settle();
            const auto rLo = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            defaults();
            setF(p, hi);
            settle();
            const auto rHi = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double dLo = knobRelDiff(rLo, baseA, 0.0, 0.5);
            const double dHi = knobRelDiff(rHi, baseA, 0.0, 0.5);
            std::snprintf(buf, sizeof(buf), "%s: relDiff(min)=%.3f relDiff(max)=%.3f (need >= %.2f)", name, dLo, dHi, thresh);
            note(buf);
            if (std::max(dLo, dHi) >= thresh)
                pass(std::string(name) + " audibly changes the strike");
            else
                fail(std::string(name) + " is effectively dead (see measurements above)");
        };

        attackCheck("hardness", proc.hardnessParam, 0.0f, 100.0f, 0.10);
        attackCheck("mass", proc.massParam, 0.0f, 100.0f, 0.10);
        attackCheck("pulsePhase", proc.pulsePhaseParam, 0.0f, 100.0f, 0.10);
        attackCheck("strikePos", proc.strikePosParam, 0.0f, 1.0f, 0.15);

        // scrape: action noise in the attack window
        {
            defaults();
            setF(proc.scrapeParam, 0.0f);
            settle();
            const auto r0 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            defaults();
            setF(proc.scrapeParam, 100.0f);
            settle();
            const auto r100 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double dAtk = knobRelDiff(r100, r0, 0.0, 0.06);
            const double hf0 = knobHfRms(r0, 0.0, 0.03);
            const double hf100 = knobHfRms(r100, 0.0, 0.03);
            std::snprintf(buf, sizeof(buf), "scrape: attack relDiff=%.3f hfRms ratio(100/0)=%.2f (need relDiff >= 0.05)",
                          dAtk, hf0 > 1e-12 ? hf100 / hf0 : 0.0);
            note(buf);
            if (dAtk >= 0.05)
                pass("scrape audibly changes attack noise");
            else
                fail("scrape is effectively dead (attack noise unchanged)");
        }

        // velocity -> hardness at mid velocity
        {
            defaults();
            const auto base64 = checked(knobRender(proc, 0.4, { evNote(0.0, 57, 64) }));
            defaults();
            setF(proc.velHardnessParam, 0.0f);
            settle();
            const auto rLo = checked(knobRender(proc, 0.4, { evNote(0.0, 57, 64) }));
            defaults();
            setF(proc.velHardnessParam, 100.0f);
            settle();
            const auto rHi = checked(knobRender(proc, 0.4, { evNote(0.0, 57, 64) }));
            const double dLo = knobRelDiff(rLo, base64, 0.0, 0.4);
            const double dHi = knobRelDiff(rHi, base64, 0.0, 0.4);
            std::snprintf(buf, sizeof(buf), "velHardness: relDiff(min)=%.3f relDiff(max)=%.3f (need >= 0.10)", dLo, dHi);
            note(buf);
            if (std::max(dLo, dHi) >= 0.10)
                pass("velHardness audibly changes the strike");
            else
                fail("velHardness is effectively dead");
        }

        // dispersion stages (int)
        {
            defaults();
            setI(proc.dispersionOrderParam, 1);
            settle();
            const auto r1 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            defaults();
            setI(proc.dispersionOrderParam, 8);
            settle();
            const auto r8 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double d1 = knobRelDiff(r1, baseA, 0.0, 0.5);
            const double d8 = knobRelDiff(r8, baseA, 0.0, 0.5);
            std::snprintf(buf, sizeof(buf), "stages: relDiff(1)=%.3f relDiff(8)=%.3f (need >= 0.06)", d1, d8);
            note(buf);
            if (std::max(d1, d8) >= 0.06)
                pass("stages audibly changes the strike");
            else
                fail("stages is effectively dead");
        }

        // decay (held note, level-drop windows)
        {
            defaults();
            setF(proc.decayParam, 0.1f);
            settle();
            const auto rFast = checked(knobRender(proc, 2.2, { evNote(0.0, 57, 100) }));
            defaults();
            setF(proc.decayParam, 60.0f);
            settle();
            const auto rSlow = checked(knobRender(proc, 2.2, { evNote(0.0, 57, 100) }));
            const double dFast = knobDropDb(rFast);
            const double dSlow = knobDropDb(rSlow);
            const double atkRatio = knobRms(baseHeld, 0.0, 0.05) > 1e-12
                                        ? knobRms(rSlow, 0.0, 0.05) / knobRms(baseHeld, 0.0, 0.05)
                                        : 0.0;
            std::snprintf(buf, sizeof(buf), "decay: dropDB(0.1s)=%.1f default=%.1f (60s)=%.1f attackRatio(60s)=%.2f (need >= +10 / <= -8 / >= 0.5)", dFast, baseDrop, dSlow, atkRatio);
            note(buf);
            if (dFast >= baseDrop + 10.0 && dSlow <= baseDrop - 8.0 && atkRatio >= 0.5)
                pass("decay audibly changes release time both ways");
            else
                fail("decay range is effectively dead at one or both extremes");
        }

        // damping (held note)
        {
            defaults();
            setF(proc.dampingParam, 0.0f);
            settle();
            const auto rLo = checked(knobRender(proc, 2.2, { evNote(0.0, 57, 100) }));
            defaults();
            setF(proc.dampingParam, 100.0f);
            settle();
            const auto rHi = checked(knobRender(proc, 2.2, { evNote(0.0, 57, 100) }));
            const double dLo = knobDropDb(rLo);
            const double dHi = knobDropDb(rHi);
            std::snprintf(buf, sizeof(buf), "damping: dropDB(0%%)=%.1f default=%.1f (100%%)=%.1f (need <= -6 / >= +6)", dLo, baseDrop, dHi);
            note(buf);
            if (dLo <= baseDrop - 6.0 && dHi >= baseDrop + 6.0)
                pass("damping audibly changes release time both ways");
            else
                fail("damping range is effectively dead at one or both extremes");
        }

        // keytrack damping: high-vs-low decay tilt must flip with the knob
        {
            auto dropFor = [&](int noteNum, float kt) {
                defaults();
                setF(proc.keytrackDampParam, kt);
                settle();
                const auto r = checked(knobRender(proc, 2.2, { evNote(0.0, noteNum, 100) }));
                return knobDropDb(r);
            };
            const double loNeg = dropFor(45, -100.0f);
            const double hiNeg = dropFor(72, -100.0f);
            const double loPos = dropFor(45, 100.0f);
            const double hiPos = dropFor(72, 100.0f);
            const double swing = (hiPos - loPos) - (hiNeg - loNeg);
            std::snprintf(buf, sizeof(buf), "keytrackDamp: tilt@-100=%.1f dB tilt@+100=%.1f dB swing=%.1f (need >= 5)",
                          hiNeg - loNeg, hiPos - loPos, swing);
            note(buf);
            if (swing >= 5.0)
                pass("keytrackDamp tilts decay across the keyboard both ways");
            else
                fail("keytrackDamp tilt is effectively dead");
        }

        // drive
        {
            defaults();
            setF(proc.driveParam, 100.0f);
            settle();
            const auto r = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double d = knobRelDiff(r, baseA, 0.0, 0.5);
            std::snprintf(buf, sizeof(buf), "drive: relDiff(100 vs default 0)=%.3f (need >= 0.25)", d);
            note(buf);
            if (d >= 0.25)
                pass("drive audibly saturates");
            else
                fail("drive is effectively dead");
        }

        // asymmetry at drive=60: the two extremes must differ strongly
        {
            defaults();
            setF(proc.driveParam, 60.0f);
            setF(proc.asymmetryParam, -100.0f);
            settle();
            const auto rm = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            defaults();
            setF(proc.driveParam, 60.0f);
            setF(proc.asymmetryParam, 100.0f);
            settle();
            const auto rp = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double d = knobRelDiff(rp, rm, 0.0, 0.5);
            std::snprintf(buf, sizeof(buf), "asymmetry: relDiff(+100 vs -100 @drive60)=%.3f (need >= 0.15)", d);
            note(buf);
            if (d >= 0.15)
                pass("asymmetry audibly reshapes the driven waveform");
            else
                fail("asymmetry is effectively dead at drive 60");
        }

        // curve at drive=75: shape extremes must differ
        {
            defaults();
            setF(proc.driveParam, 75.0f);
            setF(proc.curveParam, 0.0f);
            settle();
            const auto r0 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            defaults();
            setF(proc.driveParam, 75.0f);
            setF(proc.curveParam, 100.0f);
            settle();
            const auto r100 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double d = knobRelDiff(r100, r0, 0.0, 0.5);
            std::snprintf(buf, sizeof(buf), "curve: relDiff(100 vs 0 @drive75)=%.3f (need >= 0.08)", d);
            note(buf);
            if (d >= 0.08)
                pass("curve audibly changes saturation shape under drive");
            else
                fail("curve is effectively dead under drive");
        }

        // velocity -> drive: effect must grow with strike velocity
        {
            auto relAtVel = [&](int vel) {
                defaults();
                settle();
                const auto r0 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, vel) }));
                defaults();
                setF(proc.velDriveParam, 100.0f);
                settle();
                const auto r1 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, vel) }));
                return knobRelDiff(r1, r0, 0.0, 0.5);
            };
            const double hi = relAtVel(127);
            const double lo = relAtVel(24);
            std::snprintf(buf, sizeof(buf), "velDrive: relDiff@vel127=%.3f @vel24=%.3f (need >= 0.15 and >= 3x)", hi, lo);
            note(buf);
            if (hi >= 0.15 && hi >= 3.0 * std::max(lo, 1e-6))
                pass("velDrive audibly tracks strike velocity");
            else
                fail("velDrive velocity tracking is effectively dead");
        }

        // Wear family fixtures (wear group is a master_amount design: sub-knobs
        // are measured at wear=100, wear itself at sub-knobs=100)
        auto wearFixture = [&](float wear, float pitchDrift, float dampDrift, float rateHz, double seconds) {
            defaults();
            setF(proc.wearParam, wear);
            setF(proc.pitchDriftParam, pitchDrift);
            setF(proc.dampDriftParam, dampDrift);
            setF(proc.chaosRateParam, rateHz);
            settle();
            return checked(knobRender(proc, seconds, { evNote(0.0, 57, 100) }));
        };

        {
            const auto r0 = wearFixture(0.0f, 100.0f, 100.0f, 2.0f, 2.0);
            const auto r100 = wearFixture(100.0f, 100.0f, 100.0f, 2.0f, 2.0);
            const double w0 = knobSeriesStd(knobCentsTrack(r0, 220.0, 0.2, 1.9));
            const double w100 = knobSeriesStd(knobCentsTrack(r100, 220.0, 0.2, 1.9));
            const double attrib = std::sqrt(std::max(0.0, w100 * w100 - w0 * w0));
            const double dWear = knobRelDiff(r100, r0, 0.2, 1.9);
            std::snprintf(buf, sizeof(buf), "wear: wobble wear0=%.2f ct wear100=%.2f ct attributable=%.2f ct relDiff=%.3f (need attrib >= 3 ct and relDiff >= 0.15)", w0, w100, attrib, dWear);
            note(buf);
            if (attrib >= 3.0 && dWear >= 0.15)
                pass("wear audibly modulates pitch/damping");
            else
                fail("wear is effectively dead");
        }

        {
            const auto r0 = wearFixture(100.0f, 0.0f, 0.0f, 2.0f, 2.0);
            const auto r100 = wearFixture(100.0f, 100.0f, 0.0f, 2.0f, 2.0);
            const double w0 = knobSeriesStd(knobCentsTrack(r0, 220.0, 0.2, 1.9));
            const double w100 = knobSeriesStd(knobCentsTrack(r100, 220.0, 0.2, 1.9));
            const double attrib = std::sqrt(std::max(0.0, w100 * w100 - w0 * w0));
            const double dPitch = knobRelDiff(r100, r0, 0.2, 1.9);
            std::snprintf(buf, sizeof(buf), "pitchDrift: wobble std 0%%=%.2f ct 100%%=%.2f ct attributable=%.2f ct relDiff=%.3f (need ratio >= 2.5, attrib >= 2.5 ct, relDiff >= 0.10)", w0, w100, attrib, dPitch);
            note(buf);
            if (w100 >= 2.5 * std::max(w0, 1e-6) && attrib >= 2.5 && dPitch >= 0.10)
                pass("pitchDrift audibly wobbles pitch at wear=100");
            else
                fail("pitchDrift is effectively dead at wear=100");
        }

        {
            const auto r0 = wearFixture(100.0f, 0.0f, 0.0f, 2.0f, 2.0);
            const auto r100 = wearFixture(100.0f, 0.0f, 100.0f, 2.0f, 2.0);
            const double e0 = knobEnvWobbleDb(r0, 0.2, 1.9);
            const double e100 = knobEnvWobbleDb(r100, 0.2, 1.9);
            const double envDiff = knobEnvDiffStd(r100, r0, 0.2, 1.9);
            const double dDamp = knobRelDiff(r100, r0, 0.2, 1.9);
            std::snprintf(buf, sizeof(buf), "dampDrift: envDiffStd=%.3f dB relDiff=%.3f (env raw 0%%=%.2f/100%%=%.2f dB) (need envDiff >= 0.4 dB and relDiff >= 0.08)", envDiff, dDamp, e0, e100);
            note(buf);
            if (envDiff >= 0.4 && dDamp >= 0.08)
                pass("dampDrift audibly wobbles decay at wear=100");
            else
                fail("dampDrift is effectively dead at wear=100");
        }

        {
            const auto rSlow = wearFixture(100.0f, 100.0f, 0.0f, 0.05f, 2.5);
            const auto rFast = wearFixture(100.0f, 100.0f, 0.0f, 5.0f, 2.5);
            const auto cSlow = knobCentsTrack(rSlow, 220.0, 0.2, 2.4);
            const auto cFast = knobCentsTrack(rFast, 220.0, 0.2, 2.4);
            const double seriesRate = 48000.0 / 512.0;
            const double fSlow = knobSeriesPeakHz(cSlow, seriesRate, 0.05, 15.0);
            const double fFast = knobSeriesPeakHz(cFast, seriesRate, 0.05, 15.0);
            std::snprintf(buf, sizeof(buf), "chaosRate: wobble peak 0.05Hz-setting=%.2f Hz 5Hz-setting=%.2f Hz (need >= 3x)", fSlow, fFast);
            note(buf);
            if (fFast >= 3.0 * std::max(fSlow, 0.01))
                pass("chaosRate audibly changes wobble speed");
            else
                fail("chaosRate is effectively dead");
        }

        {
            // Per-strike drift diversity: eight identical strikes of the same
            // note, separated by 1.2 s (note released at +0.65 s so the
            // damper clears the string before the next strike). Spread=0
            // reseeds the Lorenz attractor to the identical entry point for
            // every strike, so the time-aligned pitch-wobble waveforms must
            // nearly coincide; Spread=100 must decorrelate them. Metric =
            // RMS deviation of each strike's mean-removed wobble from the
            // across-strike mean waveform. (An earlier different-notes /
            // 0.45 s-spacing version measured ~45 ct of tracker cross-talk
            // from overlapping tails at BOTH spread extremes.)
            auto spreadFixture = [&](float spread) {
                defaults();
                setF(proc.wearParam, 100.0f);
                setF(proc.pitchDriftParam, 100.0f);
                setF(proc.dampDriftParam, 0.0f);
                setF(proc.chaosRateParam, 2.0f);
                setF(proc.chaosSpreadParam, spread);
                settle();
                std::vector<std::pair<int, juce::MidiMessage>> ev;
                for (int sIdx = 0; sIdx < 8; ++sIdx)
                {
                    const double t = static_cast<double>(sIdx) * 1.2;
                    ev.push_back(evNote(t, 57, 90));
                    ev.push_back({ static_cast<int>((t + 0.65) * 48000.0), juce::MidiMessage::noteOff(1, 57) });
                }
                return checked(knobRender(proc, 9.85, ev));
            };
            auto strikeDiversity = [&](const std::vector<double>& sig) {
                std::vector<std::vector<double>> waves;
                for (int sIdx = 0; sIdx < 8; ++sIdx)
                {
                    const double t = static_cast<double>(sIdx) * 1.2;
                    auto w = knobCentsTrack(sig, 220.0, t + 0.15, t + 0.55);
                    const double m = knobSeriesMean(w);
                    for (double& v : w)
                        v -= m; // remove any constant tuning offset
                    waves.push_back(std::move(w));
                }
                const std::size_t len = waves.empty() ? 0 : waves[0].size();
                if (len < 4)
                    return 0.0;
                double acc = 0.0;
                std::size_t cnt = 0;
                for (std::size_t j = 0; j < len; ++j)
                {
                    double mean = 0.0;
                    std::size_t avail = 0;
                    for (const auto& w : waves)
                    {
                        if (j < w.size())
                        {
                            mean += w[j];
                            ++avail;
                        }
                    }
                    if (avail == 0)
                        continue;
                    mean /= static_cast<double>(avail);
                    for (const auto& w : waves)
                    {
                        if (j < w.size())
                        {
                            const double d = w[j] - mean;
                            acc += d * d;
                            ++cnt;
                        }
                    }
                }
                return cnt > 0 ? std::sqrt(acc / static_cast<double>(cnt)) : 0.0;
            };
            const double v0 = strikeDiversity(spreadFixture(0.0f));
            const double v100 = strikeDiversity(spreadFixture(100.0f));
            std::snprintf(buf, sizeof(buf), "chaosSpread: per-strike wobble divergence 0%%=%.2f ct 100%%=%.2f ct (need >= 3x and >= 2 ct)", v0, v100);
            note(buf);
            if (v100 >= 3.0 * std::max(v0, 1e-6) && v100 >= 2.0)
                pass("chaosSpread audibly diversifies per-strike drift");
            else
                fail("chaosSpread is effectively dead");
        }

        // unison detune: beating depth must grow with the knob
        {
            defaults();
            setF(proc.unisonDetuneParam, 0.0f);
            settle();
            const auto r0 = checked(knobRender(proc, 1.8, { evNote(0.0, 57, 100) }));
            defaults();
            setF(proc.unisonDetuneParam, 50.0f);
            settle();
            const auto r50 = checked(knobRender(proc, 1.8, { evNote(0.0, 57, 100) }));
            const double b0 = knobEnvWobbleDb(r0, 0.3, 1.7);
            const double b50 = knobEnvWobbleDb(r50, 0.3, 1.7);
            const double d = knobRelDiff(r50, r0, 0.3, 1.8);
            std::snprintf(buf, sizeof(buf), "unison: env wobble 0ct=%.3f dB 50ct=%.3f dB relDiff=%.3f (need >= 2x and >= 0.08)", b0, b50, d);
            note(buf);
            if (b50 >= 2.0 * std::max(b0, 1e-6) && d >= 0.08)
                pass("unisonDetune audibly choruses");
            else
                fail("unisonDetune is effectively dead");
        }

        // transpose: exactly one octave at +12
        {
            defaults();
            settle();
            const auto r0 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            defaults();
            setI(proc.transposeParam, 12);
            settle();
            const auto r12 = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double f0 = dawFundamentalHz(r0, 2400, 16384, 48000.0, 205.0, 235.0, 0.25);
            const double f12 = dawFundamentalHz(r12, 2400, 16384, 48000.0, 410.0, 470.0, 0.5);
            const double ratio = f0 > 1.0 ? f12 / f0 : 0.0;
            std::snprintf(buf, sizeof(buf), "transpose: f0=%.1f Hz f(+12)=%.1f Hz ratio=%.3f (need [1.94,2.06])", f0, f12, ratio);
            note(buf);
            if (ratio >= 1.94 && ratio <= 2.06)
                pass("transpose shifts pitch exactly one octave at +12");
            else
                fail("transpose pitch ratio is wrong");
        }

        // gain: exact dB ratios at low velocity (no clamp interference)
        {
            defaults();
            settle();
            const auto r0 = checked(knobRender(proc, 0.4, { evNote(0.0, 57, 30) }));
            defaults();
            setF(proc.gainParam, -12.0f);
            settle();
            const auto rm = checked(knobRender(proc, 0.4, { evNote(0.0, 57, 30) }));
            defaults();
            setF(proc.gainParam, 12.0f);
            settle();
            const auto rp = checked(knobRender(proc, 0.4, { evNote(0.0, 57, 30) }));
            const double gap0 = knobRms(r0, 0.05, 0.4);
            const double ratioM = gap0 > 1e-12 ? knobRms(rm, 0.05, 0.4) / gap0 : 0.0;
            const double ratioP = gap0 > 1e-12 ? knobRms(rp, 0.05, 0.4) / gap0 : 0.0;
            std::snprintf(buf, sizeof(buf), "gain: ratio(-12dB)=%.3f ratio(+12dB)=%.3f (need [0.23,0.28] and >= 3.2)", ratioM, ratioP);
            note(buf);
            if (ratioM >= 0.23 && ratioM <= 0.28 && ratioP >= 3.2)
                pass("gain tracks decibels exactly");
            else
                fail("gain does not track decibels");
        }

        // reset()/CC120 must not silently drop realtime knob overrides:
        // render with hardness=100, panic, render again untouched; the second
        // render must still carry the hardness change and match the first.
        {
            defaults();
            setF(proc.hardnessParam, 100.0f);
            settle();
            const auto before = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            settle(); // CC120 -> engine reset (coeff wipe path), params untouched
            const auto after = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
            const double same = knobRelDiff(after, before, 0.0, 0.5);
            const double applied = knobRelDiff(after, baseA, 0.0, 0.5);
            std::snprintf(buf, sizeof(buf), "reset-survival: relDiff(after,before)=%.3f relDiff(after,default)=%.3f (need <= 0.05 and >= 0.10)", same, applied);
            note(buf);
            if (same <= 0.05 && applied >= 0.10)
                pass("knob overrides survive reset()/CC120");
            else
                fail("knob overrides lost after reset()/CC120 (dead until touched again)");
        }

        // stiffness (worker redesign path): inharmonicity of the 8th partial,
        // sampled on a 1 s timeline so slow designs still get caught adopting
        {
            auto inharmonicity = [&](const std::vector<double>& sig) {
                const double f1 = dawFundamentalHz(sig, 960, 16384, 48000.0, 205.0, 235.0, 0.25);
                const double f8 = dawFundamentalHz(sig, 960, 16384, 48000.0, 8.0 * f1 * 0.96, 8.0 * f1 * 1.04, 0.5);
                return (f1 > 1.0 && f8 > 1.0) ? 1200.0 * std::log2(f8 / (8.0 * f1)) : 0.0;
            };
            defaults();
            settle();
            const auto rDef = checked(knobRender(proc, 0.7, { evNote(0.0, 57, 110) }));
            const double devDef = inharmonicity(rDef);
            std::snprintf(buf, sizeof(buf), "stiffness timeline: default(0.14) dev=%.1f ct", devDef);
            note(buf);
            setF(proc.stiffnessParam, 1.0f);
            double devStiff = devDef;
            std::vector<double> rStiff;
            for (int sec = 1; sec <= 10; ++sec)
            {
                dawSleepMs(1000); // timer poll + debounce + worker design + publish/adopt
                rStiff = checked(knobRender(proc, 0.5, { evNote(0.0, 57, 110) }));
                devStiff = inharmonicity(rStiff);
                std::snprintf(buf, sizeof(buf), "stiffness timeline: t=%ds dev=%.1f ct relDiffVsDefault=%.3f",
                              sec, devStiff, knobRelDiff(rStiff, rDef, 0.0, 0.5));
                note(buf);
                if (devStiff - devDef >= 8.0)
                    break;
            }
            if (devStiff - devDef >= 8.0)
                pass("stiffness audibly stretches partials via worker redesign");
            else
                fail("stiffness is effectively dead (worker redesign never adopted)");
            defaults(); // restore param; worker redesigns back in background
        }

        if (allFinite)
            pass("All knob-audit renders finite and bounded");
        else
            fail("Knob audit produced invalid audio");
    }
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
    testJuceDspModernizationAndStateGuards();
    testDawLifeSimulation();

    std::printf("\nResult: %d failure(s)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
