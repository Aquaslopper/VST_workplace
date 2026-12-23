#include "EchoEchoEditor.h"
#include "PluginProcessor.h"

#include <cmath>

namespace
{
// ---- panel palette (The Echo layout, red/white-on-steel restyle) ----------
namespace Col
{
    const auto railBlack   = juce::Colour (0xFF141414);
    const auto chromeHi    = juce::Colour (0xFFD6D9DD);
    const auto chromeMid   = juce::Colour (0xFFA9ADB2);
    const auto chromeLo    = juce::Colour (0xFF7C8085);
    const auto headerTop   = juce::Colour (0xFFCAC5BA);
    const auto headerBot   = juce::Colour (0xFFA9A49A);
    const auto headerEdge  = juce::Colour (0xFF7E7B74);
    const auto titleTop    = juce::Colour (0xFF4E4E4E);
    const auto titleBot    = juce::Colour (0xFF3B3B3B);
    const auto redHi       = juce::Colour (0xFFDE4130);
    const auto redLo       = juce::Colour (0xFFC2342A);
    const auto redEdge     = juce::Colour (0xFF9E2A21);
    const auto subHi       = juce::Colour (0xFF2E3134);
    const auto subLo       = juce::Colour (0xFF1F2225);
    const auto subEdge     = juce::Colour (0xFF15171A);
    const auto subTopLine  = juce::Colour (0xFF3E4246);
    const auto text        = juce::Colour (0xFFF2F2F0);
    const auto textDim     = juce::Colour (0x99F2F2F0);
    const auto darkText    = juce::Colour (0xFF2E2E2E);
    const auto darkTextDim = juce::Colour (0x802E2E2E);
    const auto accent      = juce::Colour (0xFFE8501E);
    const auto wordmark    = juce::Colour (0xFF2B2B2B);
    const auto plaque      = juce::Colour (0xFFEFECE4);
    const auto plaqueEdge  = juce::Colour (0xFF8E8B84);
    const auto meterBg     = juce::Colour (0xFF232527);
    const auto segGreen    = juce::Colour (0xFF3FD45A);
    const auto segAmber    = juce::Colour (0xFFF5C242);
    const auto segRed      = juce::Colour (0xFFE44C35);
    const auto lineOnRed   = juce::Colour (0xE6F0F0EE);
    const auto lineOnDark  = juce::Colour (0xFFD9683C);
    const auto faceEdge    = juce::Colour (0xFFC6C2BA);
}

struct Section
{
    const char* title;
    int x;
    int w;
};

constexpr Section kSections[] {
    { "MODE",       94, 112 },
    { "DELAY",     214, 152 },
    { "FEEDBACK",  375, 153 },
    { "COLOR",     535, 153 },
    { "MODULATION",696, 154 },
    { "OUTPUT",    858,  89 },
};

constexpr int kHeaderTop    = 9;
constexpr int kHeaderBottom = 65;
constexpr int kTitleTop     = 66;
constexpr int kTitleBottom  = 89;
constexpr int kPanelTop     = 89;
constexpr int kPanelBottom  = 286;
constexpr int kSubTop       = 184;

// Centred text with per-glyph tracking (the device's titles are tracked out).
void drawTrackedText (juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area,
                      const juce::Font& font, float tracking)
{
    g.setFont (font);
    float total = 0.0f;
    for (int i = 0; i < text.length(); ++i)
        total += juce::GlyphArrangement::getStringWidth (font, text.substring (i, i + 1));
    total += tracking * static_cast<float> (juce::jmax (0, text.length() - 1));

    float x = static_cast<float> (area.getCentreX()) - total * 0.5f;
    for (int i = 0; i < text.length(); ++i)
    {
        const auto ch = text.substring (i, i + 1);
        const auto w = juce::GlyphArrangement::getStringWidth (font, ch) + tracking;
        g.drawText (ch, juce::Rectangle<int> (juce::roundToInt (x), area.getY(),
                                              juce::roundToInt (w) + 2, area.getHeight()),
                    juce::Justification::centredLeft, false);
        x += w;
    }
}
} // namespace

