#include "YoinReverbEditor.h"
#include "YoinAssets.h"
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace
{
// Fixed design canvas: the supplied 1000x667 background maps 1:1.
constexpr int kCanvasW = 1000;
constexpr int kCanvasH = 667;

constexpr int kPanel1X = 92;
constexpr int kPanel2X = 368;
constexpr int kPanel3X = 644;
constexpr int kPanelY = 87;
constexpr int kPanelW = 265;

constexpr int kLabelRightOfKnob = 0;
constexpr int kLabelBelowKnob = 1;
constexpr int kLabelOnKnob = 2;
constexpr int kLabelLeftOfKnob = 3;
constexpr int kLabelAboveKnob = 4;
constexpr int kLabelLeftOfSlider = 5;
constexpr int kLabelEndsOfSlider = 6;

const juce::Colour kInkColour { 0xFF22364E };
const juce::Colour kTagFillColour { 0xE9E2CCFF };
const juce::Colour kTagBorderColour { 0xFF8A7A5C };
const juce::Colour kBannerFillColour { 0xEFE3C8FF };
const juce::Colour kSelectedCardColour { 0xFFB3402A };

void drawPaperTag(juce::Graphics& g, juce::Rectangle<int> rect, const juce::String& text,
                  const juce::Font& font)
{
    if (rect.isEmpty())
        return;
    g.setColour(kTagFillColour);
    g.fillRect(rect);
    g.setColour(kTagBorderColour);
    g.drawRect(rect, 1);
    g.setColour(kInkColour);
    g.setFont(font);
    g.drawText(text, rect, juce::Justification::centred, true);
}

class YoinSlider final : public juce::Slider
{
public:
    explicit YoinSlider(std::function<void()> rightClickCallback)
        : juce::Slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox),
          onRightClick(std::move(rightClickCallback))
    {
        setMouseDragSensitivity(150);
        setScrollWheelEnabled(true);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onRightClick)
                onRightClick();
            return;
        }

        juce::Slider::mouseDown(e);
    }

private:
    std::function<void()> onRightClick;
};

juce::Image loadBinaryImage(const char* data, size_t size)
{
    if (data == nullptr || size == 0)
        return {};
    return juce::ImageCache::getFromMemory(data, size);
}

} // namespace

