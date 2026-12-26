#include "YoinReverbEditor.h"
#include "YoinAssets.h"

#include <atomic>
#include <cmath>
#include <functional>

namespace
{

constexpr int kDesignW = 1000;
constexpr int kDesignH = 667;

const juce::Colour kInk { 0xFF21303F };      // indigo ink on parchment
const juce::Colour kInkSoft { 0xFF4A5A6E };
const juce::Colour kAccent { 0xFFA63D40 };   // card-selected crimson

class PopupSlider final : public juce::Slider
{
public:
    std::function<void()> onPopup;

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
};

} // namespace


// Rotary knob bound directly to a float parameter (normalised 0..1
// slider space mirrors the host-stored value). Right-click opens the
// DAW context menu; double-click returns to the parameter default.
class YoinReverbEditor::YoinKnob final : public juce::Component,
                       private juce::AudioProcessorParameter::Listener,
                       private juce::Slider::Listener
{
public:
    YoinKnob(juce::AudioProcessorParameter* parameter, const juce::String& name, bool labelRight,
               HardwareLookAndFeel::Knob style, HardwareLookAndFeel& hardware,
               std::function<void(juce::AudioProcessorParameter&, juce::Component&)> popup)
        : param_(parameter), labelRight_(labelRight)
    {
        slider_.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider_.setTextBoxStyle(juce::Slider::NoTextBox, 0, 0, 0);
        slider_.setRange(0.0, 1.0, 0.0001);
        slider_.setMouseDragSensitivity(140);
        slider_.setScrollWheelEnabled(true);
        HardwareLookAndFeel::setKnobStyle(slider_, style);
        slider_.setDoubleClickReturnValue(true, param_->getDefaultValue());
        slider_.onPopup = [this, popup] { popup(*param_, slider_); };
        slider_.addListener(this);
        addAndMakeVisible(slider_);

        nameLabel_.setText(name, juce::dontSendNotification);
        nameLabel_.setJustificationType(labelRight_ ? juce::Justification::left
                                                    : juce::Justification::centred);
        nameLabel_.setFont(hardware.makeBoldFont(labelRight_ ? 15.0f : 12.0f));
        nameLabel_.setColour(juce::Label::textColourId, kInk);
        nameLabel_.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(nameLabel_);

        valueLabel_.setJustificationType(labelRight_ ? juce::Justification::left
                                                     : juce::Justification::centred);
        valueLabel_.setFont(hardware.makeRegularFont(labelRight_ ? 13.0f : 11.0f));
        valueLabel_.setColour(juce::Label::textColourId, kInkSoft);
        valueLabel_.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel_);

        param_->addListener(this);
        syncFromParam();
    }

    ~YoinKnob() override
    {
        param_->removeListener(this);
        slider_.removeListener(this);
    }

    void resized() override
    {
        const int w = getWidth();
        const int h = getHeight();
        if (labelRight_)
        {
            const int knob = std::max(16, h - 8);
            slider_.setBounds(0, (h - knob) / 2, knob, knob);
            const int lx = knob + 12;
            nameLabel_.setBounds(lx, h / 2 - 20, std::max(0, w - lx), 20);
            valueLabel_.setBounds(lx, h / 2 + 2, std::max(0, w - lx), 18);
        }
        else
        {
            const int knob = std::max(16, std::min(w, h - 36));
            slider_.setBounds((w - knob) / 2, 0, knob, knob);
            nameLabel_.setBounds(0, knob + 2, w, 16);
            valueLabel_.setBounds(0, knob + 18, w, 16);
        }
    }

private:
    void syncFromParam()
    {
        syncing_ = true;
        slider_.setValue(param_->getValue(), juce::dontSendNotification);
        valueLabel_.setText(param_->getCurrentValueAsText(), juce::dontSendNotification);
        syncing_ = false;
    }

    // Listener may fire on the audio thread (host automation): only
    // flag dirty here; the editor's timer syncs UI on the message thread.
    void parameterValueChanged(int, float) override
    {
        dirty_.store(true, std::memory_order_relaxed);
    }
    void parameterGestureChanged(int, bool) override {}

public:
    void syncIfDirty()
    {
        if (dirty_.exchange(false, std::memory_order_relaxed))
            syncFromParam();
    }