//==============================================================================
// Knob control: label BELOW the knob (as in the original device); the value
// text replaces the label while the control is hovered or dragged.
class EchoEchoEditor::EchoControl final : public juce::Component,
                                          private juce::AudioProcessorParameter::Listener
{
public:
    class EchoSlider final : public juce::Slider
    {
    public:
        std::function<void()> rightClick;
        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isRightButtonDown() && rightClick)
            {
                rightClick();
                return;
            }
            juce::Slider::mouseDown (e);
        }
    };

    EchoControl (EchoEchoEditor& ed, juce::AudioProcessorParameter& parameter,
                 const juce::String& displayLabel, HardwareLookAndFeel::Knob style, int diameter)
        : editor (ed), param (parameter), label (displayLabel.toUpperCase()), knobDiameter (diameter)
    {
        nameLabel.setText (label, juce::dontSendNotification);
        nameLabel.setJustificationType (juce::Justification::centred);
        nameLabel.setFont (editor.hardware().makeMediumFont (10.0f));
        nameLabel.setColour (juce::Label::textColourId, Col::text);
        nameLabel.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (nameLabel);

        slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        // AudioProcessorParameter::getValue() and setValueNotifyingHost() use
        // normalized 0..1 values. Leaving JUCE's default 0..10 slider range
        // made every custom knob change ten times too fast and drove parameters
        // to their limits after only a short drag.
        slider.setRange (0.0, 1.0, 0.0);
        slider.setMouseDragSensitivity (250);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        slider.setPopupDisplayEnabled (false, false, nullptr);
        slider.setDoubleClickReturnValue (true, static_cast<double> (param.getDefaultValue()));
        slider.setMouseCursor (juce::MouseCursor::PointingHandCursor);
        HardwareLookAndFeel::setKnobStyle (slider, style);
        slider.setLookAndFeel (&editor.hardware());
        slider.rightClick = [this] { editor.showContextMenuForParameter (param, *this); };
        slider.onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
            updateLabelText();
        };
        slider.onDragEnd = [this]
        {
            isDragging = false;
            param.endChangeGesture();
            updateLabelText();
        };
        slider.onValueChange = [this]
        {
            const auto newVal = static_cast<float> (slider.getValue());
            if (! juce::approximatelyEqual (param.getValue(), newVal))
            {
                if (! isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost (newVal);
                if (! isDragging)
                    param.endChangeGesture();
            }
            if (isDragging || isHovered)
                updateLabelText();
        };
        slider.addMouseListener (this, false);
        addAndMakeVisible (slider);

        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        param.addListener (this);
        syncFromParam();
    }

    ~EchoControl() override
    {
        slider.setLookAndFeel (nullptr);
        param.removeListener (this);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        nameLabel.setBounds (area.removeFromBottom (14));
        int side = juce::jmin (area.getWidth(), area.getHeight());
        if (knobDiameter > 0)
            side = juce::jmin (side, knobDiameter);
        slider.setBounds (area.getX() + (area.getWidth() - side) / 2, area.getY(), side, side);
    }

    void syncIfDirty()
    {
        if (dirty.exchange (false, std::memory_order_acquire) && ! isDragging)
            syncFromParam();
    }

private:
    void parameterValueChanged (int, float) override { dirty.store (true, std::memory_order_release); }
    void parameterGestureChanged (int, bool) override {}

    void mouseEnter (const juce::MouseEvent&) override
    {
        isHovered = true;
        updateLabelText();
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        isHovered = false;
        updateLabelText();
    }

    void syncFromParam()
    {
        slider.setValue (static_cast<double> (param.getValue()), juce::dontSendNotification);
        updateLabelText();
    }

    void updateLabelText()
    {
        // Read the live slider position rather than the parameter's cached
        // current-value text. This keeps the on-control readout moving with
        // every drag update, including hosts that defer parameter callbacks.
        const auto text = (isHovered || isDragging)
            ? param.getText (static_cast<float> (slider.getValue()), 0)
            : label;
        nameLabel.setText (text, juce::dontSendNotification);
    }

    EchoEchoEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::String label;
    EchoSlider slider;
    juce::Label nameLabel;
    std::atomic<bool> dirty { false };
    int knobDiameter = 0;
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EchoControl)
};

//==============================================================================
// Vertical detent switch: recessed slot with a ball at the selected detent
// plus the detent names down the right side (Mode / Type).
class EchoEchoEditor::DetentSwitch final : public juce::Slider,
                                           private juce::AudioProcessorParameter::Listener
{
public:
    struct Geometry
    {
        int slotWidth;
        float firstCentre; // rel. to top of the component
        float pitch;
    };

    DetentSwitch (EchoEchoEditor& ed, juce::AudioProcessorParameter& parameter,
                  juce::StringArray labels, Geometry geometry)
        : editor (ed), param (parameter), choiceLabels (std::move (labels)), geo (geometry)
    {
        setSliderStyle (juce::Slider::LinearVertical);
        setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        setSliderSnapsToMousePosition (true);
        setRange (0.0, static_cast<double> (juce::jmax (1, choiceLabels.size() - 1)), 1.0);
        setDoubleClickReturnValue (true, 0.0);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setValue (indexFromValue (param.getValue()), juce::dontSendNotification);

        onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
        };
        onDragEnd = [this]
        {
            isDragging = false;
            param.endChangeGesture();
        };
        onValueChange = [this]
        {
            const auto norm = normalized();
            if (! juce::approximatelyEqual (param.getValue(), norm))
            {
                if (! isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost (norm);
                if (! isDragging)
                    param.endChangeGesture();
            }
        };

        param.addListener (this);
    }

    ~DetentSwitch() override { param.removeListener (this); }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        const juce::Rectangle<float> slot (bounds.getX(), bounds.getY(),
                                           static_cast<float> (geo.slotWidth), bounds.getHeight());

        g.setColour (Col::railBlack);
        g.fillRoundedRectangle (slot, 3.0f);
        g.setColour (juce::Colour (0xFF0A0B0C));
        g.drawRoundedRectangle (slot.reduced (0.5f), 3.0f, 1.0f);
        g.setColour (juce::Colour (0x28FFFFFF));
        g.drawHorizontalLine (static_cast<int> (slot.getY()) + 1, slot.getX() + 2.0f, slot.getRight() - 2.0f);

        const int index = juce::jlimit (0, choiceLabels.size() - 1,
                                        static_cast<int> (std::lround (getValue())));
        const float ballR = 6.0f;
        const float ballCx = slot.getCentreX();
        const float ballCy = geo.firstCentre + static_cast<float> (index) * geo.pitch;

        g.setColour (juce::Colour (0xFF0E0F10));
        g.fillEllipse (ballCx - ballR, ballCy - ballR, ballR * 2.0f, ballR * 2.0f);
        g.setColour (juce::Colour (0xFF4A4D51));
        g.drawEllipse (ballCx - ballR, ballCy - ballR, ballR * 2.0f, ballR * 2.0f, 1.0f);
        g.setColour (juce::Colour (0xB0FFFFFF));
        g.fillEllipse (ballCx - ballR * 0.55f, ballCy - ballR * 0.72f, ballR * 0.7f, ballR * 0.45f);

        const float labelX = slot.getRight() + 6.0f;
        const float labelW = bounds.getRight() - labelX;
        g.setFont (editor.hardware().makeMediumFont (9.5f));
        for (int i = 0; i < choiceLabels.size(); ++i)
        {
            const float cy = geo.firstCentre + static_cast<float> (i) * geo.pitch;
            g.setColour (i == index ? Col::text : Col::textDim);
            g.drawText (choiceLabels[i],
                        juce::Rectangle<float> (labelX, cy - 7.0f, labelW, 14.0f),
                        juce::Justification::centredLeft, false);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter (param, *this);
            return;
        }
        juce::Slider::mouseDown (e);
    }

    void syncIfDirty()
    {
        if (dirty.exchange (false, std::memory_order_acquire) && ! isDragging)
        {
            setValue (indexFromValue (param.getValue()), juce::dontSendNotification);
            repaint();
        }
    }

