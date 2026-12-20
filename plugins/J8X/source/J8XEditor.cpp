#include "J8XEditor.h"
#include "PluginProcessor.h"
#include <cmath>
#include <memory>
#include <atomic>
#include <functional>

// ===========================================================================
// J8X synthesizer editor
// Uses only HardwareLookAndFeel / BasePluginEditor primitives so DAW
// context menus, host automation and the preset bar keep working.
// ===========================================================================

namespace
{
const juce::Colour kOrOrange  { 0xFFE87830 };
const juce::Colour kSeamDark  { 0xFF151412 };

// Draw in one fixed design coordinate system, scaled uniformly to the
// requested 1600 x 600 editor. This keeps controls and hit targets aligned.
constexpr int kWidth = 1292;
constexpr int kHeight = 497;
constexpr int kWindowWidth = 1600;
constexpr int kWindowHeight = 600;
constexpr float kPanelScale = static_cast<float>(kWindowHeight) / kHeight;
constexpr float kPanelOffsetX = (kWindowWidth - kWidth * kPanelScale) * 0.5f;
constexpr int kFaderHeight = 112;
constexpr int kUpperFaderY = 62;
constexpr int kKeyX = 165, kKeyY = 298, kKeyW = 1002, kKeyH = 196;
struct Sec { int x, w; const char* name; };
constexpr Sec kUpper[] = {
    {0, 120, "LFO"}, {120, 159, "VCO MODULATOR"},
    {279, 155, "VCO-1"}, {434, 204, "VCO-2"},
    {638, 49, "VCO MIX"}, {687, 42, "HPF"},
    {729, 212, "VCF"}, {941, 100, "VCA"},
    {1041, 124, "ENV-1"}, {1165, 127, "ENV-2"}
};

class ChoiceButtonStrip final : public juce::Component,
                                private juce::AudioProcessorParameter::Listener,
                                private juce::Timer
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
        startTimerHz(30);
    }

    ~ChoiceButtonStrip() override { parameter.removeListener(this); }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        g.setColour(juce::Colour(0xfff1eadf));
        g.setFont(hardware.makeBoldFont(8.0f));
        g.drawText(heading, area.removeFromTop(11), juce::Justification::centred, false);
        const int count = choices.size();
        if (count <= 0) return;
        const int gap = 3;
        const int width = (area.getWidth() - gap * (count - 1)) / count;
        const int active = selected.load(std::memory_order_relaxed);
        const auto colour = finish == HardwareLookAndFeel::Finish::Ivory ? juce::Colour(0xffe8e3d5)
                            : heading == "RANGE" ? juce::Colour(0xffe6d43e)
                                                  : juce::Colour(0xffdd8c38);
        for (int i = 0; i < count; ++i)
        {
            const int x = area.getX() + i * (width + gap);
            const juce::Rectangle<float> button(static_cast<float>(x + 1),
                static_cast<float>(area.getY() + 2), static_cast<float>(width - 2), 29.0f);
            g.setColour(juce::Colours::black.withAlpha(0.8f));
            g.fillRoundedRectangle(button.expanded(1.0f).translated(0.0f, 1.0f), 1.5f);
            g.setGradientFill(juce::ColourGradient(colour.brighter(0.3f), button.getCentreX(), button.getY(),
                                                    colour.darker(0.28f), button.getCentreX(), button.getBottom(), false));
            g.fillRoundedRectangle(button, 1.0f);
            g.setColour(juce::Colours::white.withAlpha(0.55f));
            g.drawHorizontalLine(static_cast<int>(button.getY()) + 1, button.getX() + 1, button.getRight() - 1);
            hardware.drawIndicatorLamp(g, {button.getCentreX() - 3.0f, button.getY() + 3.0f, 6.0f, 6.0f},
                                       active == i, juce::Colour(0xffff452c));
            g.setColour(juce::Colour(0xfff1eadf));
            g.setFont(hardware.makeBoldFont(7.5f));
            g.drawFittedText(choices[i], x, area.getY() + 32, width, 12,
                             juce::Justification::centred, 1, 0.65f);
        }
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const int count = choices.size();
        if (count <= 1) return;
        const int gap = 3;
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
        dirty.store(true, std::memory_order_release);
    }
    void parameterGestureChanged(int, bool) override {}
    void timerCallback() override
    {
        if (dirty.exchange(false, std::memory_order_acquire)) repaint();
    }

    juce::AudioProcessorParameter& parameter;
    HardwareLookAndFeel& hardware;
    juce::String heading;
    juce::StringArray choices;
    HardwareLookAndFeel::Finish finish;
    std::atomic<int> selected { 0 };
    std::atomic<bool> dirty { false };
};