// ===========================================================================
// BoundSlider: one native JUCE slider bound to one AudioProcessorParameter
// (no APVTS in this repo). Right-click opens the shared DAW context menu via
// the inherited BasePluginEditor helper; gestures bracket every drag.
// ===========================================================================
class YoinReverbEditor::BoundSlider final : public juce::Component,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    BoundSlider(YoinReverbEditor& owner,
                juce::AudioProcessorParameter& parameter,
                const juce::String& displayLabel,
                bool rotary,
                int labelModeToUse,
                const juce::String& leftEndText,
                const juce::String& rightEndText)
        : editor(owner),
          param(parameter),
          label(displayLabel),
          isRotary(rotary),
          labelMode(labelModeToUse),
          leftEnd(leftEndText),
          rightEnd(rightEndText),
          slider([this] { editor.showContextMenuForParameter(param, slider); })
    {
        slider.setRange(0.0, 1.0, 0.0);
        slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        if (rotary)
        {
            HardwareLookAndFeel::setKnobStyle(slider, HardwareLookAndFeel::Knob::PointerBlack);
        }
        else
        {
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setSliderSnapsToMousePosition(false);
        }

        slider.onDragStart = [this]
        {
            isDragging = true;
            param.beginChangeGesture();
            editor.updateReadout(param);
        };
        slider.onValueChange = [this]
        {
            if (! syncing)
            {
                const auto newValue = static_cast<float>(slider.getValue());
                if (! juce::approximatelyEqual(param.getValue(), newValue))
                    param.setValueNotifyingHost(newValue);
                editor.updateReadout(param);
            }
        };
        slider.onDragEnd = [this]
        {
            isDragging = false;
            param.endChangeGesture();
            editor.updateReadout(param);
        };
        slider.addMouseListener(this, false);
        addAndMakeVisible(slider);

        if (labelMode == kLabelOnKnob)
        {
            onKnobLabel.setText(label, juce::dontSendNotification);
            onKnobLabel.setJustificationType(juce::Justification::centred);
            onKnobLabel.setFont(editor.hardware().makeBoldFont(13.0f));
            onKnobLabel.setColour(juce::Label::textColourId, kInkColour);
            onKnobLabel.setColour(juce::Label::backgroundColourId, kTagFillColour);
            onKnobLabel.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(onKnobLabel);
        }

        param.addListener(this);
        syncFromParam();
    }

    ~BoundSlider() override
    {
        if (isDragging)
            param.endChangeGesture();
        param.removeListener(this);
        slider.removeMouseListener(this);
    }

    void setIdealBounds(juce::Rectangle<int> rect)
    {
        ideal = rect;
        setBounds(rect);
    }

    juce::Rectangle<int> idealBounds() const { return ideal; }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        if (isRotary)
        {
            if (labelMode == kLabelRightOfKnob)
            {
                const int side = juce::jmin(area.getHeight(), area.getWidth() / 2);
                auto zone = area.removeFromRight(area.getWidth() - side - 8).withHeight(26);
                zone.setY((area.getHeight() - 26) / 2);
                drawPaperTag(g, zone, label, editor.hardware().makeBoldFont(14.0f));
            }
            else if (labelMode == kLabelLeftOfKnob)
            {
                const int labelW = juce::jmin(44, area.getWidth() / 3);
                auto zone = area.removeFromLeft(labelW).withHeight(24);
                zone.setY((area.getHeight() - 24) / 2);
                drawPaperTag(g, zone, label, editor.hardware().makeBoldFont(13.0f));
            }
            else if (labelMode == kLabelBelowKnob)
            {
                auto zone = area.removeFromBottom(19);
                drawPaperTag(g, zone, label, editor.hardware().makeBoldFont(11.5f));
            }
            else if (labelMode == kLabelAboveKnob)
            {
                auto zone = area.removeFromTop(19);
                g.setFont(editor.hardware().makeMediumFont(12.5f));
                g.setColour(kInkColour);
                g.drawText(label, zone, juce::Justification::centred, true);
            }
        }
        else if (labelMode == kLabelLeftOfSlider)
        {
            auto zone = area.removeFromLeft(46).withHeight(22);
            zone.setY((area.getHeight() - 22) / 2);
            drawPaperTag(g, zone, label, editor.hardware().makeBoldFont(12.5f));
        }
        else if (labelMode == kLabelEndsOfSlider)
        {
            const int leftW = 46;
            auto leftZone = area.removeFromLeft(leftW).withHeight(22);
            leftZone.setY((area.getHeight() - 22) / 2);
            drawPaperTag(g, leftZone, leftEnd, editor.hardware().makeBoldFont(11.5f));
            const int rightW = 42;
            auto rightZone = area.removeFromRight(rightW).withHeight(22);
            rightZone.setY((area.getHeight() - 22) / 2);
            g.setColour(kInkColour);
            g.setFont(editor.hardware().makeBoldFont(12.5f));
            g.drawText(rightEnd, rightZone, juce::Justification::centred, true);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();
        if (isRotary)
        {
            juce::Rectangle<int> sliderArea = area;
            if (labelMode == kLabelRightOfKnob)
                sliderArea = area.withWidth(juce::jmin(area.getHeight(), area.getWidth() / 2));
            else if (labelMode == kLabelLeftOfKnob)
            {
                const int labelW = juce::jmin(44, area.getWidth() / 3);
                sliderArea = area.removeFromRight(area.getWidth() - labelW);
            }
            else if (labelMode == kLabelBelowKnob)
                sliderArea = area.withHeight(area.getHeight() - 20);
            else if (labelMode == kLabelAboveKnob)
            {
                sliderArea = area.removeFromBottom(area.getHeight() - 20);
            }

            const int side = juce::jmin(sliderArea.getWidth(), sliderArea.getHeight());
            const auto sliderBounds = sliderArea.withSizeKeepingCentre(side, side);
            slider.setBounds(sliderBounds);

            if (labelMode == kLabelOnKnob)
            {
                const int tagW = juce::roundToInt(static_cast<float>(side) * 0.82f);
                auto tag = sliderBounds.withSizeKeepingCentre(tagW, 20);
                tag.setY(sliderBounds.getCentreY() + 4);
                onKnobLabel.setBounds(tag);
            }
        }
        else if (labelMode == kLabelLeftOfSlider)
        {
            slider.setBounds(area.removeFromLeft(area.getWidth() - 50).translated(4, 0));
        }
        else if (labelMode == kLabelEndsOfSlider)
        {
            auto mid = area.removeFromLeft(area.getWidth() - 46);
            mid = mid.removeFromRight(mid.getWidth() - 44);
            slider.setBounds(mid.translated(2, 0));
        }
        else
        {
            slider.setBounds(area);
        }
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            syncFromParam();
    }