private:
    float normalized() const noexcept
    {
        const auto top = static_cast<float> (juce::jmax (1, choiceLabels.size() - 1));
        return top > 0.0f ? static_cast<float> (getValue()) / top : 0.0f;
    }

    int indexFromValue (float value) const noexcept
    {
        const auto top = juce::jmax (1, choiceLabels.size() - 1);
        return juce::jlimit (0, top, juce::roundToInt (value * static_cast<float> (top)));
    }

    void parameterValueChanged (int, float) override { dirty.store (true, std::memory_order_release); }
    void parameterGestureChanged (int, bool) override {}

    EchoEchoEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::StringArray choiceLabels;
    Geometry geo;
    std::atomic<bool> dirty { false };
    bool isDragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DetentSwitch)
};

//==============================================================================
// Momentary Trig button - writes 1 only while held and only in Triggered mode.
class EchoEchoEditor::TrigButton final : public juce::Button,
                                         private juce::AudioProcessorParameter::Listener
{
public:
    TrigButton (EchoEchoEditor& ed, juce::AudioProcessorParameter& parameter,
                std::atomic<float>* modeSource)
        : juce::Button ("trig"), editor (ed), param (parameter), modeRaw (modeSource)
    {
        setClickingTogglesState (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        param.addListener (this);
        setToggleState (param.getValue() >= 0.5f, juce::dontSendNotification);
    }

    ~TrigButton() override { param.removeListener (this); }

    void paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted,
                      bool shouldDrawButtonAsDown) override
    {
        editor.hardware().drawLatch (g, getLocalBounds().toFloat(), HardwareLookAndFeel::Finish::Graphite,
                                     getToggleState() || shouldDrawButtonAsDown,
                                     shouldDrawButtonAsDown, shouldDrawButtonAsHighlighted);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter (param, *this);
            return;
        }
        if (modeRaw != nullptr
            && static_cast<int> (std::lround (modeRaw->load (std::memory_order_relaxed))) == 1)
        {
            param.beginChangeGesture();
            param.setValueNotifyingHost (1.0f);
            param.endChangeGesture();
        }
        juce::Button::mouseDown (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (param.getValue() >= 0.5f)
        {
            param.beginChangeGesture();
            param.setValueNotifyingHost (0.0f);
            param.endChangeGesture();
        }
        juce::Button::mouseUp (e);
    }

    void syncIfDirty()
    {
        if (dirty.exchange (false, std::memory_order_acquire))
        {
            setToggleState (param.getValue() >= 0.5f, juce::dontSendNotification);
            repaint();
        }
    }

private:
    void parameterValueChanged (int, float) override
    {
        dirty.store (true, std::memory_order_release);
    }
    void parameterGestureChanged (int, bool) override {}

    EchoEchoEditor& editor;
    juce::AudioProcessorParameter& param;
    std::atomic<bool> dirty { false };
    std::atomic<float>* modeRaw = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrigButton)
};

