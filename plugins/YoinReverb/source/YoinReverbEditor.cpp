#include "YoinReverbEditor.h"

#include "PluginProcessor.h"
#include "YoinReverbAssets.h"

#include <functional>

namespace
{

const juce::Colour kInk { 0xFF1F2A37 };
const juce::Colour kInkMuted { 0xFF4A5560 };
const juce::Colour kValueHover { 0xFF9A5B00 };
const juce::Colour kTitleStrip { 0xD9F2EAD8 };
const juce::Colour kCardActive { 0xFFC07A1A };

constexpr int kEditorWidth = 1200;
constexpr int kEditorHeight = 800;

// Card strip geometry measured from the supplied artwork (DESIGN.md §6):
// frames repeat at exactly 186 px pitch, outer frame x=25+186*i..196+186*i,
// y=9..272.
constexpr int kCardSrcX0 = 25;
constexpr int kCardSrcPitch = 186;
constexpr int kCardSrcY = 9;
constexpr int kCardSrcW = 172;
constexpr int kCardSrcH = 264;

const char* const kCardMonthLabels[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};
const char* const kCardTooltips[12] = {
    "January - Matsu (Pine)", "February - Ume (Plum)", "March - Sakura (Cherry)",
    "April - Fuji (Wisteria)", "May - Ayame (Iris)", "June - Botan (Peony)",
    "July - Hagi (Bush Clover)", "August - Susuki (Pampas Grass)", "September - Kiku (Chrysanthemum)",
    "October - Momiji (Maple)", "November - Yanagi (Willow)", "December - Kiri (Paulownia)"
};

// Rotary/linear parameter control with paper styling. Binding, gesture
// handling, double-click reset and the right-click context menu follow
// the shared ParameterControl pattern (BasePluginEditor.cpp); only the
// colours differ, because the shared light-on-dark labels are illegible
// on washi paper (DESIGN.md §8).
class ParamSlider final : public juce::Slider
{
public:
    explicit ParamSlider(std::function<void()> popupCallback)
        : juce::Slider(juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox),
          onPopup(std::move(popupCallback))
    {
        setMouseDragSensitivity(130);
        setScrollWheelEnabled(true);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onPopup)
                onPopup();
            return;
        }
        juce::Slider::mouseDown(e);
    }

private:
    std::function<void()> onPopup;
};

} // namespace