private:
    void syncFromParam()
    {
        syncing = true;
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        syncing = false;
    }

    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    void mouseEnter(const juce::MouseEvent&) override
    {
        editor.updateReadout(param);
    }

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    juce::String label;
    bool isRotary = true;
    int labelMode = kLabelBelowKnob;
    juce::String leftEnd;
    juce::String rightEnd;
    YoinSlider slider;
    juce::Label onKnobLabel;
    juce::Rectangle<int> ideal;
    std::atomic<bool> dirty { false };
    bool syncing = false;
    bool isDragging = false;
};

// ===========================================================================
// CardStrip: the twelve exact Hanafuda crops as clickable selectors for the
// Card choice parameter. Left-click selects (host-notified), right-click
// opens the shared DAW context menu, arrow keys step when focused.
// ===========================================================================
class YoinReverbEditor::CardStrip final : public juce::Component,
                                          private juce::AudioProcessorParameter::Listener
{
public:
    CardStrip(YoinReverbEditor& owner,
              juce::AudioProcessorParameter& parameter,
              const std::array<juce::Image, 12>& imagesToUse,
              const juce::StringArray& namesToUse)
        : editor(owner), param(parameter), images(imagesToUse), names(namesToUse)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(true);
        param.addListener(this);
        syncFromParam();
    }

    ~CardStrip() override
    {
        param.removeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        for (int i = 0; i < 12; ++i)
        {
            const auto rect = cardRect(i);
            const auto& image = images[static_cast<size_t>(i)];
            if (image.isValid())
                g.drawImage(image, rect.toFloat());
            else
            {
                g.setColour(kTagFillColour);
                g.fillRect(rect);
            }

            if (i == selected)
            {
                g.setColour(kSelectedCardColour);
                g.drawRect(rect.expanded(2), 3.0f);
            }
            else if (i == hovered)
            {
                g.setColour(kInkColour.withAlpha(0.85f));
                g.drawRect(rect.expanded(1), 2.0f);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }

        const int index = hitIndex(e.getMouseDownPosition());
        if (index >= 0)
        {
            grabKeyboardFocus();
            setCard(index);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const int index = hitIndex(e.getPosition());
        if (index != hovered)
        {
            hovered = index;
            repaint();
            if (index >= 0 && index < names.size())
                editor.cardLabel.setText(names[index], juce::dontSendNotification);
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (hovered >= 0)
        {
            hovered = -1;
            repaint();
            editor.updateCardReadout();
        }
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        int next = selected;
        if (key == juce::KeyPress::leftKey || key == juce::KeyPress::downKey)
            next = selected - 1;
        else if (key == juce::KeyPress::rightKey || key == juce::KeyPress::upKey)
            next = selected + 1;
        else
            return false;

        next = (next + 12) % 12;
        setCard(next);
        return true;
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire))
            syncFromParam();
    }

private:
    juce::Rectangle<int> cardRect(int index) const
    {
        constexpr int gap = 4;
        const int totalW = getWidth();
        const int totalH = getHeight();
        int cardW = (totalW - 11 * gap) / 12;
        int cardH = juce::roundToInt(static_cast<float>(cardW) * 264.0f / 172.0f);
        if (cardH > totalH)
        {
            cardH = totalH;
            cardW = juce::roundToInt(static_cast<float>(cardH) * 172.0f / 264.0f);
        }
        const int usedW = 12 * cardW + 11 * gap;
        const int startX = (totalW - usedW) / 2;
        const int startY = (totalH - cardH) / 2;
        return { startX + index * (cardW + gap), startY, cardW, cardH };
    }

    int hitIndex(juce::Point<int> pos) const
    {
        for (int i = 0; i < 12; ++i)
        {
            if (cardRect(i).contains(pos))
                return i;
        }
        return -1;
    }

    int indexFromParam() const
    {
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(&param))
            return juce::jlimit(0, 11, choice->getIndex());
        return juce::jlimit(0, 11, juce::roundToInt(param.getValue() * 11.0f));
    }

    void setCard(int index)
    {
        index = juce::jlimit(0, 11, index);
        param.beginChangeGesture();
        param.setValueNotifyingHost(static_cast<float>(index) / 11.0f);
        param.endChangeGesture();
        selected = index;
        repaint();
        editor.updateCardReadout();
    }

    void syncFromParam()
    {
        const int index = indexFromParam();
        if (index != selected)
        {
            selected = index;
            repaint();
        }
        editor.updateCardReadout();
    }

    void parameterValueChanged(int, float) override
    {
        dirty.store(true, std::memory_order_release);
    }

    void parameterGestureChanged(int, bool) override {}

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    const std::array<juce::Image, 12>& images;
    const juce::StringArray& names;
    int selected = 0;
    int hovered = -1;
    std::atomic<bool> dirty { false };
};