//==============================================================================
// Small latch square with its caption (Keep Pitch / Sync / Ping-Pong / Diffusion).
class EchoEchoEditor::MiniLatch final : public juce::Button,
                                        private juce::AudioProcessorParameter::Listener
{
public:
    enum class Place { Right, Below, None };

    MiniLatch (EchoEchoEditor& ed, juce::AudioProcessorParameter& parameter,
               const juce::String& caption, Place placement)
        : juce::Button ("latch"), editor (ed), param (parameter),
          text (caption), place (placement)
    {
        setClickingTogglesState (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        param.addListener (this);
        setToggleState (param.getValue() >= 0.5f, juce::dontSendNotification);
    }

    ~MiniLatch() override { param.removeListener (this); }

    void paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted,
                      bool shouldDrawButtonAsDown) override
    {
        auto bounds = getLocalBounds().toFloat();
        juce::Rectangle<float> square;

        if (place == Place::None)
            square = bounds;
        else if (place == Place::Right)
            square = { bounds.getX(), bounds.getY() + (bounds.getHeight() - 15.0f) * 0.5f, 15.0f, 15.0f };
        else
            square = { bounds.getCentreX() - 8.0f, bounds.getY() + 2.0f, 16.0f, 16.0f };

        editor.hardware().drawLatch (g, square, HardwareLookAndFeel::Finish::Graphite,
                                     getToggleState(), shouldDrawButtonAsDown,
                                     shouldDrawButtonAsHighlighted);

        if (text.isNotEmpty())
        {
            g.setColour (Col::text);
            g.setFont (editor.hardware().makeMediumFont (place == Place::Below ? 9.5f : 9.0f));
            if (place == Place::Right)
            {
                const auto labelArea = juce::Rectangle<float> (square.getRight() + 4.0f, bounds.getY(),
                                                               bounds.getRight() - square.getRight() - 4.0f,
                                                               bounds.getHeight());
                g.drawText (text, labelArea, juce::Justification::centredLeft, false);
            }
            else
            {
                const auto labelArea = juce::Rectangle<float> (bounds.getX(), bounds.getBottom() - 16.0f,
                                                               bounds.getWidth(), 16.0f);
                g.drawText (text, labelArea, juce::Justification::centred, false);
            }
        }
    }

    void clicked() override
    {
        param.beginChangeGesture();
        param.setValueNotifyingHost (getToggleState() ? 1.0f : 0.0f);
        param.endChangeGesture();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter (param, *this);
            return;
        }
        juce::Button::mouseDown (e);
    }

    void syncIfDirty()
    {
        if (dirty.exchange (false, std::memory_order_acquire))
        {
            setToggleState (param.getValue() >= 0.5f, juce::dontSendNotification);
            repaint();
        }
    }

private:
    void parameterValueChanged (int, float) override
    {
        dirty.store (true, std::memory_order_release);
    }
    void parameterGestureChanged (int, bool) override {}

    EchoEchoEditor& editor;
    juce::AudioProcessorParameter& param;
    std::atomic<bool> dirty { false };
    juce::String text;
    Place place;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiniLatch)
};

//==============================================================================
// Header bypass toggle lever.
class EchoEchoEditor::BypassLever final : public juce::Button,
                                          private juce::AudioProcessorParameter::Listener
{
public:
    BypassLever (EchoEchoEditor& ed, juce::AudioProcessorParameter& parameter)
        : juce::Button ("bypass"), editor (ed), param (parameter)
    {
        setClickingTogglesState (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        param.addListener (this);
        setToggleState (param.getValue() >= 0.5f, juce::dontSendNotification);
    }

    ~BypassLever() override { param.removeListener (this); }

    void paintButton (juce::Graphics& g, bool shouldDrawButtonAsHighlighted,
                      bool shouldDrawButtonAsDown) override
    {
        editor.hardware().drawToggleLever (g, getLocalBounds().toFloat().reduced (1.0f),
                                           getToggleState() || shouldDrawButtonAsDown,
                                           shouldDrawButtonAsHighlighted);
    }

    void clicked() override
    {
        param.beginChangeGesture();
        param.setValueNotifyingHost (getToggleState() ? 1.0f : 0.0f);
        param.endChangeGesture();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isRightButtonDown())
        {
            editor.showContextMenuForParameter (param, *this);
            return;
        }
        juce::Button::mouseDown (e);
    }

    void syncIfDirty()
    {
        if (dirty.exchange (false, std::memory_order_acquire))
        {
            setToggleState (param.getValue() >= 0.5f, juce::dontSendNotification);
            repaint();
            editor.repaint (114, 25, 50, 40); // On/Off captions live in the editor paint
        }
    }

private:
    void parameterValueChanged (int, float) override
    {
        dirty.store (true, std::memory_order_release);
    }
    void parameterGestureChanged (int, bool) override {}

    EchoEchoEditor& editor;
    juce::AudioProcessorParameter& param;
    std::atomic<bool> dirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BypassLever)
};

