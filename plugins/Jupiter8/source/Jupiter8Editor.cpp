#include "Jupiter8Editor.h"
#include "PluginProcessor.h"
#include <cmath>
#include <memory>
#include <atomic>

// ===========================================================================
// Jupiter-8 faithful layout editor
// Uses only HardwareLookAndFeel / BasePluginEditor primitives so DAW
// context menus, host automation and the preset bar keep working.
// ===========================================================================

namespace
{
const juce::Colour kOrOrange  { 0xFFE87830 };
const juce::Colour kSeamDark  { 0xFF151412 };

constexpr int kWidth  = 1960;
constexpr int kHeight = 620;

// BasePluginEditor draws its header in the top 42 px.
constexpr int kTabY        = 46;   // orange section tabs
constexpr int kTabH        = 28;
constexpr int kUpperTop    = 84;   // first control row
constexpr int kGrooveY     = 250;
constexpr int kLowerTitleY = 258;
constexpr int kLowerTop    = 280;
constexpr int kKeyGrooveY  = 374;
constexpr int kKeyY        = 386;
constexpr int kKeyH        = 220;

// The wider 54 px modules make the physical knob face roughly 40 px across,
// while the taller fader rows provide a more usable throw.
constexpr int kColW = 54;
constexpr int kGap  = 4;
constexpr int kRowK = 70;   // knob
constexpr int kRowC = 66;   // choice knob
constexpr int kRowT = 58;   // toggle lever
constexpr int kRowF = 132;  // vertical fader

struct Sec { int x, w; const char* name; };

constexpr Sec kUpper[] = {
    {    4, 112, "LFO"           }, // 2 cols
    {  116, 228, "VCO MODULATOR" }, // 4 cols
    {  344, 170, "VCO-1"         }, // 3 cols
    {  514, 228, "VCO-2"         }, // 4 cols
    {  742,  62, "VCO-1\nVCO-2" }, // 1 col
    {  804,  62, "HPF"           }, // 1 col
    {  866, 402, "VCF"           }, // 7 cols
    { 1268, 112, "VCA"           }, // 2 cols
    { 1380, 286, "ENV-1"         }, // 5 cols
    { 1666, 286, "ENV-2"         }, // 5 cols
};

constexpr Sec kLower[] = {
    {    4, 260, "PORTAMENTO" },
    {  264, 260, "BEND"       },
    {  524, 196, "ASSIGN"     },
    {  720, 418, "ARPEGGIO"   },
    { 1138, 196, "CHORUS"     },
    { 1334, 422, "MASTER"     },
    { 1756, 196, "MODULATION" },
};

constexpr int kUpperCount = static_cast<int>(std::size(kUpper));
constexpr int kLowerCount = static_cast<int>(std::size(kLower));

int centredX(const Sec& sec, int contentW)
{
    return sec.x + (sec.w - contentW) / 2;
}

class ChoiceButtonStrip final : public juce::Component,
                                private juce::AudioProcessorParameter::Listener
{
public:
    ChoiceButtonStrip(juce::AudioProcessorParameter& p, HardwareLookAndFeel& ui,
                      juce::String title, juce::StringArray labels,
                      HardwareLookAndFeel::Finish buttonFinish)
        : parameter(p), hardware(ui), heading(std::move(title)), choices(std::move(labels)), finish(buttonFinish)
    {
        parameter.addListener(this);
        selected.store(indexFromValue(parameter.getValue()), std::memory_order_relaxed);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    ~ChoiceButtonStrip() override { parameter.removeListener(this); }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        g.setColour(juce::Colour(0xFFE9E2D2));
        g.setFont(hardware.makeBoldFont(10.0f));
        g.drawText(heading, area.removeFromTop(15), juce::Justification::centred, false);
        const int count = choices.size();
        if (count <= 0) return;
        const int gap = 2;
        const int width = (area.getWidth() - gap * (count - 1)) / count;
        const int active = selected.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
        {
            const juce::Rectangle<float> button(static_cast<float>(area.getX() + i * (width + gap)),
                static_cast<float>(area.getY()), static_cast<float>(width), static_cast<float>(area.getHeight()));
            hardware.drawLatch(g, button, finish, active == i, false, false);
            g.setColour(active == i ? juce::Colour(0xFFFFF3D7) : juce::Colour(0xFFDED8CA));
            g.setFont(hardware.makeBoldFont(width < 36 ? 7.5f : 9.0f));
            g.drawFittedText(choices[i], button.toNearestInt().reduced(1, 2).withTrimmedTop(18),
                             juce::Justification::centred, 1);
        }
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const int count = choices.size();
        if (count <= 1) return;
        const int gap = 2;
        const int width = (getWidth() - gap * (count - 1)) / count;
        if (width <= 0) return;
        const int i = juce::jlimit(0, count - 1, event.x / (width + gap));
        parameter.beginChangeGesture();
        parameter.setValueNotifyingHost(static_cast<float>(i) / static_cast<float>(count - 1));
        parameter.endChangeGesture();
        selected.store(i, std::memory_order_relaxed);
        repaint();
    }

private:
    int indexFromValue(float value) const noexcept
    {
        return juce::jlimit(0, juce::jmax(0, choices.size() - 1),
                            juce::roundToInt(value * static_cast<float>(juce::jmax(0, choices.size() - 1))));
    }

    void parameterValueChanged(int, float newValue) override
    {
        selected.store(indexFromValue(newValue), std::memory_order_relaxed);
        repaint();
    }
    void parameterGestureChanged(int, bool) override {}

    juce::AudioProcessorParameter& parameter;
    HardwareLookAndFeel& hardware;
    juce::String heading;
    juce::StringArray choices;
    HardwareLookAndFeel::Finish finish;
    std::atomic<int> selected { 0 };
};

class VirtualKeyboardInput final : public juce::Component
{
public:
    VirtualKeyboardInput(juce::MidiKeyboardState& state, PluginProcessor& synth,
                         juce::Component& repaintTarget)
        : keyboard(state), processor(synth), target(repaintTarget)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    ~VirtualKeyboardInput() override { releaseActiveNote(); }