// ===========================================================================
// YoinReverbEditor
// ===========================================================================
YoinReverbEditor::YoinReverbEditor(juce::AudioProcessor& processor)
    : BasePluginEditor(processor, CustomPanel{})
{
    // Hide the shared preset bar: the template has a fixed single program
    // and its thin bottom strip carries the value/card readout instead.
    for (auto* child : getChildren())
        child->setVisible(false);

    backgroundImage = loadBinaryImage(YoinAssets::background_png, YoinAssets::background_pngSize);
    fdnDiagram = loadBinaryImage(YoinAssets::fdn16_png, YoinAssets::fdn16_pngSize);
    cardImages[0] = loadBinaryImage(YoinAssets::card01_png, YoinAssets::card01_pngSize);
    cardImages[1] = loadBinaryImage(YoinAssets::card02_png, YoinAssets::card02_pngSize);
    cardImages[2] = loadBinaryImage(YoinAssets::card03_png, YoinAssets::card03_pngSize);
    cardImages[3] = loadBinaryImage(YoinAssets::card04_png, YoinAssets::card04_pngSize);
    cardImages[4] = loadBinaryImage(YoinAssets::card05_png, YoinAssets::card05_pngSize);
    cardImages[5] = loadBinaryImage(YoinAssets::card06_png, YoinAssets::card06_pngSize);
    cardImages[6] = loadBinaryImage(YoinAssets::card07_png, YoinAssets::card07_pngSize);
    cardImages[7] = loadBinaryImage(YoinAssets::card08_png, YoinAssets::card08_pngSize);
    cardImages[8] = loadBinaryImage(YoinAssets::card09_png, YoinAssets::card09_pngSize);
    cardImages[9] = loadBinaryImage(YoinAssets::card10_png, YoinAssets::card10_pngSize);
    cardImages[10] = loadBinaryImage(YoinAssets::card11_png, YoinAssets::card11_pngSize);
    cardImages[11] = loadBinaryImage(YoinAssets::card12_png, YoinAssets::card12_pngSize);

    cardParameter = findParam("card");
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(cardParameter))
        cardNames = choice->choices;
    else
        cardNames = { "01 Matsu", "02 Ume", "03 Sakura", "04 Fuji", "05 Ayame", "06 Botan",
                      "07 Hagi", "08 Susuki", "09 Kiku", "10 Momiji", "11 Yanagi", "12 Kiri" };

    valueLabel.setFont(hardware().makeMediumFont(13.0f));
    valueLabel.setColour(juce::Label::textColourId, kInkColour);
    valueLabel.setJustificationType(juce::Justification::centredLeft);
    valueLabel.setInterceptsMouseClicks(false, false);
    valueLabel.setText("YOIN REVERB", juce::dontSendNotification);
    addAndMakeVisible(valueLabel);

    cardLabel.setFont(hardware().makeMediumFont(13.0f));
    cardLabel.setColour(juce::Label::textColourId, kInkColour);
    cardLabel.setJustificationType(juce::Justification::centredRight);
    cardLabel.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(cardLabel);

    // I. The Registration Notch.
    placeKnob("predelay", "PRE-DELAY",
              { kPanel1X + 16, kPanelY + 84, 234, 88 }, kLabelRightOfKnob);
    placeKnob("earlylevel", "EARLY LEVEL",
              { kPanel1X + 16, kPanelY + 184, 234, 88 }, kLabelRightOfKnob);
    placeLinear("edge", {}, { kPanel1X + 16, kPanelY + 330, 234, 44 },
                kLabelEndsOfSlider, "EDGE", "SOFT");

    // II. Bokashi in Code.
    placeKnob("wash", "WASH", { kPanel2X + 19, kPanelY + 79, 78, 78 }, kLabelOnKnob);
    placeKnob("decay", "DECAY", { kPanel2X + 19, kPanelY + 179, 78, 78 }, kLabelOnKnob);
    placeKnob("size", "SIZE", { kPanel2X + 19, kPanelY + 279, 78, 78 }, kLabelOnKnob);

    // III. Absorbency of Paper.
    placeLinear("damphigh", "HIGH", { kPanel3X + 10, kPanelY + 100, 245, 40 }, kLabelLeftOfSlider);
    placeLinear("dampmid", "MID", { kPanel3X + 10, kPanelY + 140, 245, 40 }, kLabelLeftOfSlider);
    placeLinear("damplow", "LOW", { kPanel3X + 10, kPanelY + 180, 245, 40 }, kLabelLeftOfSlider);
    placeKnob("harmonics", "harmonics", { kPanel3X + 10, kPanelY + 228, 92, 104 }, kLabelAboveKnob);
    placeKnob("moddepth", "DEPTH", { kPanel3X + 118, kPanelY + 240, 64, 78 }, kLabelBelowKnob);
    placeKnob("modrate", "RATE", { kPanel3X + 198, kPanelY + 240, 64, 78 }, kLabelBelowKnob);
    placeKnob("dry", "DRY", { kPanel3X + 8, kPanelY + 324, 104, 86 }, kLabelLeftOfKnob);
    placeKnob("wet", "WET", { kPanel3X + 142, kPanelY + 324, 116, 86 }, kLabelRightOfKnob);

    // IV. The Twelve Cards.
    if (cardParameter != nullptr)
    {
        cardStrip = std::make_unique<CardStrip>(*this, *cardParameter, cardImages, cardNames);
        addAndMakeVisible(*cardStrip);
        cardStrip->setBounds({ 242, 520, 668, 80 });
    }

    setSize(kCanvasW, kCanvasH);
    setResizable(false, false);
    updateCardReadout();
}

