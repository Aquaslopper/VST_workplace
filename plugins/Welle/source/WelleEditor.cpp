#include "WelleEditor.h"
#include <cmath>
#include <functional>

namespace
{
constexpr int kEditorWidth = 1020;
constexpr int kEditorHeight = 562;
constexpr int kHeaderH = 42;
constexpr int kWalnutW = 20;
} // namespace

class WelleEditor::ProgramBank final : public juce::Component
{
public:
    ProgramBank(PluginProcessor& p, WelleLookAndFeel& look) : processor(p), ui(look) {}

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
    // Single source of truth: WelleLookAndFeel::programPadBounds (2 rows x 6).
    juce::Rectangle<int> buttonBounds(int index) const noexcept
    {
        return WelleLookAndFeel::programPadBounds(getLocalBounds(), index);
    }

    int indexAt(juce::Point<int> pt) const noexcept
    {
        const int count = processor.getFactoryPresetCount();
        for (int i = 0; i < count; ++i)
            if (buttonBounds(i).contains(pt))
                return i;
        return -1;
    }

    PluginProcessor& processor;
    WelleLookAndFeel& ui;
    int hoveredIndex = -1;
};

class WelleEditor::MiniKeyboard final : public juce::Component
{
public:
    MiniKeyboard(PluginProcessor& owner, juce::MidiKeyboardState& state, WelleLookAndFeel& look)
        : processor(owner), keyState(state), ui(look) {}

    ~MiniKeyboard() override
    {
        releaseMouseNote();
    }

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
    static constexpr int kEndNote = 84;   // C6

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
            processor.queueKeyboardNoteOn(note, 0.85f);
            keyState.noteOn(1, note, 0.85f);
            repaint();
        }
    }

    void releaseMouseNote()
    {
        if (activeMouseNote >= 0)
        {
            processor.queueKeyboardNoteOff(activeMouseNote);
            keyState.noteOff(1, activeMouseNote, 0.0f);
            activeMouseNote = -1;
            repaint();
        }
    }

    PluginProcessor& processor;
    juce::MidiKeyboardState& keyState;
    WelleLookAndFeel& ui;
    int activeMouseNote = -1;
};

WelleEditor::WelleEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}),
      proc(processorRef),
      welleLookAndFeel()
{
    setLookAndFeel(&welleLookAndFeel);
    placeAllControls();
    applyControlSkin();

    programBank = std::make_unique<ProgramBank>(proc, welleLookAndFeel);
    addAndMakeVisible(*programBank);

    miniKeyboard = std::make_unique<MiniKeyboard>(proc, keyboardState, welleLookAndFeel);
    addAndMakeVisible(*miniKeyboard);

    setSize(kEditorWidth, kEditorHeight);
    refreshMeters();
}

WelleEditor::~WelleEditor()
{
    setLookAndFeel(nullptr);
    miniKeyboard.reset();
    programBank.reset();
}

juce::AudioProcessorParameter* WelleEditor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;
    return nullptr;
}

float WelleEditor::normaliseParam(const char* id)
{
    auto* p = findParam(id);
    return p != nullptr ? p->getValue() : 0.0f;
}

void WelleEditor::applyControlSkin()
{
    // The shared base editor creates its parameter rows with its own label
    // fonts/colours. Restyle the finished rows (and pin every slider to the
    // Welle look-and-feel) so the whole working face speaks one design.
    std::function<void(juce::Component&)> visit = [this, &visit](juce::Component& component)
    {
        for (auto* child : component.getChildren())
        {
            if (auto* label = dynamic_cast<juce::Label*>(child))
            {
                const float fontHeight = label->getFont().getHeight();
                auto* parent = label->getParentComponent();
                const bool isNameLabel = parent != nullptr
                                             && label->getY() < parent->getHeight() / 2;
                label->setFont(isNameLabel ? welleLookAndFeel.makeMediumFont(fontHeight)
                                           : welleLookAndFeel.makeRegularFont(fontHeight));
                label->setColour(juce::Label::textColourId,
                                 isNameLabel ? juce::Colour(WelleLookAndFeel::Palette::bone)
                                             : juce::Colour(WelleLookAndFeel::Palette::boneMuted));
            }
            else if (auto* slider = dynamic_cast<juce::Slider*>(child))
            {
                slider->setLookAndFeel(&welleLookAndFeel);
            }

            visit(*child);
        }
    };
    visit(*this);
}