// A three-position lever for the VCO modulation destination. Parameter changes
// may arrive on the audio thread; repainting is deferred to the message thread.
class ModDestinationSwitch final : public juce::Component,
                                   private juce::AudioProcessorParameter::Listener,
                                   private juce::Timer
{
public:
    ModDestinationSwitch(juce::AudioProcessorParameter& p, HardwareLookAndFeel& look,
                         std::function<void(juce::Component&)> popup)
        : parameter(p), hardware(look), onPopup(std::move(popup))
    {
        selected.store(indexForValue(parameter.getValue()), std::memory_order_relaxed);
        parameter.addListener(this);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        startTimerHz(30);
    }
    ~ModDestinationSwitch() override
    {
        stopTimer();
        if (dragging) parameter.endChangeGesture();
        parameter.removeListener(this);
    }
    void paint(juce::Graphics& g) override
    {
        g.setColour(juce::Colour(0xffe9e2d6));
        g.setFont(hardware.makeBoldFont(8.0f));
        g.drawText("DEST", 0, 0, getWidth(), 11, juce::Justification::centred, false);
        const int top = 23, bottom = getHeight() - 18;
        const int railX = getWidth() - 11;
        g.setColour(juce::Colour(0xff0c0b0a));
        g.fillRoundedRectangle(static_cast<float>(railX - 3), static_cast<float>(top), 6.0f,
                               static_cast<float>(bottom - top), 3.0f);
        const char* names[] = { "VCO-1", "BOTH", "VCO-2" };
        g.setFont(hardware.makeBoldFont(7.0f));
        g.setColour(juce::Colour(0xffe9e2d6));
        for (int i = 0; i < 3; ++i)
        {
            const int y = top + i * (bottom - top) / 2;
            g.drawText(names[i], 0, y - 5, railX - 5, 10, juce::Justification::centredRight, false);
        }
        const int y = top + selected.load(std::memory_order_relaxed) * (bottom - top) / 2;
        hardware.drawToggleLever(g, {static_cast<float>(railX - 8), static_cast<float>(y - 8), 16.0f, 16.0f},
                                 true, isMouseOverOrDragging());
    }
    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isPopupMenu()) { if (onPopup) onPopup(*this); return; }
        dragging = true;
        parameter.beginChangeGesture();
        updateFromMouse(event.y);
    }
    void mouseDrag(const juce::MouseEvent& event) override { if (dragging) updateFromMouse(event.y); }
    void mouseUp(const juce::MouseEvent&) override
    {
        if (dragging) { dragging = false; parameter.endChangeGesture(); }
    }