private:

    void sliderValueChanged(juce::Slider*) override
    {
        if (! syncing_)
            param_->setValueNotifyingHost(static_cast<float>(slider_.getValue()));
    }
    void sliderDragStarted(juce::Slider*) override
    {
        if (! syncing_)
            param_->beginChangeGesture();
    }
    void sliderDragEnded(juce::Slider*) override
    {
        if (! syncing_)
            param_->endChangeGesture();
    }

    juce::AudioProcessorParameter* param_;
    bool labelRight_;
    bool syncing_ = false;
    std::atomic<bool> dirty_ { true };
    PopupSlider slider_;
    juce::Label nameLabel_;
    juce::Label valueLabel_;
};

// Horizontal slider (Edge<->Soft, Damping bands) with the same binding
// and context-menu behaviour as YoinKnob.
class YoinReverbEditor::YoinHSlider final : public juce::Component,
                          private juce::AudioProcessorParameter::Listener,
                          private juce::Slider::Listener
{
public:
    YoinHSlider(juce::AudioProcessorParameter* parameter, HardwareLookAndFeel& hardware,
                std::function<void(juce::AudioProcessorParameter&, juce::Component&)> popup)
        : param_(parameter)
    {
        slider_.setSliderStyle(juce::Slider::LinearHorizontal);
        slider_.setTextBoxStyle(juce::Slider::NoTextBox, 0, 0, 0);
        slider_.setRange(0.0, 1.0, 0.0001);
        slider_.setSliderSnapsToMousePosition(false);
        slider_.setDoubleClickReturnValue(true, param_->getDefaultValue());
        slider_.onPopup = [this, popup] { popup(*param_, slider_); };
        slider_.addListener(this);
        addAndMakeVisible(slider_);

        valueLabel_.setJustificationType(juce::Justification::centredRight);
        valueLabel_.setFont(hardware.makeRegularFont(12.0f));
        valueLabel_.setColour(juce::Label::textColourId, kInkSoft);
        valueLabel_.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel_);

        param_->addListener(this);
        syncFromParam();
    }

    ~YoinHSlider() override
    {
        param_->removeListener(this);
        slider_.removeListener(this);
    }

    void resized() override
    {
        const int w = getWidth();
        const int h = getHeight();
        slider_.setBounds(0, 0, std::max(0, w - 56), h);
        valueLabel_.setBounds(std::max(0, w - 54), h / 2 - 9, 54, 18);
    }

private:
    void syncFromParam()
    {
        syncing_ = true;
        slider_.setValue(param_->getValue(), juce::dontSendNotification);
        valueLabel_.setText(param_->getCurrentValueAsText(), juce::dontSendNotification);
        syncing_ = false;
    }

    // Listener may fire on the audio thread (host automation): only
    // flag dirty here; the editor's timer syncs UI on the message thread.
    void parameterValueChanged(int, float) override
    {
        dirty_.store(true, std::memory_order_relaxed);
    }
    void parameterGestureChanged(int, bool) override {}

public:
    void syncIfDirty()
    {
        if (dirty_.exchange(false, std::memory_order_relaxed))
            syncFromParam();
    }

private:

    void sliderValueChanged(juce::Slider*) override
    {
        if (! syncing_)
            param_->setValueNotifyingHost(static_cast<float>(slider_.getValue()));
    }
    void sliderDragStarted(juce::Slider*) override
    {
        if (! syncing_)
            param_->beginChangeGesture();
    }
    void sliderDragEnded(juce::Slider*) override
    {
        if (! syncing_)
            param_->endChangeGesture();
    }

    juce::AudioProcessorParameter* param_;
    bool syncing_ = false;
    std::atomic<bool> dirty_ { true };
    PopupSlider slider_;
    juce::Label valueLabel_;
};