void WelleEditor::placeAllControls()
{
    auto knob = [this](const char* id, const char* label, juce::Rectangle<int> bounds)
    {
        if (auto* p = findParam(id))
            placeControl(*p, label, bounds);
    };

    // 1. OSC 1 (x=30, w=196): wave/oct/detune/sync, pw/level/cross/pw-env
    knob("osc1_wave",   "WAVE",   { 36, 76, 42, 82 });
    knob("osc1_oct",    "OCT",    { 84, 76, 42, 82 });
    knob("osc1_detune", "DETUNE", { 132, 76, 42, 82 });
    knob("osc2_sync",   "SYNC",   { 180, 76, 42, 82 });
    knob("osc1_pw",     "PW",     { 36, 164, 42, 82 });
    knob("osc1_level",  "LEVEL",  { 84, 164, 42, 82 });
    knob("cross_mod",   "CROSS",  { 132, 164, 42, 82 });
    knob("pw_env_amt",  "PW ENV", { 180, 164, 42, 82 });

    // 2. OSC 2 (x=236, w=196)
    knob("osc2_wave",  "WAVE",  { 242, 76, 42, 82 });
    knob("osc2_semi",  "SEMI",  { 290, 76, 42, 82 });
    knob("osc2_fine",  "FINE",  { 338, 76, 42, 82 });
    knob("osc2_pw",    "PW",    { 386, 76, 42, 82 });
    knob("osc2_level", "LEVEL", { 313, 164, 42, 82 }); // centred under its module

    // 3. SUB + NOISE (x=442, w=140)
    knob("sub_level",   "SUB",   { 480, 76, 64, 82 });
    knob("noise_level", "NOISE", { 480, 164, 64, 82 });

    // 4. LFO (x=592, w=198)
    knob("lfo_rate",       "RATE",   { 598, 76, 42, 82 });
    knob("lfo_wave",       "WAVE",   { 646, 76, 42, 82 });
    knob("lfo_amt",        "AMT",    { 694, 76, 42, 82 });
    knob("lfo_dest",       "DEST",   { 742, 76, 42, 82 });
    knob("mod_amt",        "WHEEL",  { 619, 164, 42, 82 });
    knob("mod_dest",       "MW DEST", { 667, 164, 42, 82 });
    knob("aftertouch_amt", "PRESS",  { 715, 164, 42, 82 });

    // 5. MASTER (x=800, w=190)
    knob("volume",        "VOLUME",   { 806, 76, 42, 82 });
    knob("chorus",        "CHORUS",   { 854, 76, 42, 82 });
    knob("reverb",        "REVERB",   { 902, 76, 42, 82 });
    knob("width",         "WIDTH",    { 946, 76, 42, 82 });
    knob("unison",        "UNISON",   { 827, 164, 42, 82 });
    knob("unison_detune", "U.DET",    { 875, 164, 42, 82 });
    knob("reverb_time",   "RTIME",    { 923, 164, 42, 82 });

    // 6. FILTER (x=30, w=288)
    knob("cutoff",         "CUTOFF",  { 36, 280, 42, 82 });
    knob("resonance",      "RES",     { 84, 280, 42, 82 });
    knob("drive",          "DRIVE",   { 132, 280, 42, 82 });
    knob("key_track",      "KEYTRK",  { 180, 280, 42, 82 });
    knob("filter_env_amt", "ENV AMT", { 228, 280, 42, 82 });
    knob("filter_slope",   "SLOPE",   { 274, 280, 42, 82 });

    // 7. AMP ENV (x=328, w=196)
    knob("amp_attack",  "ATTACK",  { 334, 280, 42, 82 });
    knob("amp_decay",   "DECAY",   { 382, 280, 42, 82 });
    knob("amp_sustain", "SUSTAIN", { 430, 280, 42, 82 });
    knob("amp_release", "RELEASE", { 478, 280, 42, 82 });

    // 8. FILTER ENV (x=534, w=196)
    knob("filter_attack",  "ATTACK",  { 540, 280, 42, 82 });
    knob("filter_decay",   "DECAY",   { 588, 280, 42, 82 });
    knob("filter_sustain", "SUSTAIN", { 636, 280, 42, 82 });
    knob("filter_release", "RELEASE", { 684, 280, 42, 82 });

    // 9. PERF + ARP (x=740, w=250)
    knob("glide",      "GLIDE",  { 746, 280, 42, 82 });
    knob("vel_sens",   "VEL",    { 794, 280, 42, 82 });
    knob("bend_range", "BEND",   { 842, 280, 42, 82 });
    knob("transpose",  "TRANS",  { 890, 280, 42, 82 });
    knob("tune",       "TUNE",   { 938, 280, 42, 82 });
    knob("spread",     "SPREAD", { 746, 374, 42, 82 });
    knob("arp_on",     "ARP ON", { 794, 374, 42, 82 });
    knob("arp_rate",   "RATE",   { 842, 374, 42, 82 });
    knob("arp_range",  "RANGE",  { 890, 374, 42, 82 });
    knob("arp_mode",   "MODE",   { 938, 374, 42, 82 });
}