    void mouseDown(const juce::MouseEvent& event) override { setActiveNote(noteAt(event.position)); }
    void mouseDrag(const juce::MouseEvent& event) override { setActiveNote(noteAt(event.position)); }
    void mouseUp(const juce::MouseEvent&) override { releaseActiveNote(); }

private:
    static bool isBlackKey(int note) noexcept
    {
        const int pitch = note % 12;
        return pitch == 1 || pitch == 3 || pitch == 6 || pitch == 8 || pitch == 10;
    }

    int noteAt(juce::Point<float> point) const noexcept
    {
        constexpr int firstNote = 36; // C2
        constexpr int lastNote = 84;  // C6
        constexpr int whiteCount = 29;
        const float innerX = 3.0f;
        const float innerY = 3.0f;
        const float innerW = static_cast<float>(getWidth()) - 6.0f;
        const float innerH = static_cast<float>(getHeight()) - 6.0f;
        const float whiteW = innerW / static_cast<float>(whiteCount);
        const float keyTop = innerY + 7.0f;
        const float keyHeight = innerH - 7.0f;
        if (innerW <= 0.0f || point.x < innerX || point.x >= innerX + innerW
            || point.y < keyTop || point.y >= keyTop + keyHeight)
            return -1;

        int whiteIndex = 0;
        const float blackW = whiteW * 0.68f;
        const float blackH = keyHeight * 0.62f;
        for (int note = firstNote; note <= lastNote; ++note)
        {
            if (isBlackKey(note))
            {
                const float left = innerX + static_cast<float>(whiteIndex) * whiteW - blackW * 0.5f;
                if (point.y < keyTop + blackH && point.x >= left && point.x < left + blackW)
                    return note;
            }
            else
                ++whiteIndex;
        }

        const int targetWhite = juce::jlimit(0, whiteCount - 1,
            static_cast<int>((point.x - innerX) / whiteW));
        whiteIndex = 0;
        for (int note = firstNote; note <= lastNote; ++note)
            if (!isBlackKey(note) && whiteIndex++ == targetWhite)
                return note;
        return -1;
    }

    void setActiveNote(int note)
    {
        if (note == activeNote) return;
        releaseActiveNote();
        if (note >= 0)
        {
            activeNote = note;
            keyboard.noteOn(1, note, 1.0f);
            processor.enqueueKeyboardNote(note, 1.0f, true);
        }
        target.repaint();
    }