class YoinReverbEditor::ParamControlUI final : public juce::Component,
                                                private juce::AudioProcessorParameter::Listener
{
public:
    enum class Mode
    {
        LabelAbove, // name strip above rotary knob (Panels II/III)
        LabelRight, // knob left, name/value right (Panel I, layout template)
        Horizontal  // linear track (Damping sliders, Edge slider)
    };

    ParamControlUI(YoinReverbEditor& ownerEditor, juce::AudioProcessorParameter& parameter,
                   Mode modeToUse, const juce::String& displayLabel, bool invertForDisplay = false,
                   const juce::String& leftPole = {}, const juce::String& rightPole = {})
        : editor(ownerEditor),
          param(parameter),
          mode(modeToUse),
          inverted(invertForDisplay),
          hasPoles(leftPole.isNotEmpty() || rightPole.isNotEmpty()),
          slider([this] { editor.showContextMenuForParameter(param, slider); })
    {
        if (mode == Mode::Horizontal)
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
        else
            HardwareLookAndFeel::setKnobStyle(slider, HardwareLookAndFeel::Knob::PointerBlack);

        const double defaultNorm = static_cast<double>(param.getDefaultValue());
        slider.setDoubleClickReturnValue(true, inverted ? 1.0 - defaultNorm : defaultNorm);

        nameLabel.setText(displayLabel.toUpperCase(), juce::dontSendNotification);
        nameLabel.setJustificationType(juce::Justification::centred);
        nameLabel.setFont(editor.hardware().makeBoldFont(mode == Mode::LabelRight ? 14.0f : 12.0f));
        nameLabel.setColour(juce::Label::textColourId, kInk);
        nameLabel.setInterceptsMouseClicks(false, false);
        if (mode == Mode::LabelAbove)
            nameLabel.setColour(juce::Label::backgroundColourId, juce::Colour(0xE6F2EAD8));
        addAndMakeVisible(nameLabel);

        leftPoleLabel.setText(leftPole, juce::dontSendNotification);
        leftPoleLabel.setJustificationType(juce::Justification::centred);
        leftPoleLabel.setFont(editor.hardware().makeBoldFont(11.0f));
        leftPoleLabel.setColour(juce::Label::textColourId, kInk);
        leftPoleLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(leftPoleLabel);

        rightPoleLabel.setText(rightPole, juce::dontSendNotification);
        rightPoleLabel.setJustificationType(juce::Justification::centred);
        rightPoleLabel.setFont(editor.hardware().makeBoldFont(11.0f));
        rightPoleLabel.setColour(juce::Label::textColourId, kInk);
        rightPoleLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(rightPoleLabel);

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setFont(editor.hardware().makeRegularFont(12.5f));
        valueLabel.setColour(juce::Label::textColourId, kInkMuted);
        valueLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel);

        slider.onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
            updateValueColour();
        };
        slider.onDragEnd = [this]
        {
            isDragging = false;
            param.endChangeGesture();
            updateValueColour();
        };
        slider.onValueChange = [this]
        {
            const double raw = slider.getValue();
            const float newVal = static_cast<float>(inverted ? 1.0 - raw : raw);
            if (!juce::approximatelyEqual(param.getValue(), newVal))
            {
                if (!isDragging)
                    param.beginChangeGesture();
                param.setValueNotifyingHost(newVal);
                if (!isDragging)
                    param.endChangeGesture();
            }
            refreshValueText();
        };
        slider.addMouseListener(this, false);
        addAndMakeVisible(slider);

        param.addListener(this);
        syncFromParam();
    }

    ~ParamControlUI() override
    {
        slider.removeMouseListener(this);
        param.removeListener(this);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        if (mode == Mode::LabelAbove)
        {
            nameLabel.setBounds(area.removeFromTop(18));
            valueLabel.setBounds(area.removeFromBottom(18));
            const int side = juce::jmin(area.getWidth(), area.getHeight());
            slider.setBounds(area.withSizeKeepingCentre(side, side));
        }
        else if (mode == Mode::LabelRight)
        {
            const int knobSide = juce::jmin(static_cast<int>(area.getWidth() * 0.42f), area.getHeight());
            slider.setBounds(area.withSizeKeepingCentre(knobSide, knobSide).withX(area.getX() + 4));
            auto labels = area.withTrimmedLeft(knobSide + 14);
            nameLabel.setBounds(labels.removeFromTop(labels.getHeight() / 2));
            valueLabel.setBounds(labels);
        }
        else // Horizontal
        {
            if (hasPoles)
            {
                leftPoleLabel.setBounds(area.removeFromLeft(56));
                rightPoleLabel.setBounds(area.removeFromRight(56));
            }
            else
            {
                nameLabel.setBounds(area.removeFromLeft(56));
                valueLabel.setBounds(area.removeFromRight(62));
                leftPoleLabel.setBounds({});
                rightPoleLabel.setBounds({});
            }
            valueLabel.setBounds(area.removeFromBottom(18));
            slider.setBounds(area.withHeight(juce::jmin(24, area.getHeight()))
                                 .withSizeKeepingCentre(area.getWidth(), juce::jmin(24, area.getHeight())));
        }
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            syncFromParam();
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    void mouseEnter(const juce::MouseEvent&) override
    {
        isHovered = true;
        updateValueColour();
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        isHovered = false;
        updateValueColour();
    }

    void syncFromParam()
    {
        const double norm = static_cast<double>(param.getValue());
        slider.setValue(inverted ? 1.0 - norm : norm, juce::dontSendNotification);
        refreshValueText();
    }

    void refreshValueText()
    {
        valueLabel.setText(param.getCurrentValueAsText(), juce::dontSendNotification);
    }

    void updateValueColour()
    {
        valueLabel.setColour(juce::Label::textColourId, (isHovered || isDragging) ? kValueHover : kInkMuted);
    }

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    Mode mode;
    bool inverted;
    bool hasPoles;
    ParamSlider slider;
    juce::Label nameLabel;
    juce::Label leftPoleLabel;
    juce::Label rightPoleLabel;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParamControlUI)
};

