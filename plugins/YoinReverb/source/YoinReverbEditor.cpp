#include "YoinReverbEditor.h"
#include "PluginProcessor.h"

#if __has_include("HardwareLookAndFeel.h") && __has_include(<juce_gui_basics/juce_gui_basics.h>)

#if __has_include("YoinReverbAssets.h")
#include "YoinReverbAssets.h"
#define HAS_YOIN_ASSETS 1
#else
#define HAS_YOIN_ASSETS 0
#endif

#include <cmath>

namespace
{
const juce::Colour kInkDark       { 0xFF1C1814 };
const juce::Colour kInkMedium     { 0xFF3D352E };
const juce::Colour kInkVague      { 0xFF72685D };
const juce::Colour kParchmentBg   { 0xFFEFE6D2 };
const juce::Colour kGoldAccent    { 0xFFD89B3A };
const juce::Colour kIndigoAccent  { 0xFF2B4263 };
const juce::Colour kKnobBody      { 0xFF1A1715 };
const juce::Colour kKnobBevel     { 0xFF36312C };
const juce::Colour kKnobPointer   { 0xFFF2ECE1 };
const juce::Colour kSliderTrack   { 0xFF423B33 };
const juce::Colour kSliderThumb   { 0xFFB8B1A5 };
const juce::Colour kSliderThumbHi { 0xFFE0DAD0 };
} // namespace

// Custom Slider supporting rotary and horizontal styles with full DAW context menu support
class YoinReverbEditor::YoinSlider final : public juce::Slider
{
public:
    YoinSlider(YoinReverbEditor& ownerEditor, juce::RangedAudioParameter& parameter, bool isRotaryKnob)
        : editor(ownerEditor), param(parameter), isKnob(isRotaryKnob)
    {
        if (isKnob)
        {
            setSliderStyle(juce::Slider::RotaryVerticalDrag);
            setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            setMouseDragSensitivity(130);
        }
        else
        {
            setSliderStyle(juce::Slider::LinearHorizontal);
            setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            setMouseDragSensitivity(150);
        }

        setScrollWheelEnabled(true);
        setRange(0.0, 1.0, 0.0);
        setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);

        onValueChange = [this]
        {
            const float val = static_cast<float>(getValue());
            if (!juce::approximatelyEqual(param.getValue(), val))
            {
                if (!isDragging) param.beginChangeGesture();
                param.setValueNotifyingHost(val);
                if (!isDragging) param.endChangeGesture();
            }
            updateTooltip();
        };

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