private:
    static int indexForValue(float value) noexcept { return juce::jlimit(0, 2, juce::roundToInt(value * 2.0f)); }
    void updateFromMouse(int y)
    {
        const float position = static_cast<float>(y - 23) / static_cast<float>(juce::jmax(1, getHeight() - 41));
        const int index = juce::jlimit(0, 2, juce::roundToInt(position * 2.0f));
        parameter.setValueNotifyingHost(static_cast<float>(index) * 0.5f);
        selected.store(index, std::memory_order_relaxed);
        repaint();
    }
    void parameterValueChanged(int, float value) override
    {
        selected.store(indexForValue(value), std::memory_order_relaxed);
        dirty.store(true, std::memory_order_release);
    }
    void parameterGestureChanged(int, bool) override {}
    void timerCallback() override { if (dirty.exchange(false, std::memory_order_acquire)) repaint(); }
    juce::AudioProcessorParameter& parameter;
    HardwareLookAndFeel& hardware;
    std::function<void(juce::Component&)> onPopup;
    std::atomic<int> selected { 0 };
    std::atomic<bool> dirty { false };
    bool dragging = false;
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
        constexpr int lastNote = 96;  // C7
        constexpr int whiteCount = 36;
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
J8XEditor::J8XEditor(juce::AudioProcessor& proc)
    : BasePluginEditor(proc, CustomPanel{}), processor(static_cast<PluginProcessor&>(proc))
{
    using Knob = HardwareLookAndFeel::Knob;
    // Upper panel: x positions follow the measured section boundaries above.
    // Narrow vertical channels correspond to the reference's fader spacing.
    placeFader("lfo_rate", "RATE", {2, kUpperFaderY, 27, kFaderHeight});
    placeFader("env2_lfo_delay", "DELAY", {29, kUpperFaderY, 27, kFaderHeight});
    placeChoice("lfo_wave", "WAVE", {62, 62, 52, 63});

    placeFader("vco_lfo_mod", "LFO", {122, kUpperFaderY, 27, kFaderHeight});
    placeFader("vco_env_mod", "ENV", {149, kUpperFaderY, 27, kFaderHeight});
    if (auto* parameter = findParam("vco_mod_sw"))
    {
        vcoModSelector = std::make_unique<ModDestinationSwitch>(*parameter, hardware(),
            [this, parameter](juce::Component& target) { showContextMenuForParameter(*parameter, target); });
        addAndMakeVisible(*vcoModSelector);
        vcoModSelector->setBounds(177, 62, 48, 112);
    }
    placeFader("pwm", "PWM", {226, kUpperFaderY, 27, kFaderHeight});
    placeFader("pwm_mode", "MODE", {253, kUpperFaderY, 26, kFaderHeight});
    placeFader("cross_mod", "CROSS", {281, kUpperFaderY, 26, kFaderHeight});

    placeChoice("vco1_range", "RANGE", {311, 62, 52, 63});
    placeChoice("vco1_wave", "WAVE", {368, 62, 65, 63});
    placeToggle("vco2_low", "LOW", {434, 62, 32, 61});
    placeToggle("vco2_sync", "SYNC", {434, 130, 32, 61});
    placeChoice("vco2_range", "RANGE", {468, 62, 48, 63});
    placeKnob("vco2_fine", "FINE", {518, 62, 48, 63}, Knob::Standard);
    placeKnob("vco2_sub", "SUB", {518, 132, 48, 61}, Knob::Standard);
    placeChoice("vco2_wave", "WAVE", {568, 62, 65, 63});
    placeKnob("vco1_level", "VCO-1", {640, 62, 45, 63}, Knob::Standard);
    placeKnob("vco2_level", "VCO-2", {640, 132, 45, 61}, Knob::Standard);
    placeFader("hpf_cutoff", "CUTOFF", {690, kUpperFaderY, 35, kFaderHeight});

    placeFader("vcf_cutoff", "CUTOFF", {730, kUpperFaderY, 29, kFaderHeight});
    placeFader("vcf_reso", "RES", {759, kUpperFaderY, 27, kFaderHeight});
    placeToggle("vcf_slope", "SLOPE", {786, 62, 29, 61});
    placeFader("vcf_env_mod", "ENV", {815, kUpperFaderY, 28, kFaderHeight});
    placeToggle("vcf_env_sel", "ENV SEL", {843, 62, 42, 63});
    placeFader("vcf_lfo_mod", "LFO", {885, kUpperFaderY, 27, kFaderHeight});
    placeFader("vcf_key", "KEY", {912, kUpperFaderY, 28, kFaderHeight});
    placeFader("vca_level", "LEVEL", {944, kUpperFaderY, 30, kFaderHeight});
    placeFader("vca_lfo", "LFO", {978, kUpperFaderY, 30, kFaderHeight});
    for (int i = 0; i < 4; ++i)
    {
        const char* env1[] = { "env1_a", "env1_d", "env1_s", "env1_r" };
        const char* env2[] = { "env2_a", "env2_d", "env2_s", "env2_r" };
        const char* names[] = { "A", "D", "S", "R" };
        placeFader(env1[i], names[i], {1043 + i * 24, kUpperFaderY, 24, kFaderHeight});
        placeFader(env2[i], names[i], {1167 + i * 24, kUpperFaderY, 24, kFaderHeight});
    }
    placeToggle("env1_key", "KEY", {1139, 62, 25, 61});
    placeToggle("env1_pol", "POL", {1139, 130, 25, 61});
    placeToggle("env2_key", "KEY", {1263, 62, 28, 61});

    // Middle strip: compact upright illuminated buttons, with captions below.
    placeKnob("porta_time", "PORTA", {2, 221, 40, 58}, Knob::Standard);
    placeToggle("porta_on", "ON", {42, 221, 28, 58});
    placeKnob("bend_pitch", "BEND", {72, 221, 40, 58}, Knob::Standard);
    placeKnob("bend_filter", "VCF", {112, 221, 40, 58}, Knob::Standard);
    placeKnob("arp_rate", "RATE", {174, 221, 40, 58}, Knob::Standard);
    if (auto* parameter = findParam("assigner"))
    {
        selectorButtons[0] = std::make_unique<ChoiceButtonStrip>(*parameter, hardware(), "ASSIGN",
            juce::StringArray { "MONO", "UNI", "POLY1", "POLY2" }, HardwareLookAndFeel::Finish::Ochre);
        addAndMakeVisible(*selectorButtons[0]); selectorButtons[0]->setBounds(255, 220, 94, 61);
    }
    placeToggle("arp_on", "ARP", {216, 221, 29, 58});
    if (auto* parameter = findParam("arp_range"))
    {
        selectorButtons[1] = std::make_unique<ChoiceButtonStrip>(*parameter, hardware(), "RANGE",
            juce::StringArray { "1", "2", "3", "4" }, HardwareLookAndFeel::Finish::Ochre);
        addAndMakeVisible(*selectorButtons[1]); selectorButtons[1]->setBounds(365, 220, 83, 61);
    }
    if (auto* parameter = findParam("arp_mode"))
    {
        selectorButtons[2] = std::make_unique<ChoiceButtonStrip>(*parameter, hardware(), "ARPEGGIO",
            juce::StringArray { "UP", "DOWN", "U&D", "RND" }, HardwareLookAndFeel::Finish::Ivory);
        addAndMakeVisible(*selectorButtons[2]); selectorButtons[2]->setBounds(463, 220, 96, 61);
    }
    placeChoice("chorus", "CHORUS", {923, 221, 46, 58});
    placeKnob("tune", "TUNE", {970, 221, 40, 58}, Knob::Standard);
    placeKnob("volume", "VOLUME", {1011, 221, 44, 58}, Knob::Standard);
    placeKnob("mod_rise", "RISE", {1056, 221, 40, 58}, Knob::Standard);

    // Bender sensitivity and effects remain accessible in the reference's end bays.
    placeFader("bend_pitch", "VCO", {4, 328, 38, 126});
    placeFader("bend_filter", "VCF", {43, 328, 38, 126});
    placeFader("mod_vco", "VCO", {82, 328, 38, 126});
    placeFader("mod_vcf", "VCF", {121, 328, 38, 126});
    placeChoice("effect_type", "EFFECT", {1168, 218, 41, 64});
    placeChoice("delay_type", "DELAY", {1209, 218, 41, 64});
    placeChoice("reverb_type", "REVERB", {1250, 218, 41, 64});
    placeKnob("effect_tone", "TONE", {1168, 313, 41, 62}, Knob::Standard);
    placeKnob("delay_time", "TIME", {1209, 313, 41, 62}, Knob::Standard);
    placeKnob("reverb_time", "TIME", {1250, 313, 41, 62}, Knob::Standard);
    placeKnob("effect_depth", "DEPTH", {1168, 386, 41, 62}, Knob::Standard);
    placeKnob("delay_level", "LEVEL", {1209, 386, 41, 62}, Knob::Standard);
    placeKnob("reverb_level", "LEVEL", {1250, 386, 41, 62}, Knob::Standard);

    keyboardInput = std::make_unique<VirtualKeyboardInput>(keyboardState, processor, *this);
    addAndMakeVisible(*keyboardInput);
    keyboardInput->setBounds(kKeyX, kKeyY, kKeyW, kKeyH);
    setPanelValueLabelsVisible(false);
    setDiscretePanelValueLabelsVisible();
    setPresetBarVisible(true);
    setPresetBarBounds({675, 221, 240, 58});
    setSize(kWindowWidth, kWindowHeight);
    for (auto* child : getChildren())
        child->setTransform(juce::AffineTransform::scale(kPanelScale).translated(kPanelOffsetX, 0.0f));
}