    void releaseActiveNote()
    {
        if (activeNote >= 0)
        {
            keyboard.noteOff(1, activeNote, 0.0f);
            processor.enqueueKeyboardNote(activeNote, 0.0f, false);
            activeNote = -1;
            target.repaint();
        }
    }

    juce::MidiKeyboardState& keyboard;
    PluginProcessor& processor;
    juce::Component& target;
    int activeNote = -1;
};
} // namespace

// ---------------------------------------------------------------------------
Jupiter8Editor::Jupiter8Editor(juce::AudioProcessor& proc)
    : BasePluginEditor(proc, CustomPanel{}),
      processor(static_cast<PluginProcessor&>(proc))
{
    using Knob = HardwareLookAndFeel::Knob;

    const int y   = kUpperTop;
    const int y2  = y + kRowK + kGap;
    const int dy  = kLowerTop;

    // ======================================================================
    // UPPER ROW
    // ======================================================================

    // --- LFO --------------------------------------------------------------
    {
        const Sec& s = kUpper[0];
        placeKnob  ("lfo_rate",       "Rate",       { s.x,      y,  kColW, kRowK }, Knob::FlutedSilver);
        placeKnob  ("env2_lfo_delay", "Delay Time", { s.x + 58, y,  kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("lfo_wave",       "Wave",       { s.x,      y2, kColW, kRowC });
    }

    // --- VCO MODULATOR ----------------------------------------------------
    {
        const Sec& s = kUpper[1];
        placeFader ("vco_lfo_mod", "LFO",    { s.x,       y,  kColW, kRowF });
        placeFader ("vco_env_mod", "ENV",    { s.x + 58,  y,  kColW, kRowF });
        placeChoice("vco_mod_sw",  "Switch", { s.x + 116,  y,  kColW, kRowC });
        placeChoice("pwm_mode",    "Mode",   { s.x + 116,  y2, kColW, kRowC });
        placeFader ("pwm",         "PWM",    { s.x + 174, y,  kColW, kRowF });
    }

    // --- VCO-1 ------------------------------------------------------------
    {
        const Sec& s = kUpper[2];
        placeKnob  ("cross_mod",  "Cross Mod", { s.x,       y, kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("vco1_range", "Range",     { s.x + 58,  y, kColW, kRowC });
        placeChoice("vco1_wave",  "Waveform",  { s.x + 116,  y, kColW, kRowC });
    }

    // --- VCO-2 ------------------------------------------------------------
    {
        const Sec& s = kUpper[3];
        placeToggle("vco2_low",   "Low Freq", { s.x,       y,  kColW, kRowT });
        placeToggle("vco2_sync",  "Sync",     { s.x,       y2, kColW, kRowT });
        placeChoice("vco2_range", "Range",    { s.x + 58,  y,  kColW, kRowC });
        placeKnob  ("vco2_fine",  "Fine",     { s.x + 116,  y,  kColW, kRowK }, Knob::FlutedSilver);
        placeKnob  ("vco2_sub",   "Sub",      { s.x + 116,  y2, kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("vco2_wave",  "Waveform", { s.x + 174, y,  kColW, kRowC });
    }

    // --- VCO-1 / VCO-2 ----------------------------------------------------
    {
        const Sec& s = kUpper[4];
        const int  x = centredX(s, kColW);
        placeKnob("vco1_level", "VCO-1", { x, y,  kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("vco2_level", "VCO-2", { x, y2, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- HPF --------------------------------------------------------------
    {
        const Sec& s = kUpper[5];
        placeFader("hpf_cutoff", "Cutoff", { centredX(s, kColW), y, kColW, kRowF });
    }

    // --- VCF --------------------------------------------------------------
    {
        const Sec& s = kUpper[6];
        const int  x = centredX(s, kColW * 7 + kGap * 6);
        placeFader ("vcf_cutoff",  "Cutoff",    { x,       y, kColW, kRowF });
        placeFader ("vcf_reso",    "Resonance", { x + 58,  y, kColW, kRowF });
        placeToggle("vcf_slope",   "Slope",     { x + 116,  y, kColW, kRowT });
        placeFader ("vcf_env_mod", "ENV Mod",   { x + 174, y, kColW, kRowF });
        placeChoice("vcf_env_sel", "ENV Sel",   { x + 232, y, kColW, kRowC });
        placeFader ("vcf_lfo_mod", "LFO Mod",   { x + 290, y, kColW, kRowF });
        placeFader ("vcf_key",     "Key Flw",   { x + 348, y, kColW, kRowF });
    }

    // --- VCA --------------------------------------------------------------
    {
        const Sec& s = kUpper[7];
        placeFader ("vca_level", "Level",   { s.x,      y, kColW, kRowF });
        placeChoice("vca_lfo",   "LFO Mod", { s.x + 58, y, kColW, kRowC });
    }

    // --- ENV-1 ------------------------------------------------------------
    {
        const Sec& s = kUpper[8];
        placeFader ("env1_a",   "A",        { s.x,       y,  kColW, kRowF });
        placeFader ("env1_d",   "D",        { s.x + 58,  y,  kColW, kRowF });
        placeFader ("env1_s",   "S",        { s.x + 116,  y,  kColW, kRowF });
        placeFader ("env1_r",   "R",        { s.x + 174, y,  kColW, kRowF });
        placeToggle("env1_key", "Key Flw",  { s.x + 232, y,  kColW, kRowT });
        placeToggle("env1_pol", "Polarity", { s.x + 232, y2, kColW, kRowT });
    }

    // --- ENV-2 ------------------------------------------------------------
    {
        const Sec& s = kUpper[9];
        placeFader ("env2_a",   "A",       { s.x,       y, kColW, kRowF });
        placeFader ("env2_d",   "D",       { s.x + 58,  y, kColW, kRowF });
        placeFader ("env2_s",   "S",       { s.x + 116,  y, kColW, kRowF });
        placeFader ("env2_r",   "R",       { s.x + 174, y, kColW, kRowF });
        placeToggle("env2_key", "Key Flw", { s.x + 232, y, kColW, kRowT });
    }

    // ======================================================================
    // LOWER ROW
    // ======================================================================

    // --- PORTAMENTO -------------------------------------------------------
    {
        const Sec& s = kLower[0];
        const int  x = centredX(s, kColW * 2 + kGap);
        placeToggle("porta_on",   "On",   { x,      dy, kColW, kRowT });
        placeKnob  ("porta_time", "Time", { x + 58, dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- BEND -------------------------------------------------------------
    {
        const Sec& s = kLower[1];
        const int x = centredX(s, kColW * 2 + kGap);
        placeKnob("bend_pitch", "Bend Range", { x, dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("bend_filter", "Filter Bend", { x + 58, dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- ASSIGN -----------------------------------------------------------
    {
        const Sec& s = kLower[2];
        if (auto* parameter = findParam("assigner"))
        {
            selectorButtons[0] = std::make_unique<ChoiceButtonStrip>(*parameter, hardware(), "MODE",
                juce::StringArray { "MONO", "UNI", "POLY-1", "POLY-2" }, HardwareLookAndFeel::Finish::Ochre);
            addAndMakeVisible(*selectorButtons[0]);
            selectorButtons[0]->setBounds(s.x + 8, dy, s.w - 16, 64);
        }
    }

    // --- ARPEGGIO ---------------------------------------------------------
    {
        const Sec& s = kLower[3];
        const int x = s.x + 8;
        placeToggle("arp_on",   "On",   { x,      dy, kColW, kRowT });
        placeKnob  ("arp_rate", "Rate", { x + 58, dy, kColW, kRowK }, Knob::FlutedSilver);
        if (auto* parameter = findParam("arp_range"))
        {
            selectorButtons[1] = std::make_unique<ChoiceButtonStrip>(*parameter, hardware(), "RANGE",
                juce::StringArray { "1", "2", "3", "4" }, HardwareLookAndFeel::Finish::Ochre);
            addAndMakeVisible(*selectorButtons[1]);
            selectorButtons[1]->setBounds(x + 120, dy, 128, 64);
        }
        if (auto* parameter = findParam("arp_mode"))
        {
            selectorButtons[2] = std::make_unique<ChoiceButtonStrip>(*parameter, hardware(), "MODE",
                juce::StringArray { "UP", "DOWN", "U&D", "RND" }, HardwareLookAndFeel::Finish::Ivory);
            addAndMakeVisible(*selectorButtons[2]);
            selectorButtons[2]->setBounds(x + 254, dy, 154, 64);
        }
    }

    // --- CHORUS -----------------------------------------------------------
    {
        const Sec& s = kLower[4];
        placeChoice("chorus", "Mode", { centredX(s, kColW), dy, kColW, kRowC });
    }

    // --- MASTER -----------------------------------------------------------
    {
        const Sec& s = kLower[5];
        const int  x = centredX(s, kColW * 4 + kGap * 3);
        placeKnob("tune",     "Tune",   { x,       dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("volume",   "Volume", { x + 58,  dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("mod_rise", "Rise",   { x + 116,  dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- MODULATION -------------------------------------------------------
    {
        const Sec& s = kLower[6];
        const int x = centredX(s, kColW * 2 + kGap);
        placeKnob("mod_vco", "VCO", { x, dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("mod_vcf", "VCF", { x + 58, dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // Hardware bender/modulation bay. These controls bind to the existing
    // parameters driven by incoming MIDI pitch wheel and modulation wheel.
    placeFader("bend_pitch", "Pitch Bend", { 12, 408, 50, 176 });
    placeFader("bend_filter", "Filter Bend", { 64, 408, 50, 176 });
    placeFader("mod_vco", "VCO Mod", { 116, 408, 50, 176 });
    placeFader("mod_vcf", "VCF Mod", { 168, 408, 50, 176 });

    // Real effect panel controls from the Jupiter-8 software reference:
    // three type selectors over Tone/Time/Time and Depth/Level/Level rows.
    constexpr int fxX = kWidth - 252 + 4;
    constexpr int fxY = 404;
    constexpr int fxCol = 82;
    constexpr int fxW = 76;
    constexpr int fxSelectorH = 58;
    constexpr int fxH = 64;
    placeChoice("effect_type", "Effect", { fxX, fxY, fxW, fxSelectorH });
    placeChoice("delay_type", "Delay", { fxX + fxCol, fxY, fxW, fxSelectorH });
    placeChoice("reverb_type", "Reverb", { fxX + 2 * fxCol, fxY, fxW, fxSelectorH });
    placeKnob("effect_tone", "Tone", { fxX, fxY + fxSelectorH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("delay_time", "Time", { fxX + fxCol, fxY + fxSelectorH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("reverb_time", "Time", { fxX + 2 * fxCol, fxY + fxSelectorH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("effect_depth", "Depth", { fxX, fxY + fxSelectorH + fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("delay_level", "Level", { fxX + fxCol, fxY + fxSelectorH + fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("reverb_level", "Level", { fxX + 2 * fxCol, fxY + fxSelectorH + fxH, fxW, fxH }, Knob::FlutedSilver);

    keyboardInput = std::make_unique<VirtualKeyboardInput>(keyboardState, processor, *this);
    addAndMakeVisible(*keyboardInput);
    keyboardInput->setBounds(230, kKeyY, kWidth - 510, kKeyH);

    // Jupiter panel is a hardware faceplate, not a DAW preset browser.
    setPanelValueLabelsVisible(false);
    setPresetBarVisible(false);
    setSize(kWidth, kHeight);
}

// ---------------------------------------------------------------------------
// Parameter lookup by string ID
// ---------------------------------------------------------------------------
juce::AudioProcessorParameter* Jupiter8Editor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;

    return nullptr;
}

void Jupiter8Editor::placeKnob(const juce::String& id, const juce::String& label,
                               juce::Rectangle<int> bounds, HardwareLookAndFeel::Knob style)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, style);
}

void Jupiter8Editor::placeFader(const juce::String& id, const juce::String& label,
                                juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard, nullptr, true);
}

void Jupiter8Editor::placeToggle(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds)
{
    static const SwitchSpec toggleSpec { {}, Type::Toggle };

    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard, &toggleSpec);
}

void Jupiter8Editor::placeChoice(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::SilverRed);
}

// ---------------------------------------------------------------------------
// Chrome
// ---------------------------------------------------------------------------
void Jupiter8Editor::drawOrangeTab(juce::Graphics& g, int x, int y, int w, int h,
                                      const juce::String& text)
{
    const auto r = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                          static_cast<float>(w), static_cast<float>(h));
    // Cast shadow, warm enamel gradient and a fine rolled-metal highlight.
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillRoundedRectangle(r.translated(0.0f, 3.0f), 2.5f);
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xFFFF9A45), r.getCentreX(), r.getY(),
                                           juce::Colour(0xFFCE4F14), r.getCentreX(), r.getBottom(), false));
    g.fillRoundedRectangle(r, 2.5f);
    g.setColour(juce::Colour(0xFFFFBE78).withAlpha(0.75f));
    g.drawHorizontalLine(y + 1, x + 3.0f, x + w - 3.0f);
    g.setColour(juce::Colour(0xFF7F2D0B));
    g.drawRoundedRectangle(r, 2.5f, 0.8f);
    g.setColour(juce::Colours::white);
    g.setFont(hardware().makeBoldFont(12.5f));
    g.drawFittedText(text, x + 2, y + 1, w - 4, h - 2, juce::Justification::centred, 2, 0.8f);
}

// ---------------------------------------------------------------------------
// Paint — panel furniture above the shared BasePluginEditor background/header
// ---------------------------------------------------------------------------
void Jupiter8Editor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);   // hardware panel + header + preset bar area

    // Recessed program display and the Jupiter's unmistakable colored patch keys.
    {
        const juce::Rectangle<float> bezel(static_cast<float>((kWidth - 420) / 2), 5.0f, 420.0f, 32.0f);
        juce::ColourGradient metal(juce::Colour(0xFF77746D), bezel.getX(), bezel.getY(),
                                   juce::Colour(0xFF292824), bezel.getX(), bezel.getBottom(), false);
        g.setGradientFill(metal);
        g.fillRoundedRectangle(bezel, 3.0f);
        g.setColour(juce::Colours::black.withAlpha(0.8f));
        g.drawRoundedRectangle(bezel, 3.0f, 1.0f);
        g.setColour(juce::Colour(0xFF090A0B));
        g.fillRoundedRectangle(bezel.reduced(5.0f), 2.0f);
        g.setColour(juce::Colour(0xFFFFA43C));
        g.setFont(hardware().makeBoldFont(15.0f));
        g.drawText("PD Jupiter Glide", juce::Rectangle<int>(628, 8, 320, 24),
                   juce::Justification::centredLeft, true);
        for (int i = 0; i < 2; ++i)
        {
            const int bx = static_cast<int>(bezel.getRight()) - 74 + i * 34;
            const juce::Rectangle<float> key(static_cast<float>(bx), 9.0f, 27.0f, 22.0f);
            g.setColour(juce::Colour(0xFF11100E));
            g.fillRoundedRectangle(key, 2.0f);
            g.setColour(juce::Colour(0xFFAAA69A));
            g.drawRoundedRectangle(key, 2.0f, 0.8f);
            g.setColour(juce::Colour(0xFFE5DED0));
            g.setFont(hardware().makeBoldFont(7.0f));
            g.drawText(i == 0 ? "DEC" : "INC", key.toNearestInt(), juce::Justification::centred, true);
        }
        for (int i = 0; i < 4; ++i)
            hardware().drawScrew(g, bezel.getX() + 4.0f + (i % 2) * (bezel.getWidth() - 8.0f),
                                 bezel.getY() + 4.0f + (i / 2) * (bezel.getHeight() - 8.0f), 2.0f);
        const juce::Colour patchColours[] = { juce::Colour(0xFFE46A35), juce::Colour(0xFFE5B83F),
                                                juce::Colour(0xFF6DAD58), juce::Colour(0xFF4E82C2) };
        for (int i = 0; i < 4; ++i)
        {
            const float bx = static_cast<float>(kWidth / 2 + 230 + i * 35);
            const juce::Rectangle<float> key(bx, 8.0f, 28.0f, 24.0f);
            g.setColour(juce::Colours::black.withAlpha(0.7f));
            g.fillRoundedRectangle(key.translated(0.0f, 2.0f), 2.0f);
            g.setGradientFill(juce::ColourGradient(patchColours[i].brighter(0.35f), bx, 8.0f,
                                                   patchColours[i].darker(0.25f), bx, 32.0f, false));
            g.fillRoundedRectangle(key, 2.0f);
            g.setColour(juce::Colours::white.withAlpha(0.65f));
            g.drawHorizontalLine(9, bx + 2.0f, bx + 26.0f);
            hardware().drawIndicatorLamp(g, { bx + 11.0f, 11.0f, 6.0f, 6.0f }, i == 0, patchColours[i]);
        }
    }

    // Recessed panel screws and chassis frame line.
    g.setColour(juce::Colour(0xFF090908).withAlpha(0.8f));
    g.drawRect(getLocalBounds().reduced(2), 1);
    for (const auto p : { juce::Point<float>(9, 10), juce::Point<float>(1951, 10),
                           juce::Point<float>(9, 610), juce::Point<float>(1951, 610) })
        hardware().drawScrew(g, p.x, p.y, 3.0f);

    // Signal-flow routing marks: fine ivory brackets and arrows between sections.
    g.setColour(juce::Colour(0xFFE7E1D0).withAlpha(0.75f));
    for (int i = 0; i < 8; ++i)
    {
        const float sx = static_cast<float>(kUpper[i].x + kUpper[i].w / 2);
        const float ex = static_cast<float>(kUpper[i + 1].x + kUpper[i + 1].w / 2);
        g.drawLine(sx, 80.0f, sx, 84.0f, 1.0f);
        g.drawLine(sx, 80.0f, ex, 80.0f, 1.0f);
        g.drawLine(ex, 80.0f, ex, 84.0f, 1.0f);
        g.drawLine(ex - 2.0f, 82.0f, ex, 84.0f, 1.0f);
        g.drawLine(ex + 2.0f, 82.0f, ex, 84.0f, 1.0f);
    }

    // Orange section tabs (upper row)
    for (const auto& sec : kUpper)
        drawOrangeTab(g, sec.x, kTabY, sec.w - 2, kTabH, sec.name);

    // Section dividers (upper row)
    for (int i = 1; i < kUpperCount; ++i)
        hardware().drawSectionDivider(g, kUpper[i].x - 2, kTabY, kGrooveY);

    // Horizontal groove between the two rows
    hardware().drawGroove(g, kGrooveY, 4, getWidth() - 4);

    // Lower row titles + dividers
    for (const auto& sec : kLower)
        hardware().drawSectionTitle(g, sec.name, sec.x, kLowerTitleY, sec.w, 14);

    for (int i = 1; i < kLowerCount; ++i)
        hardware().drawSectionDivider(g, kLower[i].x - 2, kLowerTitleY, kKeyGrooveY);

    // Horizontal groove above the keyboard strip
    hardware().drawGroove(g, kKeyGrooveY, 4, getWidth() - 4);

    // Keyboard strip: left bender bay, four-octave keybed and right FX bay.
    const int keyX = 230;
    const int keyW = getWidth() - 510;
    g.setColour(juce::Colour(0xFF0E0D0B).withAlpha(0.78f));
    g.fillRoundedRectangle(8.0f, static_cast<float>(kKeyY), 214.0f, static_cast<float>(kKeyH), 4.0f);
    g.setColour(juce::Colour(0xFF77736B).withAlpha(0.8f));
    g.drawRoundedRectangle(8.0f, static_cast<float>(kKeyY), 214.0f, static_cast<float>(kKeyH), 4.0f, 1.0f);
    g.setColour(juce::Colour(0xFF0E0D0B).withAlpha(0.78f));
    g.fillRoundedRectangle(static_cast<float>(getWidth() - 252), static_cast<float>(kKeyY),
                           244.0f, static_cast<float>(kKeyH), 4.0f);
    g.setColour(juce::Colour(0xFF77736B).withAlpha(0.8f));
    g.drawRoundedRectangle(static_cast<float>(getWidth() - 252), static_cast<float>(kKeyY),
                           244.0f, static_cast<float>(kKeyH), 4.0f, 1.0f);
    hardware().drawMiniKeyboard(g, { keyX, kKeyY, keyW, kKeyH }, keyboardState);
    hardware().drawSectionTitle(g, "BEND / MOD SENS", 12, kKeyY + 4, 210, 14);
    hardware().drawSectionTitle(g, "EFFECT / DELAY / REVERB", getWidth() - 250, kKeyY + 4, 240, 14);

    // Bottom edge
    g.setColour(kSeamDark.withAlpha(0.75f));
    g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));
}