YoinReverbEditor::~YoinReverbEditor() = default;

juce::AudioProcessorParameter* YoinReverbEditor::findParam(const juce::String& id)
{
    for (auto* param : getAudioProcessor()->getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
        {
            if (withId->paramID == id)
                return param;
        }
    }
    return nullptr;
}

void YoinReverbEditor::placeKnob(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds, int labelMode)
{
    auto* param = findParam(id);
    if (param == nullptr)
        return;
    auto control = std::make_unique<BoundSlider>(*this, *param, label, true, labelMode, juce::String(), juce::String());
    control->setIdealBounds(bounds);
    addAndMakeVisible(*control);
    controls.push_back(std::move(control));
}

void YoinReverbEditor::placeLinear(const juce::String& id, const juce::String& label,
                                   juce::Rectangle<int> bounds, int labelMode,
                                   const juce::String& leftEnd, const juce::String& rightEnd)
{
    auto* param = findParam(id);
    if (param == nullptr)
        return;
    auto control = std::make_unique<BoundSlider>(*this, *param, label, false, labelMode, leftEnd, rightEnd);
    control->setIdealBounds(bounds);
    addAndMakeVisible(*control);
    controls.push_back(std::move(control));
}

void YoinReverbEditor::updateReadout(juce::AudioProcessorParameter& param)
{
    valueLabel.setText(param.getName(64) + "  " + param.getCurrentValueAsText(),
                       juce::dontSendNotification);
}