        updateTooltip();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showParameterContextMenu(param, *this);
            return;
        }
        juce::Slider::mouseDown(e);
    }

    void syncFromParam()
    {
        if (!isDragging)
        {
            const double v = static_cast<double>(param.getValue());
            if (!juce::approximatelyEqual(getValue(), v))
                setValue(v, juce::dontSendNotification);
            updateTooltip();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat();

        if (isKnob)
        {
            const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.44f;
            const auto center = bounds.getCentre();

            // Sumi-ink soft shadow underneath knob
            g.setColour(juce::Colour(0x28000000));
            g.fillEllipse(center.x - radius - 3.0f, center.y - radius + 2.0f, (radius + 3.0f) * 2.0f, (radius + 3.0f) * 2.0f);

            // Outer dark rim / bevel
            g.setColour(kKnobBevel);
            g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);

            // Knob body
            const float innerRadius = radius * 0.90f;
            g.setGradientFill(juce::ColourGradient(kKnobBody.brighter(0.08f), center.x, center.y - innerRadius,
                                                   kKnobBody, center.x, center.y + innerRadius, false));
            g.fillEllipse(center.x - innerRadius, center.y - innerRadius, innerRadius * 2.0f, innerRadius * 2.0f);

            // Subtle gold rim indicator when hovering
            if (isMouseOverOrDragging())
            {
                g.setColour(kGoldAccent.withAlpha(0.6f));
                g.drawEllipse(center.x - innerRadius, center.y - innerRadius, innerRadius * 2.0f, innerRadius * 2.0f, 1.2f);
            }

            // White notch / pointer line from center to rim
            const float angle = juce::jmap(static_cast<float>(getValue()), 0.0f, 1.0f, -2.4f, 2.4f);
            const float ptrLen = innerRadius * 0.85f;
            const float px = center.x + ptrLen * std::sin(angle);
            const float py = center.y - ptrLen * std::cos(angle);

            g.setColour(kKnobPointer);
            g.drawLine(center.x, center.y, px, py, 2.2f);

            // Center small brass cap
            g.setColour(kKnobBevel.brighter(0.2f));
            g.fillEllipse(center.x - 3.0f, center.y - 3.0f, 6.0f, 6.0f);
        }
        else
        {
            // Horizontal fader style matching layout.png
            const float trackH = 4.0f;
            const float trackY = bounds.getCentreY() - trackH * 0.5f;
            const float trackX = bounds.getX() + 8.0f;
            const float trackW = bounds.getWidth() - 16.0f;

            // Track shadow and slot
            g.setColour(kSliderTrack.withAlpha(0.4f));
            g.fillRoundedRectangle(trackX - 1.0f, trackY - 1.0f, trackW + 2.0f, trackH + 2.0f, 2.0f);
            g.setColour(kSliderTrack);
            g.fillRoundedRectangle(trackX, trackY, trackW, trackH, 1.5f);

            // Thumb position
            const float thumbW = 18.0f;
            const float thumbH = 14.0f;
            const float normVal = static_cast<float>(getValue());
            const float thumbX = trackX + normVal * (trackW - thumbW);
            const float thumbY = bounds.getCentreY() - thumbH * 0.5f;

            // Thumb shadow
            g.setColour(juce::Colour(0x33000000));
            g.fillRoundedRectangle(thumbX, thumbY + 1.5f, thumbW, thumbH, 2.5f);

            // Thumb metal body
            const auto thumbColour = isMouseOverOrDragging() ? kSliderThumbHi : kSliderThumb;
            g.setGradientFill(juce::ColourGradient(thumbColour.brighter(0.15f), thumbX, thumbY,
                                                   thumbColour.darker(0.2f), thumbX, thumbY + thumbH, false));
            g.fillRoundedRectangle(thumbX, thumbY, thumbW, thumbH, 2.0f);

            // Thumb center groove
            g.setColour(kSliderTrack);
            g.drawLine(thumbX + thumbW * 0.5f, thumbY + 2.0f, thumbX + thumbW * 0.5f, thumbY + thumbH - 2.0f, 1.0f);

            // Outline
            g.setColour(kInkDark.withAlpha(0.6f));
            g.drawRoundedRectangle(thumbX, thumbY, thumbW, thumbH, 2.0f, 1.0f);
        }
    }

private:
    void updateTooltip()
    {
        setTooltip(param.getName(64) + ": " + param.getCurrentValueAsText());
    }

    YoinReverbEditor& editor;
    juce::RangedAudioParameter& param;
    bool isKnob = true;
    bool isDragging = false;
};