void WelleEditor::paint(juce::Graphics& g)
{
    // The Welle faceplate is drawn entirely by WelleLookAndFeel; the shared
    // base editor's hardware panel/header paint is intentionally not used.
    welleLookAndFeel.drawMainPanel(g, getLocalBounds());
    welleLookAndFeel.drawHeader(g, getLocalBounds().withHeight(kHeaderH), getAudioProcessor()->getName());

    // Tidal side rails (drawn contour depth-marks, not wooden cheeks)
    welleLookAndFeel.drawTidalRail(g, { 0, kHeaderH, kWalnutW, getHeight() - kHeaderH }, true);
    welleLookAndFeel.drawTidalRail(g, { getWidth() - kWalnutW, kHeaderH, kWalnutW, getHeight() - kHeaderH }, false);

    // Panel rivets
    welleLookAndFeel.drawRivet(g, 10.0f, 62.0f, 4.5f);
    welleLookAndFeel.drawRivet(g, static_cast<float>(getWidth() - 10), 62.0f, 4.5f);
    welleLookAndFeel.drawRivet(g, 10.0f, static_cast<float>(getHeight() - 20), 4.5f);
    welleLookAndFeel.drawRivet(g, static_cast<float>(getWidth() - 10), static_cast<float>(getHeight() - 20), 4.5f);

    // Row 1 module panels
    welleLookAndFeel.drawModuleBox(g, "OSC 1",       { 30.0f, 60.0f, 196.0f, 196.0f });
    welleLookAndFeel.drawModuleBox(g, "OSC 2",       { 236.0f, 60.0f, 196.0f, 196.0f });
    welleLookAndFeel.drawModuleBox(g, "SUB + NOISE", { 442.0f, 60.0f, 140.0f, 196.0f });
    welleLookAndFeel.drawModuleBox(g, "LFO",         { 592.0f, 60.0f, 198.0f, 196.0f });
    welleLookAndFeel.drawModuleBox(g, "MASTER",      { 800.0f, 60.0f, 190.0f, 196.0f });

    // Row 2 module panels
    welleLookAndFeel.drawModuleBox(g, "FILTER",     { 30.0f, 266.0f, 288.0f, 204.0f });
    welleLookAndFeel.drawModuleBox(g, "AMP ENV",    { 328.0f, 266.0f, 196.0f, 204.0f });
    welleLookAndFeel.drawModuleBox(g, "FILTER ENV", { 534.0f, 266.0f, 196.0f, 204.0f });
    welleLookAndFeel.drawModuleBox(g, "PERF + ARP", { 740.0f, 266.0f, 250.0f, 204.0f });

    // Envelope traces in glass wells
    welleLookAndFeel.drawAdsrDisplay(g, kAmpAdsrRect.toFloat(), ampAdsr);
    welleLookAndFeel.drawAdsrDisplay(g, kFilterEnvAdsrRect.toFloat(), filterAdsr);

    // Voice lamps (V1..V8)
    for (int i = 0; i < welle::kNumVoices; ++i)
    {
        const bool lit = (displayedVoiceMask & (1u << static_cast<uint32_t>(i))) != 0u;
        const float lx = static_cast<float>(kVoiceLedRect.getX() + 4 + i * 36);
        const float ly = static_cast<float>(kVoiceLedRect.getY() + 2);
        welleLookAndFeel.drawIndicatorLamp(g, { lx, ly, 12.0f, 12.0f }, lit);
    }

    // Live oscilloscope glass
    welleLookAndFeel.drawOscilloscope(g, kScopeRect.toFloat(), scopeSamples.data(), welle::kScopeSize);

    // Output peak meters (level is peak / +6 dBFS ceiling, 0..1).
    welleLookAndFeel.drawLevelCell(g, { 36.0f, 446.0f, 134.0f, 16.0f },
                                   juce::jlimit(0.0f, 1.0f, displayedPeakL * 0.5f), "L");
    welleLookAndFeel.drawLevelCell(g, { 176.0f, 446.0f, 134.0f, 16.0f },
                                   juce::jlimit(0.0f, 1.0f, displayedPeakR * 0.5f), "R");
}

void WelleEditor::resized()
{
    BasePluginEditor::resized();

    if (programBank)
        programBank->setBounds(30, 482, 300, 72);
    if (miniKeyboard)
        miniKeyboard->setBounds(340, 482, 650, 72);
}

void WelleEditor::refreshMeters()
{
    proc.copyOscilloscope(scopeSamples);
    displayedVoiceMask = proc.getVoiceMask();
    {
        float peakL = 0.0f;
        float peakR = 0.0f;
        proc.getOutputPeaks(peakL, peakR);
        displayedPeakL = std::max(displayedPeakL * 0.85f,
                                  (std::isfinite(peakL) ? peakL : 0.0f));
        displayedPeakR = std::max(displayedPeakR * 0.85f,
                                  (std::isfinite(peakR) ? peakR : 0.0f));
    }

    filterAdsr.attack = normaliseParam("filter_attack");
    filterAdsr.decay = normaliseParam("filter_decay");
    filterAdsr.sustain = normaliseParam("filter_sustain");
    filterAdsr.release = normaliseParam("filter_release");

    ampAdsr.attack = normaliseParam("amp_attack");
    ampAdsr.decay = normaliseParam("amp_decay");
    ampAdsr.sustain = normaliseParam("amp_sustain");
    ampAdsr.release = normaliseParam("amp_release");

    if (programBank)
        programBank->repaint();
    if (miniKeyboard)
        miniKeyboard->repaint();

    repaint(kAmpAdsrRect);
    repaint(kFilterEnvAdsrRect);
    repaint(kVoiceLedRect);
    repaint(kScopeRect);
    repaint(kMeterRect);
}