class YoinReverbEditor::CardButton final : public juce::Component,
                                                public juce::TooltipClient,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    CardButton(YoinReverbEditor& ownerEditor, juce::AudioProcessorParameter& parameter,
               int cardIndex, juce::Image strip)
        : editor(ownerEditor), param(parameter), index(cardIndex), cardsImage(std::move(strip))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        active = param.getValue() >= 0.5f;
        param.addListener(this);
    }

    ~CardButton() override { param.removeListener(this); }

    juce::String getTooltip() override { return kCardTooltips[index]; }

    void paint(juce::Graphics& g) override
    {
        auto imageArea = getLocalBounds().removeFromTop(getHeight() - 16);
        if (cardsImage.isValid())
        {
            g.drawImage(cardsImage, imageArea.getX(), imageArea.getY(),
                        imageArea.getWidth(), imageArea.getHeight(),
                        kCardSrcX0 + kCardSrcPitch * index, kCardSrcY,
                        kCardSrcW, kCardSrcH, false);
        }
        g.setColour(active ? kCardActive : kInk.withAlpha(0.55f));
        g.drawRect(imageArea, active ? 3 : 1);
        g.setFont(editor.hardware().makeBoldFont(active ? 11.0f : 10.0f));
        g.setColour(active ? kCardActive : kInkMuted);
        g.drawText(kCardMonthLabels[index],
                   juce::Rectangle<int>(0, getHeight() - 16, getWidth(), 16),
                   juce::Justification::centred, false);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        if (e.mods.isLeftButtonDown())
        {
            param.beginChangeGesture();
            param.setValueNotifyingHost(active ? 0.0f : 1.0f);
            param.endChangeGesture();
            active = !active;
            repaint();
        }
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        param.beginChangeGesture();
        param.setValueNotifyingHost(param.getDefaultValue());
        param.endChangeGesture();
        active = param.getValue() >= 0.5f;
        repaint();
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
        {
            const bool now = param.getValue() >= 0.5f;
            if (now != active)
            {
                active = now;
                repaint();
            }
        }
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    int index;
    juce::Image cardsImage;
    bool active = false;
    std::atomic<bool> dirty { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CardButton)
};

namespace
{

void drawPanelTitle(juce::Graphics& g, HardwareLookAndFeel& hardware, int x, int y, int w,
                    const juce::String& title, const juce::String& subtitle)
{
    g.setColour(kTitleStrip);
    g.fillRoundedRectangle(static_cast<float>(x - 6), static_cast<float>(y - 4),
                           static_cast<float>(w + 12), 50.0f, 3.0f);
    g.setColour(kInk);
    g.setFont(hardware.makeBoldFont(17.0f));
    g.drawText(title, x, y, w, 24, juce::Justification::left, false);
    g.setFont(hardware.makeMediumFont(11.5f));
    g.drawText(subtitle, x, y + 25, w, 18, juce::Justification::left, false);
}

void drawHexagonTiling(juce::Graphics& g, juce::Rectangle<int> area)
{
    const float r = 20.0f;
    const float dx = 1.7320508f * r;
    const float dy = 1.5f * r;
    g.setColour(kInk.withAlpha(0.45f));
    const juce::PathStrokeType stroke(1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    int row = 0;
    for (float cy = area.getY() + r; cy < area.getBottom() - r * 0.5f; cy += dy, ++row)
    {
        const float offset = (row % 2 == 0) ? 0.0f : dx * 0.5f;
        for (float cx = area.getX() + r + offset; cx < area.getRight() - r * 0.5f; cx += dx)
        {
            juce::Path hex;
            for (int k = 0; k < 6; ++k)
            {
                const float a = static_cast<float>(k) * 1.0471976f - 1.5707963f;
                const float px = cx + r * std::cos(a);
                const float py = cy + r * std::sin(a);
                if (k == 0)
                    hex.startNewSubPath(px, py);
                else
                    hex.lineTo(px, py);
            }
            hex.closeSubPath();
            g.strokePath(hex, stroke);
        }
    }
}

} // namespace

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel{}),
      proc(processorRef),
      background(juce::ImageCache::getFromMemory(YoinReverbAssets::background_png,
                                                 YoinReverbAssets::background_pngSize)),
      cardsStrip(juce::ImageCache::getFromMemory(YoinReverbAssets::cards_png,
                                                 YoinReverbAssets::cards_pngSize))
{
    auto addKnob = [this](const char* id, const char* label, juce::Rectangle<int> bounds,
                          ParamControlUI::Mode mode)
    {
        if (auto* param = findParam(id))
        {
            auto control = std::make_unique<ParamControlUI>(*this, *param, mode, label);
            addAndMakeVisible(*control);
            control->setBounds(bounds);
            controls.push_back(std::move(control));
        }
    };

    auto addSlider = [this](const char* id, const char* label, juce::Rectangle<int> bounds,
                            bool inverted = false, const juce::String& leftPole = {},
                            const juce::String& rightPole = {})
    {
        if (auto* param = findParam(id))
        {
            auto control = std::make_unique<ParamControlUI>(*this, *param, ParamControlUI::Mode::Horizontal,
                                                            label, inverted, leftPole, rightPole);
            addAndMakeVisible(*control);
            control->setBounds(bounds);
            controls.push_back(std::move(control));
        }
    };

    using Mode = ParamControlUI::Mode;

    // Panel I — The Registration Notch (knob left, label right, per template).
    addKnob("pre_delay", "PRE-DELAY", { 126, 182, 284, 96 }, Mode::LabelRight);
    addKnob("early_level", "EARLY LEVEL", { 126, 296, 284, 96 }, Mode::LabelRight);
    addSlider("edge", "", { 126, 458, 284, 56 }, true, "EDGE", "SOFT");

    // Panel II — Bokashi in Code.
    addKnob("wash", "WASH", { 458, 178, 112, 106 }, Mode::LabelAbove);
    addKnob("decay", "DECAY", { 458, 300, 112, 106 }, Mode::LabelAbove);
    addKnob("size", "SIZE", { 458, 422, 112, 106 }, Mode::LabelAbove);

    // Panel III — The Absorbency of Paper.
    addSlider("damping_high", "HIGH", { 788, 192, 288, 38 });
    addSlider("damping_mid", "MID", { 788, 236, 288, 38 });
    addSlider("damping_low", "LOW", { 788, 280, 288, 38 });
    addKnob("harmonics", "Harmonics", { 788, 338, 96, 98 }, Mode::LabelAbove);
    addKnob("mod_depth", "DEPTH", { 908, 360, 84, 98 }, Mode::LabelAbove);
    addKnob("mod_rate", "RATE", { 994, 360, 84, 98 }, Mode::LabelAbove);
    addKnob("dry_level", "DRY", { 802, 488, 96, 100 }, Mode::LabelAbove);
    addKnob("wet_level", "WET", { 978, 488, 96, 100 }, Mode::LabelAbove);

    // The Twelve Cards strip (exact artwork tiles, DESIGN.md §6).
    static const char* const cardIds[12] = {
        "card_matsu", "card_ume", "card_sakura", "card_fuji", "card_ayame", "card_botan",
        "card_hagi", "card_susuki", "card_kiku", "card_momiji", "card_yanagi", "card_kiri"
    };
    for (int i = 0; i < 12; ++i)
    {
        if (auto* param = findParam(cardIds[i]))
        {
            auto card = std::make_unique<CardButton>(*this, *param, i, cardsStrip);
            addAndMakeVisible(*card);
            card->setBounds(288 + i * 66, 618, 62, 112);
            cardButtons[static_cast<size_t>(i)] = std::move(card);
        }
    }

    setOpaque(true);
    setSize(kEditorWidth, kEditorHeight);
}