// Component displaying the 12 Hanafuda Cards
class YoinReverbEditor::TwelveCardsComponent final : public juce::Component,
                                                     public juce::SettableTooltipClient
{
public:
    TwelveCardsComponent(YoinReverbEditor& ownerEditor, juce::AudioParameterChoice& parameter,
                         const std::array<juce::Image, 12>& images)
        : editor(ownerEditor), cardParam(parameter), cards(images)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showParameterContextMenu(cardParam, *this);
            return;
        }

        const int clickedIndex = getCardIndexAt(e.x);
        if (clickedIndex >= 0 && clickedIndex < 12)
        {
            cardParam.beginChangeGesture();
            cardParam.setValueNotifyingHost(cardParam.convertTo0to1(clickedIndex));
            cardParam.endChangeGesture();
            repaint();
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const int hoverIndex = getCardIndexAt(e.x);
        if (hoverIndex != hoveredCard)
        {
            hoveredCard = hoverIndex;
            if (hoveredCard >= 0 && hoveredCard < 12)
                setTooltip(PluginProcessor::cardNames[hoveredCard]);
            else
                setTooltip({});
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (hoveredCard != -1)
        {
            hoveredCard = -1;
            setTooltip({});
            repaint();
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds();
        const int numCards = 12;
        const float cardGap = 3.0f;
        const float totalGaps = cardGap * static_cast<float>(numCards - 1);
        const float cardWidth = (static_cast<float>(bounds.getWidth()) - totalGaps) / static_cast<float>(numCards);
        const float cardHeight = static_cast<float>(bounds.getHeight());

        const int selectedIdx = cardParam.getIndex();

        for (int i = 0; i < numCards; ++i)
        {
            const float x = static_cast<float>(bounds.getX()) + static_cast<float>(i) * (cardWidth + cardGap);
            const float y = static_cast<float>(bounds.getY());

            const bool isSelected = (i == selectedIdx);
            const bool isHovered = (i == hoveredCard);

            juce::Rectangle<float> cardArea(x, isSelected ? (y - 2.0f) : y, cardWidth, isSelected ? cardHeight : (cardHeight - 2.0f));

            // Drop shadow
            g.setColour(juce::Colour(0x2A000000));
            g.fillRoundedRectangle(cardArea.translated(1.0f, 2.0f), 2.0f);

            // Card background
            g.setColour(juce::Colours::white);
            g.fillRoundedRectangle(cardArea, 2.0f);

            // Card artwork
            if (cards[static_cast<size_t>(i)].isValid())
            {
                g.drawImage(cards[static_cast<size_t>(i)],
                            cardArea.reduced(2.0f),
                            juce::RectanglePlacement::stretchToFit);
            }

            // Card border
            if (isSelected)
            {
                g.setColour(kGoldAccent);
                g.drawRoundedRectangle(cardArea, 2.0f, 2.2f);
            }
            else if (isHovered)
            {
                g.setColour(kIndigoAccent.withAlpha(0.7f));
                g.drawRoundedRectangle(cardArea, 2.0f, 1.5f);
            }
            else
            {
                g.setColour(kInkDark.withAlpha(0.4f));
                g.drawRoundedRectangle(cardArea, 2.0f, 1.0f);
            }
        }
    }

private:
    int getCardIndexAt(int x) const
    {
        const auto bounds = getLocalBounds();
        const int numCards = 12;
        const float cardGap = 3.0f;
        const float totalGaps = cardGap * static_cast<float>(numCards - 1);
        const float cardWidth = (static_cast<float>(bounds.getWidth()) - totalGaps) / static_cast<float>(numCards);

        const float relativeX = static_cast<float>(x - bounds.getX());
        const int idx = static_cast<int>(relativeX / (cardWidth + cardGap));
        return juce::jlimit(0, 11, idx);
    }

    YoinReverbEditor& editor;
    juce::AudioParameterChoice& cardParam;
    const std::array<juce::Image, 12>& cards;
    int hoveredCard = -1;
};

YoinReverbEditor::YoinReverbEditor(PluginProcessor& p)
    : AudioProcessorEditor(&p), processor(p)
{
    // Load embedded artwork assets
#if HAS_YOIN_ASSETS
    backgroundImage = juce::ImageFileFormat::loadFrom(
        YoinReverbAssets::background_png,
        static_cast<size_t>(YoinReverbAssets::background_pngSize));

    cardsStripImage = juce::ImageFileFormat::loadFrom(
        YoinReverbAssets::12cards_png,
        static_cast<size_t>(YoinReverbAssets::12cards_pngSize));
#endif

    // Slice 12 individual cards from the 2268x279 strip (each card 189x279)
    if (cardsStripImage.isValid())
    {
        const int cardW = 189;
        const int cardH = 279;
        for (int i = 0; i < 12; ++i)
        {
            cardImages[static_cast<size_t>(i)] =
                cardsStripImage.getClippedImage(juce::Rectangle<int>(i * cardW, 0, cardW, cardH));
        }
    }

    // Initialize Panel 1 controls
    preDelaySlider = std::make_unique<YoinSlider>(*this, *processor.preDelayParam, true);
    earlyLevelSlider = std::make_unique<YoinSlider>(*this, *processor.earlyLevelParam, true);
    earlySoftSlider = std::make_unique<YoinSlider>(*this, *processor.earlySoftParam, false);

    allSliders.push_back(preDelaySlider.get());
    allSliders.push_back(earlyLevelSlider.get());
    allSliders.push_back(earlySoftSlider.get());

    preDelayLabel.setText("PRE-DELAY", juce::dontSendNotification);
    preDelayLabel.setFont(hardwareLookAndFeel.makeBoldFont(12.0f));
    preDelayLabel.setColour(juce::Label::textColourId, kInkDark);

    earlyLevelLabel.setText("EARLY LEVEL", juce::dontSendNotification);
    earlyLevelLabel.setFont(hardwareLookAndFeel.makeBoldFont(12.0f));
    earlyLevelLabel.setColour(juce::Label::textColourId, kInkDark);

    edgeLabel.setText("EDGE:", juce::dontSendNotification);
    edgeLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    edgeLabel.setColour(juce::Label::textColourId, kInkMedium);

    softLabel.setText("SOFT", juce::dontSendNotification);
    softLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    softLabel.setColour(juce::Label::textColourId, kInkMedium);

    addAndMakeVisible(*preDelaySlider);
    addAndMakeVisible(*earlyLevelSlider);
    addAndMakeVisible(*earlySoftSlider);
    addAndMakeVisible(preDelayLabel);
    addAndMakeVisible(earlyLevelLabel);
    addAndMakeVisible(edgeLabel);
    addAndMakeVisible(softLabel);

    // Initialize Panel 2 controls
    washSlider = std::make_unique<YoinSlider>(*this, *processor.washParam, true);
    decaySlider = std::make_unique<YoinSlider>(*this, *processor.decayParam, true);
    sizeSlider = std::make_unique<YoinSlider>(*this, *processor.sizeParam, true);

    allSliders.push_back(washSlider.get());
    allSliders.push_back(decaySlider.get());
    allSliders.push_back(sizeSlider.get());

    washLabel.setText("WASH", juce::dontSendNotification);
    washLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    washLabel.setColour(juce::Label::textColourId, kInkDark);
    washLabel.setJustificationType(juce::Justification::centred);

    decayLabel.setText("DECAY", juce::dontSendNotification);
    decayLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    decayLabel.setColour(juce::Label::textColourId, kInkDark);
    decayLabel.setJustificationType(juce::Justification::centred);

    sizeLabel.setText("SIZE", juce::dontSendNotification);
    sizeLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    sizeLabel.setColour(juce::Label::textColourId, kInkDark);
    sizeLabel.setJustificationType(juce::Justification::centred);

    addAndMakeVisible(*washSlider);
    addAndMakeVisible(*decaySlider);
    addAndMakeVisible(*sizeSlider);
    addAndMakeVisible(washLabel);
    addAndMakeVisible(decayLabel);
    addAndMakeVisible(sizeLabel);

    // Initialize Panel 3 controls
    dampHighSlider = std::make_unique<YoinSlider>(*this, *processor.dampHighParam, false);
    dampMidSlider = std::make_unique<YoinSlider>(*this, *processor.dampMidParam, false);
    dampLowSlider = std::make_unique<YoinSlider>(*this, *processor.dampLowParam, false);

    allSliders.push_back(dampHighSlider.get());
    allSliders.push_back(dampMidSlider.get());
    allSliders.push_back(dampLowSlider.get());

    dampHighLabel.setText("HIGH", juce::dontSendNotification);
    dampHighLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    dampHighLabel.setColour(juce::Label::textColourId, kInkDark);

    dampMidLabel.setText("MID", juce::dontSendNotification);
    dampMidLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    dampMidLabel.setColour(juce::Label::textColourId, kInkDark);

    dampLowLabel.setText("LOW", juce::dontSendNotification);
    dampLowLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    dampLowLabel.setColour(juce::Label::textColourId, kInkDark);

    harmonicsSlider = std::make_unique<YoinSlider>(*this, *processor.harmonicsParam, true);
    allSliders.push_back(harmonicsSlider.get());

    harmonicsLabel.setText("harmonics", juce::dontSendNotification);
    harmonicsLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    harmonicsLabel.setColour(juce::Label::textColourId, kInkDark);
    harmonicsLabel.setJustificationType(juce::Justification::centred);

    harmonicsSubLabel.setText("soft-clip / even harmonics", juce::dontSendNotification);
    harmonicsSubLabel.setFont(hardwareLookAndFeel.makeRegularFont(9.0f));
    harmonicsSubLabel.setColour(juce::Label::textColourId, kInkVague);
    harmonicsSubLabel.setJustificationType(juce::Justification::centred);

    modDepthSlider = std::make_unique<YoinSlider>(*this, *processor.modDepthParam, true);
    modRateSlider = std::make_unique<YoinSlider>(*this, *processor.modRateParam, true);
    allSliders.push_back(modDepthSlider.get());
    allSliders.push_back(modRateSlider.get());

    modHeaderLabel.setText("MODULATION", juce::dontSendNotification);
    modHeaderLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    modHeaderLabel.setColour(juce::Label::textColourId, kInkDark);
    modHeaderLabel.setJustificationType(juce::Justification::centred);

    modDepthLabel.setText("DEPTH", juce::dontSendNotification);
    modDepthLabel.setFont(hardwareLookAndFeel.makeRegularFont(9.5f));
    modDepthLabel.setColour(juce::Label::textColourId, kInkMedium);
    modDepthLabel.setJustificationType(juce::Justification::centred);

    modRateLabel.setText("RATE", juce::dontSendNotification);
    modRateLabel.setFont(hardwareLookAndFeel.makeRegularFont(9.5f));
    modRateLabel.setColour(juce::Label::textColourId, kInkMedium);
    modRateLabel.setJustificationType(juce::Justification::centred);

    drySlider = std::make_unique<YoinSlider>(*this, *processor.dryLevelParam, true);
    wetSlider = std::make_unique<YoinSlider>(*this, *processor.wetLevelParam, true);
    allSliders.push_back(drySlider.get());
    allSliders.push_back(wetSlider.get());

    dryLabel.setText("DRY", juce::dontSendNotification);
    dryLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    dryLabel.setColour(juce::Label::textColourId, kInkDark);
    dryLabel.setJustificationType(juce::Justification::centred);

    mixLabel.setText("MIX", juce::dontSendNotification);
    mixLabel.setFont(hardwareLookAndFeel.makeBoldFont(12.0f));
    mixLabel.setColour(juce::Label::textColourId, kInkDark);
    mixLabel.setJustificationType(juce::Justification::centred);

    wetLabel.setText("WET", juce::dontSendNotification);
    wetLabel.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    wetLabel.setColour(juce::Label::textColourId, kInkDark);
    wetLabel.setJustificationType(juce::Justification::centred);

    addAndMakeVisible(*dampHighSlider);
    addAndMakeVisible(*dampMidSlider);
    addAndMakeVisible(*dampLowSlider);
    addAndMakeVisible(dampHighLabel);
    addAndMakeVisible(dampMidLabel);
    addAndMakeVisible(dampLowLabel);

    addAndMakeVisible(*harmonicsSlider);
    addAndMakeVisible(harmonicsLabel);
    addAndMakeVisible(harmonicsSubLabel);

    addAndMakeVisible(*modDepthSlider);
    addAndMakeVisible(*modRateSlider);
    addAndMakeVisible(modHeaderLabel);
    addAndMakeVisible(modDepthLabel);
    addAndMakeVisible(modRateLabel);

    addAndMakeVisible(*drySlider);
    addAndMakeVisible(*wetSlider);
    addAndMakeVisible(dryLabel);
    addAndMakeVisible(mixLabel);
    addAndMakeVisible(wetLabel);

    // Initialize Panel 4: The Twelve Cards Component
    twelveCards = std::make_unique<TwelveCardsComponent>(*this, *processor.cardParam, cardImages);
    addAndMakeVisible(*twelveCards);

    setSize(1000, 667);
    startTimerHz(30);
}

YoinReverbEditor::~YoinReverbEditor()
{
    stopTimer();
}

void YoinReverbEditor::timerCallback()
{
    for (auto* s : allSliders)
        s->syncFromParam();

    twelveCards->repaint();
}

void YoinReverbEditor::showParameterContextMenu(juce::AudioProcessorParameter& param, juce::Component& target)
{
    if (auto* hostContext = getHostContext())
    {
        if (auto menu = hostContext->getContextMenuForParameter(&param))
        {
            auto hostPopup = menu->getEquivalentPopupMenu();
            if (hostPopup.getNumItems() > 0)
            {
                hostPopup.addSeparator();
                hostPopup.addItem("Reset to Default", [&param]
                {
                    param.beginChangeGesture();
                    param.setValueNotifyingHost(param.getDefaultValue());
                    param.endChangeGesture();
                });
                hostPopup.setLookAndFeel(&hardwareLookAndFeel);
                hostPopup.showMenuAsync(
                    juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition());
                return;
            }
        }
    }

    juce::PopupMenu fallbackMenu;
    fallbackMenu.setLookAndFeel(&hardwareLookAndFeel);
    fallbackMenu.addItem(1, "Reset to Default");

    fallbackMenu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition(),
        [&param](int result)
        {
            if (result == 1)
            {
                param.beginChangeGesture();
                param.setValueNotifyingHost(param.getDefaultValue());
                param.endChangeGesture();
            }
        });
}