// One card of the twelve-card strip: draws its exact slice of the
// supplied artwork and sets the Card choice parameter on click.
class YoinReverbEditor::CardButton final : public juce::Component,
                         private juce::AudioProcessorParameter::Listener
{
public:
    CardButton(juce::AudioParameterChoice* parameter, int index, const juce::Image& strip,
               std::function<void(juce::AudioProcessorParameter&, juce::Component&)> popup)
        : param_(parameter), index_(index), strip_(strip), popup_(std::move(popup))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        param_->addListener(this);
    }

    ~CardButton() override { param_->removeListener(this); }

    bool selected() const noexcept { return param_->getIndex() == index_; }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float sliceW = static_cast<float>(strip_.getWidth()) / 12.0f;
        const float scale = b.getWidth() / sliceW;
        const juce::Rectangle<float> whole(
            -static_cast<float>(index_) * b.getWidth(), 0.0f,
            static_cast<float>(strip_.getWidth()) * scale, b.getHeight());
        g.saveState();
        g.reduceClipRegion(getLocalBounds());
        g.drawImage(strip_, whole);
        g.restoreState();

        if (hovered_)
        {
            g.setColour(juce::Colours::white.withAlpha(0.14f));
            g.fillRect(b);
        }
        if (selected())
        {
            g.setColour(kAccent);
            g.drawRoundedRectangle(b.reduced(2.0f), 3.0f, 3.0f);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            popup_(*param_, *this);
            return;
        }
        if (e.mods.isLeftButtonDown())
        {
            param_->beginChangeGesture();
            param_->setValueNotifyingHost(
                static_cast<float>(index_) / 11.0f);
            param_->endChangeGesture();
        }
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        hovered_ = true;
        repaint();
    }
    void mouseExit(const juce::MouseEvent&) override
    {
        hovered_ = false;
        repaint();
    }

private:
    void parameterValueChanged(int, float) override
    {
        dirty_.store(true, std::memory_order_relaxed);
    }
    void parameterGestureChanged(int, bool) override {}

public:
    bool takeDirty()
    {
        if (dirty_.exchange(false, std::memory_order_relaxed))
        {
            repaint();
            return true;
        }
        return false;
    }

private:

    juce::AudioParameterChoice* param_;
    int index_;
    juce::Image strip_;
    std::function<void(juce::AudioProcessorParameter&, juce::Component&)> popup_;
    bool hovered_ = false;
    std::atomic<bool> dirty_ { true };
};

YoinReverbEditor::YoinReverbEditor(PluginProcessor& processor)
    : BasePluginEditor(processor, CustomPanel{}), proc_(processor)
{
    background_ = juce::ImageCache::getFromMemory(YoinAssets::background_png,
                                                  static_cast<int>(YoinAssets::background_pngSize));
    cardsStrip_ = juce::ImageCache::getFromMemory(YoinAssets::twelve_cards_png,
                                                  static_cast<int>(YoinAssets::twelve_cards_pngSize));

    const auto popup = [this](juce::AudioProcessorParameter& p, juce::Component& c)
    { showContextMenuForParameter(p, c); };

    const auto makeKnob = [this, &popup](juce::AudioParameterFloat* param, const juce::String& name,
                                         bool labelRight, HardwareLookAndFeel::Knob style,
                                         juce::Rectangle<float> design)
    {
        auto knob = std::make_unique<YoinKnob>(param, name, labelRight, style, hardware(), popup);
        addAndMakeVisible(*knob);
        place(knob.get(), design);
        knobs_.push_back(std::move(knob));
    };
    const auto makeHSlider = [this, &popup](juce::AudioParameterFloat* param, juce::Rectangle<float> design)
    {
        auto slider = std::make_unique<YoinHSlider>(param, hardware(), popup);
        addAndMakeVisible(*slider);
        place(slider.get(), design);
        hsliders_.push_back(std::move(slider));
    };

    using Knob = HardwareLookAndFeel::Knob;
    // I. The Registration Notch
    makeKnob(proc_.preDelayParam, "PRE-DELAY", true, Knob::PointerBlack, { 100, 168, 248, 92 });
    makeKnob(proc_.earlyLevelParam, "EARLY LEVEL", true, Knob::PointerBlack, { 100, 288, 248, 92 });
    makeHSlider(proc_.edgeParam, { 150, 416, 148, 48 });
    // II. Bokashi in Code
    makeKnob(proc_.washParam, "WASH", false, Knob::PointerBlack, { 390, 160, 84, 104 });
    makeKnob(proc_.decayParam, "DECAY", false, Knob::PointerBlack, { 390, 272, 84, 104 });
    makeKnob(proc_.sizeParam, "SIZE", false, Knob::PointerBlack, { 390, 384, 84, 104 });
    // III. Absorbency of Paper
    makeHSlider(proc_.dampHighParam, { 718, 176, 182, 44 });
    makeHSlider(proc_.dampMidParam, { 718, 218, 182, 44 });
    makeHSlider(proc_.dampLowParam, { 718, 260, 182, 44 });
    makeKnob(proc_.harmonicsParam, "HARMONICS", false, Knob::FlutedSilver, { 652, 306, 78, 102 });
    makeKnob(proc_.modDepthParam, "DEPTH", false, Knob::FlutedSilver, { 758, 312, 64, 92 });
    makeKnob(proc_.modRateParam, "RATE", false, Knob::FlutedSilver, { 830, 312, 64, 92 });
    makeKnob(proc_.dryParam, "DRY", false, Knob::PointerBlack, { 680, 412, 74, 80 });
    makeKnob(proc_.wetParam, "WET", false, Knob::PointerBlack, { 808, 412, 74, 80 });

    // IV. The Twelve Cards (exact slices of the supplied strip)
    for (int i = 0; i < 12; ++i)
    {
        auto card = std::make_unique<CardButton>(proc_.cardParam, i, cardsStrip_, popup);
        addAndMakeVisible(*card);
        place(card.get(), { 226.0f + static_cast<float>(i) * 57.0f, 519, 55, 81 });
        cardButtons_[static_cast<size_t>(i)] = std::move(card);
    }

    setOpaque(true);
    setSize(kDesignW, kDesignH);
}