void YoinReverbEditor::updateCardReadout()
{
    if (cardParameter == nullptr
        || cardNames.isEmpty())
        return;
    int index = 0;
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(cardParameter))
        index = choice->getIndex();
    else
        index = juce::roundToInt(cardParameter->getValue() * 11.0f);
    index = juce::jlimit(0, cardNames.size() - 1, index);
    cardLabel.setText(cardNames[index], juce::dontSendNotification);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    if (backgroundImage.isValid())
        g.drawImage(backgroundImage, bounds.toFloat());
    else
    {
        g.fillAll(juce::Colour { 0xFF1B2A3D });
    }

    // Wood-bar label.
    g.setColour(kInkColour);
    g.setFont(hardware().makeBoldFont(15.0f));
    g.drawText(juce::String("YOIN REVERB"), juce::Rectangle<int> { 16, 7, 106, 37 },
               juce::Justification::centred, true);

    // Section banners (template titles).
    struct Banner
    {
        int x;
        const char* title;
        const char* subtitle;
    };
    const Banner banners[] = {
        { kPanel1X, "I. THE REGISTRATION NOTCH", "PRE-DELAY & EARLY REFLECTIONS" },
        { kPanel2X, "II. BOKASHI IN CODE", "DIFFUSER & SIXTEEN-BLOCK FDN" },
        { kPanel3X, "III. ABSORBENCY OF PAPER", "DAMPING & TEXTURE" },
    };
    for (const auto& banner : banners)
    {
        const juce::Rectangle<int> rect { banner.x + 10, kPanelY + 10, kPanelW - 20, 54 };
        g.setColour(kBannerFillColour);
        g.fillRect(rect);
        g.setColour(kTagBorderColour);
        g.drawRect(rect, 1);
        g.setColour(kInkColour);
        g.setFont(hardware().makeBoldFont(14.5f));
        g.drawText(banner.title, rect.withHeight(26).translated(0, 4),
                   juce::Justification::centred, true);
        g.setFont(hardware().makeMediumFont(10.5f));
        g.drawText(banner.subtitle, rect.withY(rect.getY() + 30).withHeight(20),
                   juce::Justification::centred, true);
    }

    // FDN x 16 diagram (exact crop from the supplied layout template).
    if (fdnDiagram.isValid())
    {
        const juce::Rectangle<int> rect { kPanel2X + 134, kPanelY + 175, 118, 152 };
        g.drawImage(fdnDiagram, rect.toFloat());
        g.setColour(kTagBorderColour);
        g.drawRect(rect, 1);
    }

    // Column III section labels.
    drawPaperTag(g, { kPanel3X + 93, kPanelY + 74, 80, 20 }, "DAMPING",
                 hardware().makeBoldFont(12.5f));
    drawPaperTag(g, { kPanel3X + 118, kPanelY + 222, 140, 18 }, "MODULATION",
                 hardware().makeBoldFont(11.5f));

    // MIX between the Dry and Wet knobs.
    g.setColour(kInkColour);
    g.setFont(hardware().makeBoldFont(14.0f));
    g.drawText(juce::String("MIX"), juce::Rectangle<int> { kPanel3X + 112, kPanelY + 356, 34, 22 },
               juce::Justification::centred, true);

    // Twelve Cards title block (bottom wide panel, left).
    g.setFont(hardware().makeBoldFont(13.5f));
    g.drawText(juce::String("THE TWELVE CARDS\nMACRO-TOPOLOGY\nMORPHING"),
               juce::Rectangle<int> { 93, 520, 138, 80 }, juce::Justification::centred, true);
}

void YoinReverbEditor::resized()
{
    for (auto& control : controls)
        control->setBounds(control->idealBounds());

    if (cardStrip != nullptr)
        cardStrip->setBounds({ 242, 520, 668, 80 });

    valueLabel.setBounds({ 14, 632, 600, 23 });
    cardLabel.setBounds({ 700, 632, 286, 23 });
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& control : controls)
        control->syncIfDirty();
    if (cardStrip != nullptr)
        cardStrip->syncIfDirty();
}