void YoinReverbEditor::drawFdnDiagram(juce::Graphics& g, juce::Rectangle<float> area)
{
    // Draw 4x4 hexagonal FDN lattice matching layout.png
    const float hexRadius = 11.0f;
    const float dx = hexRadius * 1.732f;
    const float dy = hexRadius * 1.50f;

    const float startX = area.getX() + 16.0f;
    const float startY = area.getY() + 14.0f;

    g.setColour(kInkDark.withAlpha(0.65f));

    // Hexagonal lattice nodes and connection lines
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            const float cx = startX + static_cast<float>(c) * dx + (r % 2 == 1 ? dx * 0.5f : 0.0f);
            const float cy = startY + static_cast<float>(r) * dy;

            // Draw hexagon outline
            juce::Path hex;
            for (int k = 0; k < 6; ++k)
            {
                const float a = static_cast<float>(k) * (juce::MathConstants<float>::pi / 3.0f);
                const float hx = cx + hexRadius * std::cos(a);
                const float hy = cy + hexRadius * std::sin(a);
                if (k == 0) hex.startNewSubPath(hx, hy);
                else hex.lineTo(hx, hy);
            }
            hex.closeSubPath();
            g.strokePath(hex, juce::PathStrokeType(1.0f));

            // Center node dot
            g.fillEllipse(cx - 1.5f, cy - 1.5f, 3.0f, 3.0f);

            // Cross-feeding diagonal lines
            if (r < 3 && c < 3)
            {
                const float nextCx = startX + static_cast<float>(c + 1) * dx + ((r + 1) % 2 == 1 ? dx * 0.5f : 0.0f);
                const float nextCy = startY + static_cast<float>(r + 1) * dy;
                g.drawLine(cx, cy, nextCx, nextCy, 0.7f);
            }
        }
    }

    // Label under lattice
    g.setFont(hardwareLookAndFeel.makeBoldFont(10.5f));
    g.setColour(kInkDark);
    g.drawText("FDN ×16", area.removeFromBottom(20.0f), juce::Justification::centred, false);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    // 1. Draw Background artwork
    if (backgroundImage.isValid())
    {
        g.drawImage(backgroundImage, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);
    }
    else
    {
        // Fallback wood and parchment texture
        g.fillAll(juce::Colour(0xFF2A2118));
        g.setColour(kParchmentBg);
        g.fillRoundedRectangle(90.0f, 87.0f, 269.0f, 410.0f, 4.0f);
        g.fillRoundedRectangle(366.0f, 87.0f, 269.0f, 410.0f, 4.0f);
        g.fillRoundedRectangle(643.0f, 87.0f, 267.0f, 410.0f, 4.0f);
        g.fillRoundedRectangle(79.0f, 504.0f, 842.0f, 112.0f, 4.0f);
    }

    // 2. Top-left badge title on wooden beam (x=16, y=7, w=107, h=37)
    g.setColour(kInkDark);
    g.setFont(hardwareLookAndFeel.makeBoldFont(13.0f));
    g.drawText("YOIN", 16, 12, 107, 16, juce::Justification::centred, false);
    g.setFont(hardwareLookAndFeel.makeRegularFont(9.0f));
    g.drawText("REVERB · 余韻", 16, 26, 107, 12, juce::Justification::centred, false);

    // 3. Panel 1 Header: I. THE REGISTRATION NOTCH
    g.setColour(kInkDark);
    g.setFont(hardwareLookAndFeel.makeBoldFont(13.0f));
    g.drawText("I. THE REGISTRATION NOTCH", 95, 102, 260, 20, juce::Justification::centred, false);
    g.setFont(hardwareLookAndFeel.makeRegularFont(10.5f));
    g.setColour(kInkMedium);
    g.drawText("• PRE-DELAY & EARLY REFLECTIONS", 95, 122, 260, 16, juce::Justification::centred, false);

    // 4. Panel 2 Header: II. BOKASHI IN CODE
    g.setColour(kInkDark);
    g.setFont(hardwareLookAndFeel.makeBoldFont(13.0f));
    g.drawText("II. BOKASHI IN CODE •", 370, 102, 260, 20, juce::Justification::centred, false);
    g.setFont(hardwareLookAndFeel.makeRegularFont(10.5f));
    g.setColour(kInkMedium);
    g.drawText("DIFFUSER & SIXTEEN-BLOCK FDN", 370, 122, 260, 16, juce::Justification::centred, false);

    // FDN lattice diagram in Panel 2 right column
    drawFdnDiagram(g, juce::Rectangle<float>(492.0f, 215.0f, 132.0f, 175.0f));

    // 5. Panel 3 Header: III. ABSORBENCY OF PAPER
    g.setColour(kInkDark);
    g.setFont(hardwareLookAndFeel.makeBoldFont(13.0f));
    g.drawText("III. ABSORBENCY OF PAPER •", 646, 102, 260, 20, juce::Justification::centred, false);
    g.setFont(hardwareLookAndFeel.makeRegularFont(10.5f));
    g.setColour(kInkMedium);
    g.drawText("DAMPING & TEXTURE", 646, 122, 260, 16, juce::Justification::centred, false);

    // Subheading: DAMPING
    g.setFont(hardwareLookAndFeel.makeBoldFont(11.5f));
    g.setColour(kInkDark);
    g.drawText("DAMPING", 646, 150, 260, 16, juce::Justification::centred, false);

    // Subtle divider above modulation & harmonics
    g.setColour(kInkDark.withAlpha(0.25f));
    g.drawLine(665.0f, 268.0f, 895.0f, 268.0f, 1.0f);

    // 6. Panel 4 Header on Left: THE TWELVE CARDS
    g.setColour(kInkDark);
    g.setFont(hardwareLookAndFeel.makeBoldFont(12.5f));
    g.drawText("THE TWELVE CARDS", 90, 526, 148, 18, juce::Justification::left, false);
    g.setFont(hardwareLookAndFeel.makeBoldFont(11.0f));
    g.drawText("MACRO-TOPOLOGY", 90, 545, 148, 16, juce::Justification::left, false);
    g.drawText("MORPHING", 90, 563, 148, 16, juce::Justification::left, false);
}