YoinReverbEditor::~YoinReverbEditor() = default;

void YoinReverbEditor::place(juce::Component* component, juce::Rectangle<float> design)
{
    placed_.push_back({ component, design });
    component->setBounds(scaled(design.getX(), design.getY(), design.getWidth(), design.getHeight()));
}

juce::Rectangle<int> YoinReverbEditor::scaled(float x, float y, float w, float h) const
{
    const float sx = static_cast<float>(getWidth()) / static_cast<float>(kDesignW);
    const float sy = static_cast<float>(getHeight()) / static_cast<float>(kDesignH);
    return { juce::roundToInt(x * sx), juce::roundToInt(y * sy),
             juce::roundToInt(w * sx), juce::roundToInt(h * sy) };
}

juce::Rectangle<float> YoinReverbEditor::scaledF(float x, float y, float w, float h) const
{
    const float sx = static_cast<float>(getWidth()) / static_cast<float>(kDesignW);
    const float sy = static_cast<float>(getHeight()) / static_cast<float>(kDesignH);
    return { x * sx, y * sy, w * sx, h * sy };
}

void YoinReverbEditor::resized()
{
    BasePluginEditor::resized(); // lays out the shared preset bar (no sections in CustomPanel mode)
    for (const auto& item : placed_)
        if (item.component != nullptr)
            item.component->setBounds(scaled(item.design.getX(), item.design.getY(),
                                             item.design.getWidth(), item.design.getHeight()));
}

void YoinReverbEditor::drawPanelTitle(juce::Graphics& g, juce::Rectangle<float> panel,
                                      const juce::String& title, const juce::String& subtitle)
{
    const auto textArea = panel.reduced(8.0f, 0.0f).withHeight(44.0f).translated(0.0f, 10.0f);
    g.setColour(kInk);
    g.setFont(hardware().makeBoldFont(15.0f));
    g.drawText(title, textArea.withHeight(22.0f), juce::Justification::centred);
    g.setColour(kInkSoft);
    g.setFont(hardware().makeMediumFont(10.5f));
    g.drawText(subtitle, textArea.translated(0.0f, 22.0f).withHeight(16.0f),
               juce::Justification::centred);
}