// ---------------------------------------------------------------------------
// Parameter lookup by string ID
// ---------------------------------------------------------------------------
juce::AudioProcessorParameter* J8XEditor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;

    return nullptr;
}

void J8XEditor::placeKnob(const juce::String& id, const juce::String& label,
                               juce::Rectangle<int> bounds, HardwareLookAndFeel::Knob style)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, style);
}

void J8XEditor::placeFader(const juce::String& id, const juce::String& label,
                                juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard, nullptr, true);
}

void J8XEditor::placeToggle(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds)
{
    static const SwitchSpec toggleSpec { {}, Type::Toggle };

    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard, &toggleSpec);
}

void J8XEditor::placeChoice(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard);
}

// ---------------------------------------------------------------------------
// Chrome
// ---------------------------------------------------------------------------
void J8XEditor::drawOrangeTab(juce::Graphics& g, int x, int y, int w, int h,
                                    const juce::String& text)
{
    g.setColour(juce::Colour(0xffe5531e));
    g.fillRect(x, y, w, h);
    g.setColour(juce::Colour(0xffa93818));
    g.drawRect(x, y, w, h, 1);
    const int titleWidth = juce::jmin(w - 8, text.length() * 7 + 12);
    g.setColour(juce::Colour(0xff33302c));
    g.fillRoundedRectangle(static_cast<float>(x + (w - titleWidth) / 2),
                           static_cast<float>(y + 6), static_cast<float>(titleWidth), 12.0f, 1.0f);
    g.setColour(juce::Colour(0xfff0e9df));
    g.setFont(hardware().makeBoldFont(9.0f));
    g.drawText(text, x + 3, y + 5, w - 6, 13, juce::Justification::centred, false);
}