void YoinReverbEditor::resized()
{
    // Panel 1: Registration Notch layout
    preDelaySlider->setBounds(122, 165, 68, 68);
    preDelayLabel.setBounds(198, 185, 120, 26);

    earlyLevelSlider->setBounds(122, 265, 68, 68);
    earlyLevelLabel.setBounds(198, 285, 120, 26);

    edgeLabel.setBounds(108, 412, 45, 22);
    earlySoftSlider->setBounds(154, 412, 142, 22);
    softLabel.setBounds(302, 412, 45, 22);

    // Panel 2: Bokashi in Code layout
    washSlider->setBounds(395, 160, 62, 62);
    washLabel.setBounds(395, 224, 62, 18);

    decaySlider->setBounds(395, 255, 62, 62);
    decayLabel.setBounds(395, 319, 62, 18);

    sizeSlider->setBounds(395, 350, 62, 62);
    sizeLabel.setBounds(395, 414, 62, 18);

    // Panel 3: Absorbency of Paper layout
    dampHighLabel.setBounds(662, 172, 42, 22);
    dampHighSlider->setBounds(706, 172, 184, 22);

    dampMidLabel.setBounds(662, 202, 42, 22);
    dampMidSlider->setBounds(706, 202, 184, 22);

    dampLowLabel.setBounds(662, 232, 42, 22);
    dampLowSlider->setBounds(706, 232, 184, 22);

    harmonicsLabel.setBounds(662, 274, 80, 16);
    harmonicsSlider->setBounds(672, 292, 60, 60);
    harmonicsSubLabel.setBounds(646, 354, 112, 14);

    modHeaderLabel.setBounds(762, 274, 128, 16);
    modDepthSlider->setBounds(768, 294, 52, 52);
    modDepthLabel.setBounds(768, 348, 52, 14);

    modRateSlider->setBounds(832, 294, 52, 52);
    modRateLabel.setBounds(832, 348, 52, 14);

    dryLabel.setBounds(672, 400, 36, 22);
    drySlider->setBounds(710, 382, 56, 56);
    mixLabel.setBounds(768, 400, 32, 22);
    wetSlider->setBounds(802, 382, 56, 56);
    wetLabel.setBounds(860, 400, 36, 22);

    // Panel 4: The Twelve Cards
    twelveCards->setBounds(246, 514, 660, 92);
}

#else

YoinReverbEditor::YoinReverbEditor(PluginProcessor& p) : juce::AudioProcessorEditor(&p) {}

#endif