//==============================================================================
EchoEchoEditor::EchoEchoEditor (PluginProcessor& processor)
    : BasePluginEditor (processor, CustomPanel{}),
      echoProcessor (processor)
{
    bypassRaw = processor.apvts.getRawParameterValue ("bypass");
    modeRaw   = processor.apvts.getRawParameterValue ("mode");
    rollRaw   = processor.apvts.getRawParameterValue ("roll");
    trigRaw   = processor.apvts.getRawParameterValue ("trig");

    setSize (1044, 320);

    auto* params = &processor.apvts;

    // ---- header --------------------------------------------------------
    if (auto* bypassParam = params->getParameter ("bypass"))
    {
        bypassLever = std::make_unique<BypassLever> (*this, *bypassParam);
        bypassLever->setBounds (84, 29, 32, 33);
        addAndMakeVisible (*bypassLever);
    }

    // ---- MODE section --------------------------------------------------
    if (auto* modeParam = params->getParameter ("mode"))
    {
        modeSwitch = std::make_unique<DetentSwitch> (
            *this, *modeParam, juce::StringArray { "NORMAL", "TRIGGERED", "ROLL" },
            DetentSwitch::Geometry { 14, 12.0f, 12.5f });
        modeSwitch->setBounds (110, 104, 84, 52);
        addAndMakeVisible (*modeSwitch);
    }
    if (auto* trigParam = params->getParameter ("trig"))
    {
        trigButton = std::make_unique<TrigButton> (*this, *trigParam, modeRaw);
        trigButton->setBounds (167, 181, 25, 22);
        addAndMakeVisible (*trigButton);
    }

    rollSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    rollSlider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    rollSlider.setPopupDisplayEnabled (false, false, nullptr);
    rollSlider.setDoubleClickReturnValue (true, 0.0);
    rollSlider.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    rollSlider.setBounds (106, 241, 85, 25);
    addAndMakeVisible (rollSlider);
    rollAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (*params, "roll", rollSlider);

    // ---- DELAY section -------------------------------------------------
    if (auto* keepParam = params->getParameter ("keep_pitch"))
    {
        keepLatch = std::make_unique<MiniLatch> (*this, *keepParam, "KEEP\nPITCH", MiniLatch::Place::Right);
        keepLatch->setBounds (233, 183, 55, 21);
        addAndMakeVisible (*keepLatch);
    }
    if (auto* syncParam = params->getParameter ("sync"))
    {
        syncLatch = std::make_unique<MiniLatch> (*this, *syncParam, "SYNC", MiniLatch::Place::Right);
        syncLatch->setBounds (300, 183, 52, 21);
        addAndMakeVisible (*syncLatch);
    }
    if (auto* pingParam = params->getParameter ("ping_pong"))
    {
        pingLatch = std::make_unique<MiniLatch> (*this, *pingParam, "PING-PONG", MiniLatch::Place::Below);
        pingLatch->setBounds (226, 224, 64, 58);
        addAndMakeVisible (*pingLatch);
    }

    panKnob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    panKnob.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    // Unlike EchoControl knobs, Pan uses an APVTS attachment, so use JUCE's
    // value popup to keep its actual L/C/R parameter value visible on hover
    // and while dragging.
    panKnob.setPopupDisplayEnabled (true, true, this);
    panKnob.setDoubleClickReturnValue (true, 0.0);
    panKnob.setMouseCursor (juce::MouseCursor::PointingHandCursor);
    HardwareLookAndFeel::setKnobStyle (panKnob, HardwareLookAndFeel::Knob::FlutedSilver);
    panKnob.setLookAndFeel (&hardware());
    panKnob.setBounds (300, 214, 46, 49);
    addAndMakeVisible (panKnob);
    panAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (*params, "pan", panKnob);

    // ---- COLOR section: Type detents -----------------------------------
    if (auto* typeParam = params->getParameter ("drive_type"))
    {
        typeSwitch = std::make_unique<DetentSwitch> (
            *this, *typeParam, juce::StringArray { "LIM", "OVDR", "DIST", "TUBE" },
            DetentSwitch::Geometry { 14, 8.5f, 12.0f });
        typeSwitch->setBounds (622, 104, 54, 52);
        addAndMakeVisible (*typeSwitch);
    }

    // ---- DIFFUSION enable ----------------------------------------------
    if (auto* diffParam = params->getParameter ("diffusion"))
    {
        diffusionLatch = std::make_unique<MiniLatch> (*this, *diffParam, juce::String(), MiniLatch::Place::None);
        diffusionLatch->setBounds (381, 190, 13, 13);
        addAndMakeVisible (*diffusionLatch);
    }

    // ---- knobs (label below, value on hover) ---------------------------
    placeEcho ("time",               "TIME",      { 224,  94, 60, 84 }, HardwareLookAndFeel::Knob::PointerBlack,   60);
    placeEcho ("offset_time",        "OFFSET R",  { 303, 105, 52, 73 }, HardwareLookAndFeel::Knob::FlutedSilver,   48);
    placeEcho ("feedback",           "FEEDBACK",  { 386,  98, 62, 80 }, HardwareLookAndFeel::Knob::PointerBlack,   57);
    placeEcho ("feedback_offset_r",  "OFFSET R",  { 461, 105, 56, 73 }, HardwareLookAndFeel::Knob::SilverRed,      47);
    placeEcho ("drive",              "DRIVE",     { 554, 102, 50, 76 }, HardwareLookAndFeel::Knob::PointerBlack,   50);
    placeEcho ("env",                "ENV",       { 711, 105, 45, 73 }, HardwareLookAndFeel::Knob::SilverRed,      45);
    placeEcho ("wobble",             "WOBBLE",    { 784, 105, 50, 73 }, HardwareLookAndFeel::Knob::FlutedSilver,   45);
    placeEcho ("dry_wet",            "DRY/WET",   { 871, 102, 60, 76 }, HardwareLookAndFeel::Knob::PointerBlack,   58);

    placeEcho ("spread",             "SPREAD",    { 390, 215, 46, 67 }, HardwareLookAndFeel::Knob::FlutedSilver,   46);
    placeEcho ("diffusion_amount",   "AMOUNT",    { 464, 215, 50, 67 }, HardwareLookAndFeel::Knob::FlutedSilver,   46);
    placeEcho ("filter_freq",        "FREQ",      { 552, 214, 47, 68 }, HardwareLookAndFeel::Knob::FlutedSilver,   47);
    placeEcho ("filter_reso",        "RESO",      { 627, 214, 47, 68 }, HardwareLookAndFeel::Knob::FlutedSilver,   47);
    placeEcho ("lfo_rate",           "RATE",      { 713, 214, 47, 68 }, HardwareLookAndFeel::Knob::FlutedSilver,   47);
    placeEcho ("lfo_amount",         "AMOUNT",    { 788, 214, 47, 68 }, HardwareLookAndFeel::Knob::FlutedSilver,   47);
    placeEcho ("ducking",            "DUCKING",   { 880, 214, 46, 68 }, HardwareLookAndFeel::Knob::FlutedSilver,   43);
}