void J8XEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff201d1d));
    g.addTransform(juce::AffineTransform::scale(kPanelScale).translated(kPanelOffsetX, 0.0f));
    hardware().drawHardwarePanel(g, { 0, 0, kWidth, kHeight });
    // Reference uses open silkscreen partitions, not boxed control panels.
    g.setColour(juce::Colour(0xff393333));
    g.fillRect(0, 0, kWidth, 210);
    g.setColour(juce::Colour(0xff302a2a));
    g.fillRect(0, 210, kWidth, 78);
    g.setColour(juce::Colour(0xff201d1d));
    g.fillRect(0, 288, kWidth, kHeight - 288);
    for (const auto& section : kUpper)
    {
        drawOrangeTab(g, section.x + 1, 5, section.w - 2, 23, section.name);
        if (section.x != 0)
        {
            g.setColour(juce::Colour(0xffc3b6a6).withAlpha(0.42f));
            g.drawVerticalLine(section.x, 5.0f, 207.0f);
        }
    }
    g.setColour(juce::Colour(0xffb4a99d).withAlpha(0.55f));
    g.drawHorizontalLine(209, 0.0f, static_cast<float>(kWidth));
    g.drawHorizontalLine(287, 0.0f, static_cast<float>(kWidth));
    for (int x : { 70, 164, 250, 355, 565, 668, 920, 1100, 1167 })
        g.drawVerticalLine(x, 211.0f, 285.0f);
    g.setColour(juce::Colour(0xffe5ded4));
    g.setFont(hardware().makeBoldFont(19.0f));
    g.drawText("J8X", 1101, 228, 65, 36, juce::Justification::centred, false);
    g.setFont(hardware().makeBoldFont(10.0f));
    g.drawText("BEND / MOD SENS", 3, 302, 156, 14, juce::Justification::centred, false);
    hardware().drawMiniKeyboard(g, {kKeyX, kKeyY, kKeyW, kKeyH}, keyboardState, 36, 96);
}
