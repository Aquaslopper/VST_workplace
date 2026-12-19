#include "Prophet5Editor.h"
#include <cmath>

namespace
{
constexpr int kEditorWidth  = 1020;
constexpr int kEditorHeight = 562;
constexpr int kHeaderH      = 42;
constexpr int kWalnutW      = 20;
} // namespace

class Prophet5Editor::ProgramBank final : public juce::Component
{
public:
    ProgramBank(PluginProcessor& p, HardwareLookAndFeel& look) : processor(p), ui(look) {}

    void paint(juce::Graphics& g) override
    {
        const int activeProg = processor.getFactoryPresetIndex();
        ui.drawProgramBank(g, getLocalBounds(), activeProg,
                           processor.getFactoryPresetName(activeProg), hoveredIndex);
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const int idx = indexAt(e.getPosition());
        if (idx != hoveredIndex)
        {
            hoveredIndex = idx;
            setMouseCursor(idx >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (hoveredIndex != -1)
        {
            hoveredIndex = -1;
            setMouseCursor(juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        const int idx = indexAt(e.getPosition());
        if (idx >= 0)
        {
            processor.setFactoryPreset(idx);
            repaint();
        }
    }

private:
    juce::Rectangle<int> buttonBounds(int index) const noexcept
    {
        const int col = index % 6;
        const int row = index / 6;
        const int padW = (getWidth() - 12 - 5 * 4) / 6;
        const int padH = 19;
        return { 6 + col * (padW + 4), 23 + row * (padH + 3), padW, padH };
    }

    int indexAt(juce::Point<int> pt) const noexcept
    {
        for (int i = 0; i < 12; ++i)
            if (buttonBounds(i).contains(pt))
                return i;
        return -1;
    }

    PluginProcessor& processor;
    HardwareLookAndFeel& ui;
    int hoveredIndex = -1;
};

class Prophet5Editor::MiniKeyboard final : public juce::Component
{
public:
    MiniKeyboard(PluginProcessor& p, juce::MidiKeyboardState& state, HardwareLookAndFeel& look)
        : processor(p), keyState(state), ui(look) {}

    ~MiniKeyboard() override
    {
        releaseMouseNote();
    }

    int getActiveMouseNote() const noexcept { return activeMouseNote; }

    void paint(juce::Graphics& g) override
    {
        ui.drawMiniKeyboard(g, getLocalBounds(), keyState);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        triggerNoteAt(e.getPosition());
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        triggerNoteAt(e.getPosition());
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        releaseMouseNote();
    }

private:
    static constexpr int kStartNote = 48; // C3
    static constexpr int kEndNote   = 84; // C6

    bool isHostNoteOn(int midiNote) const noexcept
    {
        if (midiNote < 0 || midiNote > 127)
            return false;
        if (midiNote < 64)
            return (processor.getActiveNoteMaskLo() & (uint64_t { 1 } << static_cast<unsigned>(midiNote))) != 0u;
        return (processor.getActiveNoteMaskHi() & (uint64_t { 1 } << static_cast<unsigned>(midiNote - 64))) != 0u;
    }

    static bool isBlackKey(int midiNote) noexcept
    {
        const int n = midiNote % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }

    int noteAt(juce::Point<int> pt) const noexcept
    {
        const float innerX = 3.0f;
        const float innerY = 3.0f;
        const float innerW = static_cast<float>(getWidth()) - 6.0f;
        const float innerH = static_cast<float>(getHeight()) - 6.0f;
        constexpr int kNumWhite = 22;
        const float whiteW = innerW / static_cast<float>(kNumWhite);
        const float blackW = whiteW * 0.60f;
        const float blackH = innerH * 0.62f;

        if (!juce::Rectangle<float>(innerX, innerY, innerW, innerH).contains(pt.toFloat()))
            return -1;

        // Check black keys first
        int whiteIdx = 0;
        for (int note = kStartNote; note <= kEndNote; ++note)
        {
            if (!isBlackKey(note))
            {
                ++whiteIdx;
                continue;
            }
            const float kx = innerX + static_cast<float>(whiteIdx) * whiteW - blackW * 0.5f;
            if (juce::Rectangle<float>(kx, innerY, blackW, blackH).contains(pt.toFloat()))
                return note;
        }

        // Check white keys
        whiteIdx = 0;
        for (int note = kStartNote; note <= kEndNote; ++note)
        {
            if (isBlackKey(note))
                continue;
            const float kx = innerX + static_cast<float>(whiteIdx) * whiteW;
            if (juce::Rectangle<float>(kx, innerY, whiteW, innerH).contains(pt.toFloat()))
                return note;
            ++whiteIdx;
        }

        return -1;
    }

    void triggerNoteAt(juce::Point<int> pt)
    {
        const int note = noteAt(pt);
        if (note == activeMouseNote)
            return;

        releaseMouseNote();
        if (note >= 0)
        {
            activeMouseNote = note;
            processor.pushUiNote(note, true, 0.85f);
            keyState.noteOn(1, note, 0.85f);
            repaint();
        }
    }

    void releaseMouseNote()
    {
        if (activeMouseNote >= 0)
        {
            const int note = activeMouseNote;
            activeMouseNote = -1;
            processor.pushUiNote(note, false, 0.0f);
            if (!isHostNoteOn(note))
                keyState.noteOff(1, note, 0.0f);
            repaint();
        }
    }

    PluginProcessor& processor;
    juce::MidiKeyboardState& keyState;
    HardwareLookAndFeel& ui;
    int activeMouseNote = -1;
};

Prophet5Editor::Prophet5Editor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}),
      proc(processorRef)
{
    placeAllControls();

    programBank = std::make_unique<ProgramBank>(proc, hardware());
    addAndMakeVisible(*programBank);

    miniKeyboard = std::make_unique<MiniKeyboard>(proc, proc.getKeyboardState(), hardware());
    addAndMakeVisible(*miniKeyboard);

    setSize(kEditorWidth, kEditorHeight);
    refreshMeters();
}

Prophet5Editor::~Prophet5Editor()
{
    miniKeyboard.reset();
    programBank.reset();
}

float Prophet5Editor::normaliseParam(juce::AudioProcessorParameter* param)
{
    return (param != nullptr) ? param->getValue() : 0.0f;
}

void Prophet5Editor::placeAllControls()
{
    using namespace prophet5::ParamIDs;
    using Knob = HardwareLookAndFeel::Knob;

    auto& apvts = proc.getAPVTS();

    auto knob = [this, &apvts](const char* id, const char* label, juce::Rectangle<int> bounds,
                               Knob style = Knob::Standard)
    {
        if (auto* p = apvts.getParameter(id))
            placeControl(*p, label, bounds, style, nullptr, false);
    };

    auto latch = [this, &apvts](const char* id, const char* label, juce::Rectangle<int> bounds,
                                Finish finish = Finish::Graphite)
    {
        if (auto* p = apvts.getParameter(id))
        {
            const SwitchSpec spec { id, Type::Latch, finish };
            placeControl(*p, label, bounds, Knob::Standard, &spec, false);
        }
    };

    auto toggle = [this, &apvts](const char* id, const char* label, juce::Rectangle<int> bounds)
    {
        if (auto* p = apvts.getParameter(id))
        {
            const SwitchSpec spec { id, Type::Toggle, Finish::Graphite };
            placeControl(*p, label, bounds, Knob::Standard, &spec, false);
        }
    };

    // 1. POLY-MOD (x=30, w=206)
    knob(polyFilEnv,     "FIL ENV", { 44,  74, 84, 82 }, Knob::PointerIvory);
    knob(polyOscB,       "OSC B",   { 138, 74, 84, 82 }, Knob::Standard);
    latch(polyDestFreqA, "FREQ A",  { 40,  168, 58, 74 }, Finish::Brick);
    latch(polyDestPWA,   "PW A",    { 104, 168, 58, 74 }, Finish::Ochre);
    latch(polyDestFilter,"FILTER",  { 168, 168, 58, 74 }, Finish::Ochre);

    // 2. LFO / WHEEL-MOD (x=246, w=250)
    knob(lfoFreq,       "FREQ",    { 258, 74, 72, 82 }, Knob::Standard);
    knob(lfoWave,       "WAVE",    { 335, 74, 72, 82 }, Knob::PointerIvory);
    knob(lfoAmt,        "WHEEL",   { 412, 74, 72, 82 }, Knob::Standard);
    latch(lfoDestFreqA, "FREQ A",  { 251, 168, 48, 74 }, Finish::Ochre);
    latch(lfoDestFreqB, "FREQ B",  { 299, 168, 48, 74 }, Finish::Ochre);
    latch(lfoDestPWA,   "PW A",    { 347, 168, 48, 74 }, Finish::Graphite);
    latch(lfoDestPWB,   "PW B",    { 395, 168, 48, 74 }, Finish::Graphite);
    latch(lfoDestFilter,"FILTER",  { 443, 168, 48, 74 }, Finish::Brick);

    // 3. OSCILLATOR A (x=506, w=218)
    knob(oscAFreqSemi, "FREQ",  { 522, 74, 86, 82 }, Knob::Standard);
    knob(oscAPW,       "PW",    { 622, 74, 86, 82 }, Knob::Standard);
    latch(oscASaw,     "SAW",   { 516, 168, 64, 74 }, Finish::Ivory);
    latch(oscAPulse,   "PULSE", { 583, 168, 64, 74 }, Finish::Ivory);
    toggle(oscASync,   "SYNC",  { 650, 168, 64, 74 });

    // 4. OSCILLATOR B (x=734, w=256)
    knob(oscBFreqSemi,  "FREQ",  { 744, 74, 76, 82 }, Knob::Standard);
    knob(oscBFineCents, "FINE",  { 824, 74, 76, 82 }, Knob::Standard);
    knob(oscBPW,        "PW",    { 904, 74, 76, 82 }, Knob::Standard);
    latch(oscBSaw,      "SAW",   { 739, 168, 49, 74 }, Finish::Ivory);
    latch(oscBTri,      "TRI",   { 788, 168, 49, 74 }, Finish::Ivory);
    latch(oscBPulse,    "PULSE", { 837, 168, 49, 74 }, Finish::Ivory);
    toggle(oscBLoFreq,  "LO",    { 886, 168, 49, 74 });
    toggle(oscBKeyTrack,"KBD",   { 935, 168, 49, 74 });

    // 5. MIXER & GLIDE (x=30, w=176)
    knob(mixOscA,  "OSC A", { 40,  294, 74, 82 }, Knob::Standard);
    knob(mixOscB,  "OSC B", { 122, 294, 74, 82 }, Knob::Standard);
    knob(mixNoise, "NOISE", { 40,  386, 74, 82 }, Knob::Standard);
    knob(glide,    "GLIDE", { 122, 386, 74, 82 }, Knob::Standard);

    // 6. FILTER & ENVELOPE (x=216, w=328)
    knob(cutoff,         "CUTOFF",  { 222, 294, 62, 82 }, Knob::PointerIvory);
    knob(resonance,      "RES",     { 284, 294, 58, 82 }, Knob::Standard);
    knob(filterEnvAmt,   "ENV AMT", { 342, 294, 60, 82 }, Knob::Standard);
    knob(filterKeyTrack, "KBD TRK", { 402, 294, 58, 82 }, Knob::Standard);
    knob(filAttack,      "ATTACK",  { 224, 386, 76, 82 }, Knob::Standard);
    knob(filDecay,       "DECAY",   { 302, 386, 76, 82 }, Knob::Standard);
    knob(filSustain,     "SUSTAIN", { 380, 386, 76, 82 }, Knob::Standard);
    knob(filRelease,     "RELEASE", { 458, 386, 76, 82 }, Knob::Standard);

    // 7. AMPLIFIER (x=554, w=224)
    knob(ampAttack,    "ATTACK",  { 560, 294, 66, 82 }, Knob::Standard);
    knob(ampDecay,     "DECAY",   { 628, 294, 66, 82 }, Knob::Standard);
    knob(ampSustain,   "SUSTAIN", { 560, 386, 68, 82 }, Knob::Standard);
    knob(ampRelease,   "RELEASE", { 630, 386, 68, 82 }, Knob::Standard);
    knob(velocitySens, "VELOC",   { 700, 386, 68, 82 }, Knob::Standard);

    // 8. MASTER & OUTPUT (x=788, w=202)
    knob(masterTune,   "TUNE",    { 794, 294, 62, 82 }, Knob::Standard);
    knob(vintageDrift, "VINTAGE", { 858, 294, 62, 82 }, Knob::PointerBrown);
    knob(masterVolume, "VOLUME",  { 922, 294, 62, 82 }, Knob::SilverRed);
    latch(unison,      "UNISON",  { 794, 392, 54, 74 }, Finish::Brick);
    knob(unisonDetune, "SPREAD",  { 850, 386, 62, 82 }, Knob::Standard);
}

void Prophet5Editor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    // Classic Sequential Circuits American Black Walnut side cheeks
    hardware().drawWalnutCheek(g, { 0, kHeaderH, kWalnutW, getHeight() - kHeaderH }, true);
    hardware().drawWalnutCheek(g, { getWidth() - kWalnutW, kHeaderH, kWalnutW, getHeight() - kHeaderH }, false);

    // Corner panel mounting screws
    hardware().drawScrew(g, 10.0f, 62.0f, 4.5f);
    hardware().drawScrew(g, 10.0f, static_cast<float>(getHeight() - 20), 4.5f);
    hardware().drawScrew(g, static_cast<float>(getWidth() - 10), 62.0f, 4.5f);
    hardware().drawScrew(g, static_cast<float>(getWidth() - 10), static_cast<float>(getHeight() - 20), 4.5f);

    // Row 1 Sequential Module Boxes
    hardware().drawModuleBox(g, "POLY-MOD",      30,  66, 206, 194, 88);
    hardware().drawModuleBox(g, "LFO / MOD",     246, 66, 250, 194, 92);
    hardware().drawModuleBox(g, "OSCILLATOR A",  506, 66, 218, 194, 112);
    hardware().drawModuleBox(g, "OSCILLATOR B",  734, 66, 256, 194, 112);

    // Row 2 Sequential Module Boxes
    hardware().drawModuleBox(g, "MIXER",             30,  286, 176, 192, 68);
    hardware().drawModuleBox(g, "FILTER & ENV",      216, 286, 328, 192, 108);
    hardware().drawModuleBox(g, "AMPLIFIER ENV",     554, 286, 224, 192, 114);
    hardware().drawModuleBox(g, "MASTER & VOICES",   788, 286, 202, 192, 124);

    // Live CRT ADSR curves
    hardware().drawADSRDisplay(g, kFilterAdsrRect.toFloat(), filterAdsr);
    hardware().drawADSRDisplay(g, kAmpAdsrRect.toFloat(), ampAdsr);

    // 5-Voice Hardware LEDs (V1 .. V5)
    g.setColour(juce::Colour(0xFF9F9A8E));
    g.setFont(hardware().makeBoldFont(8.5f));
    g.drawText("VOICES 1-5", kVoiceLedRect.getX(), kVoiceLedRect.getY() - 11, kVoiceLedRect.getWidth(), 11,
               juce::Justification::centred, false);

    for (int i = 0; i < prophet5::kNumVoices; ++i)
    {
        const bool lit = (displayedVoiceMask & (1u << static_cast<uint32_t>(i))) != 0u;
        const float lx = static_cast<float>(kVoiceLedRect.getX() + 2 + i * 14);
        const float ly = static_cast<float>(kVoiceLedRect.getY() + 3);
        hardware().drawIndicatorLamp(g, { lx, ly, 12.0f, 12.0f }, lit, juce::Colour(0xFFE44C35));
    }

    // Live amber phosphor oscilloscope
    hardware().drawOscilloscope(g, kScopeRect.toFloat(), scopeSamples.data(), prophet5::kScopeSize);
}

void Prophet5Editor::resized()
{
    BasePluginEditor::resized();

    if (programBank)
        programBank->setBounds(30, 486, 284, 66);
    if (miniKeyboard)
        miniKeyboard->setBounds(324, 486, 666, 66);
}

void Prophet5Editor::refreshMeters()
{
    using namespace prophet5::ParamIDs;
    auto& apvts = proc.getAPVTS();

    auto adsrDiff = [](const HardwareLookAndFeel::ADSR& a, const HardwareLookAndFeel::ADSR& b) noexcept
    {
        return a.attack != b.attack || a.decay != b.decay || a.sustain != b.sustain || a.release != b.release;
    };

    proc.getEngine().copyOscilloscope(scopeSamples);
    displayedVoiceMask = proc.getEngine().getVoiceMask();

    filterAdsr.attack  = normaliseParam(apvts.getParameter(filAttack));
    filterAdsr.decay   = normaliseParam(apvts.getParameter(filDecay));
    filterAdsr.sustain = normaliseParam(apvts.getParameter(filSustain));
    filterAdsr.release = normaliseParam(apvts.getParameter(filRelease));

    ampAdsr.attack  = normaliseParam(apvts.getParameter(ampAttack));
    ampAdsr.decay   = normaliseParam(apvts.getParameter(ampDecay));
    ampAdsr.sustain = normaliseParam(apvts.getParameter(ampSustain));
    ampAdsr.release = normaliseParam(apvts.getParameter(ampRelease));

    const int progIdx = proc.getFactoryPresetIndex();
    if (!metersInitialized || progIdx != lastProgramIndex)
    {
        lastProgramIndex = progIdx;
        if (programBank)
            programBank->repaint();
    }

    const uint64_t hostLo = proc.getActiveNoteMaskLo();
    const uint64_t hostHi = proc.getActiveNoteMaskHi();
    if (!metersInitialized || hostLo != lastHostNoteLo || hostHi != lastHostNoteHi)
    {
        lastHostNoteLo = hostLo;
        lastHostNoteHi = hostHi;
        auto& keyState = proc.getKeyboardState();
        const int uiNote = miniKeyboard ? miniKeyboard->getActiveMouseNote() : -1;
        for (int note = 48; note <= 84; ++note)
        {
            const bool hostOn = (note < 64)
                                    ? ((hostLo & (uint64_t { 1 } << static_cast<unsigned>(note))) != 0u)
                                    : ((hostHi & (uint64_t { 1 } << static_cast<unsigned>(note - 64))) != 0u);
            if (hostOn || note == uiNote)
                keyState.noteOn(1, note, 0.85f);
            else
                keyState.noteOff(1, note, 0.0f);
        }
        if (miniKeyboard)
            miniKeyboard->repaint();
    }

    if (!metersInitialized || adsrDiff(filterAdsr, lastFilterAdsr))
    {
        lastFilterAdsr = filterAdsr;
        repaint(kFilterAdsrRect.expanded(1, 2));
    }
    if (!metersInitialized || adsrDiff(ampAdsr, lastAmpAdsr))
    {
        lastAmpAdsr = ampAdsr;
        repaint(kAmpAdsrRect.expanded(1, 2));
    }
    if (!metersInitialized || displayedVoiceMask != lastVoiceMask)
    {
        lastVoiceMask = displayedVoiceMask;
        repaint(kVoiceLedRect.expanded(6));
    }
    if (!metersInitialized || scopeSamples != lastScopeSamples)
    {
        lastScopeSamples = scopeSamples;
        repaint(kScopeRect.expanded(1, 2));
    }
    metersInitialized = true;
}