void YoinReverbEditor::drawHexDiagram(juce::Graphics& g, juce::Rectangle<float> area)
{
    const int cols = 4;
    const int rows = 4;
    const float r = std::min(area.getWidth() / (1.732f * static_cast<float>(cols) + 0.5f),
                             area.getHeight() / (1.5f * static_cast<float>(rows) + 0.5f));
    const float dx = 1.732f * r;
    const float dy = 1.5f * r;
    const float x0 = area.getX() + (area.getWidth() - dx * static_cast<float>(cols - 1) - r) * 0.5f + r;
    const float y0 = area.getY() + r + 2.0f;

    g.setColour(kInk.withAlpha(0.75f));
    for (int row = 0; row < rows; ++row)
    {
        for (int col = 0; col < cols; ++col)
        {
            const float cx = x0 + static_cast<float>(col) * dx + ((row % 2) != 0 ? dx * 0.5f : 0.0f);
            const float cy = y0 + static_cast<float>(row) * dy;
            if (cx + r > area.getRight() - 2.0f)
                continue;
            juce::Path hex;
            for (int k = 0; k < 6; ++k)
            {
                const float a = juce::MathConstants<float>::pi / 2.0f
                              + static_cast<float>(k) * juce::MathConstants<float>::pi / 3.0f;
                const juce::Point<float> pt(cx + r * std::cos(a), cy + r * std::sin(a));
                if (k == 0)
                    hex.startNewSubPath(pt);
                else
                    hex.lineTo(pt);
            }
            hex.closeSubPath();
            g.strokePath(hex, juce::PathStrokeType(1.2f));
        }
    }

    g.setColour(kInk);
    g.setFont(hardware().makeBoldFont(13.0f));
    g.drawText("FDN \u00d716", area.withY(area.getBottom() - 20.0f).withHeight(18.0f),
               juce::Justification::centred);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    g.drawImage(background_, getLocalBounds().toFloat());

    // Title tab in the wooden top bar (the shared preset bar sits centre).
    {
        const auto tab = scaledF(18, 8, 103, 34);
        g.setColour(kInk);
        g.setFont(hardware().makeBoldFont(16.0f));
        g.drawText("Y O I N", tab, juce::Justification::centred);
    }

    drawPanelTitle(g, scaledF(91, 87, 265, 70), "I. THE REGISTRATION NOTCH",
                   "PRE-DELAY & EARLY REFLECTIONS");
    drawPanelTitle(g, scaledF(368, 87, 265, 70), "II. BOKASHI IN CODE",
                   "DIFFUSER & SIXTEEN-BLOCK FDN");
    drawPanelTitle(g, scaledF(644, 88, 264, 70), "III. ABSORBENCY OF PAPER",
                   "DAMPING & TEXTURE");

    const auto label = [this, &g](const juce::String& text, juce::Rectangle<float> rect,
                                  float size, bool bold, juce::Colour colour = kInk)
    {
        g.setColour(colour);
        g.setFont(bold ? hardware().makeBoldFont(size) : hardware().makeMediumFont(size));
        g.drawText(text, rect, juce::Justification::centred);
    };

    // Edge <-> Soft endpoints (pill at left, as in the layout mock).
    {
        const auto pill = scaledF(99, 428, 46, 24);
        g.setColour(kInk.withAlpha(0.85f));
        g.drawRoundedRectangle(pill, 6.0f, 1.4f);
        label("EDGE", pill, 11.0f, true);
        label("SOFT", scaledF(300, 428, 48, 24), 11.0f, true);
    }

    drawHexDiagram(g, scaledF(478, 178, 148, 228));

    // Damping band labels.
    label("DAMPING", scaledF(700, 146, 176, 20), 13.0f, true);
    label("HIGH", scaledF(650, 188, 62, 20), 12.0f, true);
    label("MID", scaledF(650, 230, 62, 20), 12.0f, true);
    label("LOW", scaledF(650, 272, 62, 20), 12.0f, true);

    label("MODULATION", scaledF(756, 300, 140, 18), 11.0f, true);
    label("MIX", scaledF(752, 436, 54, 20), 13.0f, true);

    // The Twelve Cards title block (left of the wide panel).
    {
        const auto block = scaledF(88, 516, 132, 84);
        g.setColour(kInk);
        g.setFont(hardware().makeBoldFont(12.5f));
        g.drawText("THE TWELVE CARDS", block.withHeight(18.0f), juce::Justification::centredLeft);
        g.setFont(hardware().makeBoldFont(11.0f));
        g.drawText("MACRO-TOPOLOGY", block.translated(0.0f, 22.0f).withHeight(16.0f),
                   juce::Justification::centredLeft);
        g.drawText("MORPHING", block.translated(0.0f, 42.0f).withHeight(16.0f),
                   juce::Justification::centredLeft);
    }

    // Thin bottom strip: the currently drawn card.
    {
        const auto strip = scaledF(7, 628, 986, 30);
        g.setColour(kInkSoft);
        g.setFont(hardware().makeMediumFont(12.5f));
        g.drawText(proc_.cardParam->getCurrentValueAsText(), strip, juce::Justification::centred);
    }
}

void YoinReverbEditor::refreshMeters()
{
    for (auto& knob : knobs_)
        knob->syncIfDirty();
    for (auto& slider : hsliders_)
        slider->syncIfDirty();
    for (auto& card : cardButtons_)
        if (card != nullptr)
            card->takeDirty();

    const int idx = proc_.cardParam->getIndex();
    if (idx != lastCard_)
    {
        lastCard_ = idx;
        repaint(scaled(7, 628, 986, 30));
    }
}

juce::AudioProcessorEditor* createYoinReverbEditor(PluginProcessor& processor)
{
    return new YoinReverbEditor(processor);
}