YoinReverbEditor::~YoinReverbEditor()
{
    cardButtons = {};
    controls.clear();
}

juce::AudioProcessorParameter* YoinReverbEditor::findParam(const juce::String& id)
{
    for (auto* param : proc.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            if (withId->paramID == id)
                return param;
    return nullptr;
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    if (background.isValid())
        g.drawImage(background, getLocalBounds().toFloat(),
                    juce::RectanglePlacement::fillDestination);
    else
        g.fillAll(juce::Colour(0xFF18222E));

    // Name plate on the wooden top bar (measured rect, DESIGN.md §8).
    g.setColour(kInk);
    g.setFont(hardware().makeBoldFont(19.0f));
    g.drawText("YOIN", 19, 14, 127, 34, juce::Justification::centred, false);

    drawPanelTitle(g, hardware(), 126, 116, 284, "I. THE REGISTRATION NOTCH", "PRE-DELAY & EARLY REFLECTIONS");
    drawPanelTitle(g, hardware(), 458, 116, 284, "II. BOKASHI IN CODE", "DIFFUSER & SIXTEEN-BLOCK FDN");
    drawPanelTitle(g, hardware(), 790, 116, 284, "III. ABSORBENCY OF PAPER", "DAMPING & TEXTURE");

    drawHexagonTiling(g, { 586, 238, 158, 196 });
    g.setColour(kInk);
    g.setFont(hardware().makeBoldFont(13.0f));
    g.drawText("FDN x16", 586, 438, 158, 18, juce::Justification::centred, false);

    g.setFont(hardware().makeBoldFont(13.0f));
    g.drawText("DAMPING", 788, 168, 288, 18, juce::Justification::centred, false);
    g.setFont(hardware().makeBoldFont(12.0f));
    g.drawText("MODULATION", 900, 336, 184, 16, juce::Justification::centred, false);
    g.setFont(hardware().makeBoldFont(13.0f));
    g.drawText("MIX", 914, 462, 80, 18, juce::Justification::centred, false);

    g.setFont(hardware().makeBoldFont(16.0f));
    g.drawText("THE TWELVE CARDS", 113, 638, 170, 22, juce::Justification::left, false);
    g.setFont(hardware().makeMediumFont(12.0f));
    g.drawText("MACRO-TOPOLOGY", 113, 662, 170, 18, juce::Justification::left, false);
    g.drawText("MORPHING", 113, 681, 170, 18, juce::Justification::left, false);
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized(); // positions the shared preset bar on the wooden top bar
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& control : controls)
        control->syncIfDirty();
    for (auto& card : cardButtons)
        if (card != nullptr)
            card->syncIfDirty();
}