EchoEchoEditor::~EchoEchoEditor()
{
    panKnob.setLookAndFeel (nullptr);
}

void EchoEchoEditor::placeEcho (const char* id, const juce::String& label,
                                juce::Rectangle<int> cell, HardwareLookAndFeel::Knob style,
                                int knobDiameter)
{
    if (auto* param = echoProcessor.apvts.getParameter (id))
    {
        auto control = std::make_unique<EchoControl> (*this, *param, label, style, knobDiameter);
        control->setBounds (cell);
        addAndMakeVisible (*control);
        echoControls.push_back (std::move (control));
    }
}

//==============================================================================
void EchoEchoEditor::resized()
{
    BasePluginEditor::resized();

    // The base lays the preset bar at y=8; the original device centres the
    // patch strip lower in the header band (y 29..55).
    for (auto* child : getChildren())
        if (child->getHeight() == 26 && child->getY() == 8)
            child->setTopLeftPosition (child->getX(), 29);
}

void EchoEchoEditor::refreshMeters()
{
    // ---- input meter ---------------------------------------------------
    const float peak = echoProcessor.drainInputPeak();
    displayedPeak = std::max (peak, displayedPeak * 0.85f);

    const bool green  = displayedPeak >= 0.10f;
    const bool amber  = displayedPeak >= 0.40f;
    const bool red    = displayedPeak >= 0.90f;
    if (green != litGreen || amber != litAmber || red != litRed)
    {
        litGreen = green; litAmber = amber; litRed = red;
        repaint (922, 30, 26, 31);
    }

    // ---- mode-dependent dimming ---------------------------------------
    if (modeRaw != nullptr)
    {
        const int mode = static_cast<int> (std::lround (modeRaw->load (std::memory_order_relaxed)));
        if (mode != lastMode)
        {
            lastMode = mode;
            if (trigButton != nullptr)
                trigButton->setAlpha (mode == 1 ? 1.0f : 0.4f);
            rollSlider.setAlpha (mode == 2 ? 1.0f : 0.4f);
        }
    }

    // ---- roll readout --------------------------------------------------
    if (rollRaw != nullptr)
    {
        const auto rollText = juce::String (juce::roundToInt (rollRaw->load (std::memory_order_relaxed)));
        if (rollText != lastRollText)
        {
            lastRollText = rollText;
            repaint (100, 264, 40, 20);
        }
    }

    // ---- custom control value sync (30 Hz, host automation etc.) -------
    for (auto& control : echoControls)
        control->syncIfDirty();
    if (modeSwitch != nullptr) modeSwitch->syncIfDirty();
    if (typeSwitch  != nullptr) typeSwitch->syncIfDirty();
    if (bypassLever != nullptr) bypassLever->syncIfDirty();
    if (trigButton != nullptr) trigButton->syncIfDirty();
    if (keepLatch != nullptr) keepLatch->syncIfDirty();
    if (syncLatch != nullptr) syncLatch->syncIfDirty();
    if (pingLatch != nullptr) pingLatch->syncIfDirty();
    if (diffusionLatch != nullptr) diffusionLatch->syncIfDirty();
}

//==============================================================================
void EchoEchoEditor::paint (juce::Graphics& g)
{
    BasePluginEditor::paint (g); // shared steel face + inset

    // ---- header band ---------------------------------------------------
    {
        juce::ColourGradient header (Col::headerTop, 0.0f, static_cast<float> (kHeaderTop),
                                     Col::headerBot, 0.0f, static_cast<float> (kHeaderBottom), false);
        g.setGradientFill (header);
        g.fillRect (54, kHeaderTop, 936, kHeaderBottom - kHeaderTop);
        g.setColour (Col::headerEdge);
        g.fillRect (54, kHeaderBottom - 1, 936, 1);
    }

    // ---- rack rails ----------------------------------------------------
    auto railSeg = [&g] (int x, int y, int w, int h, juce::Colour c)
    {
        g.setColour (c);
        g.fillRect (x, y, w, h);
    };
    auto chromeSeg = [&g] (int x, int y, int w, int h)
    {
        juce::ColourGradient chrome (Col::chromeHi, static_cast<float> (x), static_cast<float> (y),
                                     Col::chromeLo, static_cast<float> (x), static_cast<float> (y + h), false);
        g.setGradientFill (chrome);
        g.fillRect (x, y, w, h);
    };

    // top rail
    railSeg (0, 0, 1044, 9, Col::railBlack);
    g.setColour (juce::Colour (0x5070747A));
    g.fillRect (54, 8, 927, 1);

    // left rail  (black 0-12, chrome 13-21, black 22-34, chrome 35-41, dark 42-54)
    railSeg (0, 0, 13, 300, Col::railBlack);
    chromeSeg (13, 0, 9, 300);
    railSeg (22, 0, 13, 300, Col::railBlack);
    chromeSeg (35, 0, 7, 300);
    railSeg (42, 0, 13, 300, juce::Colour (0xFF232427));

    // right rail (mirrored)
    railSeg (989, 0, 13, 300, juce::Colour (0xFF232427));
    chromeSeg (1002, 0, 7, 300);
    railSeg (1009, 0, 13, 300, Col::railBlack);
    chromeSeg (1022, 0, 9, 300);
    railSeg (1031, 0, 13, 300, Col::railBlack);

    // bottom rail
    railSeg (0, 300, 1044, 17, Col::railBlack);
    {
        juce::ColourGradient chrome (Col::chromeHi, 0.0f, 317.0f, Col::chromeLo, 0.0f, 320.0f, false);
        g.setGradientFill (chrome);
        g.fillRect (0, 317, 1044, 3);
    }

    // ---- section title bars --------------------------------------------
    const auto titleFont = hardware().makeBoldFont (11.0f);
    for (const auto& section : kSections)
    {
        juce::ColourGradient bar (Col::titleTop, 0.0f, static_cast<float> (kTitleTop),
                                  Col::titleBot, 0.0f, static_cast<float> (kTitleBottom), false);
        g.setGradientFill (bar);
        g.fillRoundedRectangle (static_cast<float> (section.x), static_cast<float> (kTitleTop),
                                static_cast<float> (section.w),
                                static_cast<float> (kTitleBottom - kTitleTop), 3.0f);
        g.setColour (Col::text);
        drawTrackedText (g, section.title,
                         { section.x + 4, kTitleTop, section.w - 8, kTitleBottom - kTitleTop },
                         titleFont, 3.5f);
    }

    // ---- red section panels --------------------------------------------
    for (const auto& section : kSections)
    {
        juce::ColourGradient panel (Col::redHi, 0.0f, static_cast<float> (kPanelTop),
                                    Col::redLo, 0.0f, static_cast<float> (kPanelBottom), false);
        g.setGradientFill (panel);
        g.fillRoundedRectangle (static_cast<float> (section.x), static_cast<float> (kPanelTop),
                                static_cast<float> (section.w),
                                static_cast<float> (kPanelBottom - kPanelTop), 3.0f);
        g.setColour (Col::redEdge);
        g.drawRoundedRectangle (static_cast<float> (section.x) + 0.5f,
                                static_cast<float> (kPanelTop) + 0.5f,
                                static_cast<float> (section.w) - 1.0f,
                                static_cast<float> (kPanelBottom - kPanelTop) - 1.0f, 3.0f, 1.0f);
    }

    // ---- dark sub-panels (DIFFUSION / FILTER / LFO) ---------------------
    const juce::Rectangle<int> subs[] { { 375, kSubTop, 153, kPanelBottom - kSubTop },
                                        { 535, kSubTop, 153, kPanelBottom - kSubTop },
                                        { 696, kSubTop, 154, kPanelBottom - kSubTop } };
    for (const auto& sub : subs)
    {
        juce::ColourGradient grad (Col::subHi, 0.0f, static_cast<float> (sub.getY()),
                                   Col::subLo, 0.0f, static_cast<float> (sub.getBottom()), false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (sub.toFloat(), 3.0f);
        g.setColour (Col::subEdge);
        g.drawRoundedRectangle (sub.toFloat().reduced (0.5f), 3.0f, 1.0f);
        g.setColour (Col::subTopLine);
        g.drawHorizontalLine (sub.getY() + 1, sub.getX() + 3.0f, sub.getRight() - 3.0f);
    }

    // ---- light face edge under the panels ------------------------------
    g.setColour (Col::faceEdge);
    g.fillRect (54, kPanelBottom, 936, 5);

    // ---- connector lines ------------------------------------------------
    auto lineOnRed = [&g] (float x1, float y1, float x2, float y2)
    {
        g.setColour (Col::lineOnRed);
        g.drawLine (x1, y1, x2, y2, 1.4f);
    };
    auto lineOnDark = [&g] (float x1, float y1, float x2, float y2)
    {
        g.setColour (Col::lineOnDark);
        g.drawLine (x1, y1, x2, y2, 1.4f);
    };

    // MODE: side label -> Trig, Roll label -> arrow
    lineOnRed (171.0f, 152.0f, 171.0f, 181.0f);
    lineOnRed (149.0f, 152.0f, 149.0f, 240.0f);

    // DELAY: Ping-Pong latch -> label, latch -> Pan knob
    lineOnRed (258.0f, 244.0f, 258.0f, 266.0f);
    lineOnRed (266.0f, 234.0f, 300.0f, 234.0f);

    // FEEDBACK: enable -> SPREAD, SPREAD -> AMOUNT
    lineOnDark (388.0f, 203.0f, 388.0f, 236.0f);
    lineOnDark (437.0f, 234.0f, 466.0f, 234.0f);

    // COLOR: enable -> FREQ, FREQ -> RESO
    lineOnDark (549.0f, 203.0f, 549.0f, 236.0f);
    lineOnDark (599.0f, 234.0f, 627.0f, 234.0f);

    // MODULATION: LFO brackets into RATE / AMOUNT, RATE -> AMOUNT
    lineOnDark (733.0f, 196.0f, 757.0f, 196.0f);
    lineOnDark (733.0f, 196.0f, 733.0f, 214.0f);
    lineOnDark (789.0f, 196.0f, 810.0f, 196.0f);
    lineOnDark (810.0f, 196.0f, 810.0f, 214.0f);
    lineOnDark (760.0f, 234.0f, 788.0f, 234.0f);

    // ---- MODE furniture -------------------------------------------------
    g.setFont (hardware().makeMediumFont (9.5f));

    // roll arrow above the slider
    {
        g.setColour (Col::lineOnRed);
        juce::Path arrow;
        arrow.startNewSubPath (110.0f, 240.0f);
        arrow.lineTo (186.0f, 240.0f);
        arrow.lineTo (186.0f, 235.0f);
        arrow.lineTo (192.0f, 240.5f);
        arrow.lineTo (186.0f, 246.0f);
        arrow.lineTo (186.0f, 241.0f);
        arrow.closeSubPath();
        g.strokePath (arrow, juce::PathStrokeType (1.4f));
    }

    // roll readout: value (left) + ROLL caption (right)
    g.setColour (Col::text);
    g.drawText (lastRollText, 104, 267, 24, 14, juce::Justification::centred, false);
    g.drawText ("ROLL", 161, 267, 32, 14, juce::Justification::centred, false);

    // ---- DELAY furniture ------------------------------------------------
    g.setColour (Col::text);
    g.drawText ("L", 296, 243, 12, 16, juce::Justification::centred, false);
    g.drawText ("R", 342, 243, 12, 16, juce::Justification::centred, false);
    g.drawText ("PAN", 304, 267, 36, 14, juce::Justification::centred, false);

    // ---- sub-panel titles ------------------------------------------------
    g.setColour (Col::text);
    const auto subTitle = hardware().makeMediumFont (11.0f);
    drawTrackedText (g, "DIFFUSION", { 405, 190, 96, 16 }, subTitle, 3.0f);
    drawTrackedText (g, "FILTER",    { 576, 190, 66, 16 }, subTitle, 3.0f);
    drawTrackedText (g, "LFO",       { 745, 190, 56, 16 }, subTitle, 3.0f);

    // ---- MODULATION bipolar marks ---------------------------------------
    g.setFont (hardware().makeMediumFont (11.0f));
    g.setColour (Col::text);
    g.drawText ("-", 733, 150, 12, 12, juce::Justification::centred, false);
    g.drawText ("+", 757, 150, 12, 12, juce::Justification::centred, false);

    // ---- header content --------------------------------------------------
    // bypass captions
    g.setFont (hardware().makeMediumFont (9.0f));
    g.setColour (Col::darkText);
    g.drawText ("Bypass", 118, 27, 44, 13, juce::Justification::centredLeft, false);
    const bool bypassed = bypassRaw != nullptr && bypassRaw->load (std::memory_order_relaxed) >= 0.5f;
    g.setColour (bypassed ? Col::darkText : Col::darkTextDim);
    g.drawText ("On",  118, 40, 44, 11, juce::Justification::centredLeft, false);
    g.setColour (bypassed ? Col::darkTextDim : Col::darkText);
    g.drawText ("Off", 118, 51, 44, 11, juce::Justification::centredLeft, false);

    // logo plaque + wordmark
    g.setColour (Col::plaque);
    g.fillRoundedRectangle (166.0f, 24.0f, 214.0f, 35.0f, 4.0f);
    g.setColour (Col::plaqueEdge);
    g.drawRoundedRectangle (166.5f, 24.5f, 213.0f, 34.0f, 4.0f, 1.0f);

    g.setColour (Col::accent);
    g.drawRoundedRectangle (172.5f, 37.5f, 68.0f, 17.0f, 3.0f, 1.4f);
    g.setFont (hardware().makeBoldFont (12.0f));
    g.drawText ("THE", 173, 37, 67, 18, juce::Justification::centred, false);

    g.setColour (Col::wordmark);
    g.setFont (hardware().makeBoldFont (36.0f));
    g.drawText ("ECHO", 252, 25, 130, 38, juce::Justification::centred, false);

    // INPUT label + meter
    g.setFont (hardware().makeMediumFont (9.5f));
    g.setColour (Col::darkText);
    g.drawText ("INPUT", 880, 40, 42, 14, juce::Justification::centred, false);

    g.setColour (Col::meterBg);
    g.fillRoundedRectangle (922.0f, 30.0f, 26.0f, 31.0f, 3.0f);
    g.setColour (juce::Colour (0xFF141516));
    g.drawRoundedRectangle (922.5f, 30.5f, 25.0f, 30.0f, 3.0f, 1.0f);

    auto segment = [&g] (float y, juce::Colour c, bool lit)
    {
        g.setColour (lit ? c : c.withAlpha (0.16f));
        g.fillRoundedRectangle (925.0f, y, 20.0f, 7.0f, 1.5f);
    };
    segment (33.0f, Col::segRed,   litRed);
    segment (42.0f, Col::segAmber, litAmber);
    segment (51.0f, Col::segGreen, litGreen);

    // screws
    hardware().drawScrew (g, 67.5f, 32.0f, 10.5f);
    hardware().drawScrew (g, 968.5f, 32.0f, 11.0f);
}
