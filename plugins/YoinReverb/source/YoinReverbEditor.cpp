#include "YoinReverbEditor.h"
#include "YoinReverbAssets.h"

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new YoinReverbEditor(*this);
}

namespace
{
const juce::Colour kInk { 0xff1e2a44 };
const juce::Colour kSelectEarly { 0xff2f5d8a };
const juce::Colour kSelectTail { 0xffb23a2e };

juce::NormalisableRange<double> toDoubleRange(const juce::NormalisableRange<float>& range)
{
    return juce::NormalisableRange<double>((double) range.start, (double) range.end,
                                           (double) range.interval, (double) range.skew,
                                           range.symmetricSkew);
}

juce::Image loadPng(const void* data, int size)
{
    return juce::ImageFileFormat::loadFrom(data, (size_t) size);
}
} // namespace

//==============================================================================
class YoinReverbEditor::CardStrip final : public juce::Component
{
public:
    CardStrip()
    {
        const std::array<std::pair<const void*, int>, PluginProcessor::kCardCount> data {{
            { YoinReverbAssets::card_00_matsu_png, YoinReverbAssets::card_00_matsu_pngSize },
            { YoinReverbAssets::card_01_ume_png, YoinReverbAssets::card_01_ume_pngSize },
            { YoinReverbAssets::card_02_sakura_png, YoinReverbAssets::card_02_sakura_pngSize },
            { YoinReverbAssets::card_03_fuji_png, YoinReverbAssets::card_03_fuji_pngSize },
            { YoinReverbAssets::card_04_ayame_png, YoinReverbAssets::card_04_ayame_pngSize },
            { YoinReverbAssets::card_05_botan_png, YoinReverbAssets::card_05_botan_pngSize },
            { YoinReverbAssets::card_06_hagi_png, YoinReverbAssets::card_06_hagi_pngSize },
            { YoinReverbAssets::card_07_susuki_png, YoinReverbAssets::card_07_susuki_pngSize },
            { YoinReverbAssets::card_08_kiku_png, YoinReverbAssets::card_08_kiku_pngSize },
            { YoinReverbAssets::card_09_momiji_png, YoinReverbAssets::card_09_momiji_pngSize },
            { YoinReverbAssets::card_10_yanagi_png, YoinReverbAssets::card_10_yanagi_pngSize },
            { YoinReverbAssets::card_11_kiri_png, YoinReverbAssets::card_11_kiri_pngSize },
        }};
        for (size_t index = 0; index < cards.size(); ++index)
            cards[index] = loadPng(data[index].first, data[index].second);
    }

    std::function<void(int index, bool early)> onSelect;

    void setSelection(int earlyIndex, int tailIndex)
    {
        early = earlyIndex;
        tail = tailIndex;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const int cardWidth = 52, gap = 6, cardHeight = 84;
        for (int index = 0; index < PluginProcessor::kCardCount; ++index)
        {
            const auto bounds = juce::Rectangle<int>(index * (cardWidth + gap), 4, cardWidth, cardHeight).toFloat();
            g.drawImage(cards[(size_t) index], bounds, juce::RectanglePlacement::stretchToFit);
            if (index == early)
            {
                g.setColour(kSelectEarly);
                g.drawRect(bounds, 3.0f);
            }
            if (index == tail)
            {
                g.setColour(kSelectTail);
                g.drawRect(bounds.reduced(2.0f), 2.0f);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const int cardWidth = 52, gap = 6;
        const int index = juce::jlimit(0, PluginProcessor::kCardCount - 1, event.x / (cardWidth + gap));
        if (onSelect)
            onSelect(index, event.mods.isPopupMenu());
    }

private:
    std::array<juce::Image, PluginProcessor::kCardCount> cards;
    int early = 0, tail = 0;
};

//==============================================================================
YoinReverbEditor::YoinReverbEditor(PluginProcessor& p)
    : AudioProcessorEditor(&p), processor(p)
{
    setSize(1000, 667);
    setLookAndFeel(&lookAndFeel);
    background = loadPng(YoinReverbAssets::background_png, YoinReverbAssets::background_pngSize);

    using P = PluginProcessor;

    // Panel I: Registration Notch
    addKnob(P::Predelay, { 150, 205 }, 32, { 192, 188, 150, 36 });
    addKnob(P::EarlyLevel, { 150, 330 }, 32, { 192, 313, 150, 36 });
    addSlider(P::Edge, { 140, 425, 180, 22 }, { 108, 448, 220, 16 });

    // Panel II: Bokashi in Code
    addKnob(P::Wash, { 410, 195 }, 30, { 450, 180, 150, 36 });
    addKnob(P::Decay, { 410, 290 }, 30, { 450, 275, 150, 36 });
    addKnob(P::Size, { 410, 385 }, 30, { 450, 370, 150, 36 });

    // Panel III: Absorbency of Paper
    addSlider(P::DampHigh, { 690, 170, 150, 22 }, { 845, 166, 110, 26 });
    addSlider(P::DampMid, { 690, 210, 150, 22 }, { 845, 206, 110, 26 });
    addSlider(P::DampLow, { 690, 250, 150, 22 }, { 845, 246, 110, 26 });
    addKnob(P::Harmonics, { 690, 345 }, 28, { 648, 380, 90, 30 });
    addKnob(P::ModDepth, { 758, 345 }, 20, { 728, 372, 60, 30 });
    addKnob(P::ModRate, { 850, 345 }, 20, { 820, 372, 60, 30 });
    addKnob(P::Dry, { 728, 440 }, 24, { 698, 468, 60, 30 });
    addKnob(P::Wet, { 832, 440 }, 24, { 802, 468, 60, 30 });

    // Bottom bar: the twelve cards select the early and tail macro-topologies.
    cardStrip = std::make_unique<CardStrip>();
    cardStrip->setBounds(225, 512, 690, 92);
    addAndMakeVisible(*cardStrip);

    auto& earlyParam = processor.getParam(P::EarlyCard);
    auto& tailParam = processor.getParam(P::TailCard);
    earlyCardAttachment = std::make_unique<juce::ParameterAttachment>(earlyParam, [this](float value) {
        cardStrip->setSelection(juce::roundToInt(value * (PluginProcessor::kCardCount - 1)),
                                juce::roundToInt(processor.getParam(P::TailCard).getValue() * (PluginProcessor::kCardCount - 1)));
    });
    tailCardAttachment = std::make_unique<juce::ParameterAttachment>(tailParam, [this](float value) {
        cardStrip->setSelection(juce::roundToInt(processor.getParam(P::EarlyCard).getValue() * (PluginProcessor::kCardCount - 1)),
                                juce::roundToInt(value * (PluginProcessor::kCardCount - 1)));
    });
    earlyCardAttachment->sendInitialUpdate();
    tailCardAttachment->sendInitialUpdate();

    cardStrip->onSelect = [this](int index, bool early) {
        auto* attachment = early ? earlyCardAttachment.get() : tailCardAttachment.get();
        auto& param = early ? processor.getParam(P::EarlyCard) : processor.getParam(P::TailCard);
        attachment->beginGesture();
        attachment->setValueAsPartOfGesture(param.convertTo0to1((float) index));
        attachment->endGesture();
    };
}

YoinReverbEditor::~YoinReverbEditor()
{
    setLookAndFeel(nullptr);
}

void YoinReverbEditor::addKnob(PluginProcessor::ParamIndex index, juce::Point<int> centre, int radius, juce::Rectangle<int> labelBounds)
{
    Control control;
    control.slider = std::make_unique<juce::Slider>(juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox);
    control.slider->setNormalisableRange(toDoubleRange(processor.getParam(index).getNormalisableRange()));
    HardwareLookAndFeel::setKnobStyle(*control.slider, HardwareLookAndFeel::Knob::PointerBlack);
    control.slider->setBounds(centre.x - radius, centre.y - radius, 2 * radius, 2 * radius);
    addAndMakeVisible(*control.slider);

    control.label = std::make_unique<juce::Label>();
    control.label->setFont(lookAndFeel.makeMediumFont(13.0f));
    control.label->setColour(juce::Label::textColourId, kInk);
    control.label->setBounds(labelBounds);
    control.label->setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(*control.label);

    control.attachment = std::make_unique<juce::SliderParameterAttachment>(processor.getParam(index), *control.slider, nullptr);
    refreshLabel(control, index);

    auto* labelPtr = control.label.get();
    control.slider->onValueChange = [this, labelPtr, index, sliderPtr = control.slider.get()] {
        juce::ignoreUnused(sliderPtr);
        auto& param = processor.getParam(index);
        labelPtr->setText(param.getName(32) + "\n" + param.getText(param.convertTo0to1((float) sliderPtr->getValue()), 16),
                          juce::dontSendNotification);
    };
    controls.push_back(std::move(control));
}

void YoinReverbEditor::addSlider(PluginProcessor::ParamIndex index, juce::Rectangle<int> sliderBounds, juce::Rectangle<int> labelBounds)
{
    Control control;
    control.slider = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
    control.slider->setNormalisableRange(toDoubleRange(processor.getParam(index).getNormalisableRange()));
    control.slider->setBounds(sliderBounds);
    addAndMakeVisible(*control.slider);

    control.label = std::make_unique<juce::Label>();
    control.label->setFont(lookAndFeel.makeMediumFont(13.0f));
    control.label->setColour(juce::Label::textColourId, kInk);
    control.label->setBounds(labelBounds);
    control.label->setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(*control.label);

    control.attachment = std::make_unique<juce::SliderParameterAttachment>(processor.getParam(index), *control.slider, nullptr);
    refreshLabel(control, index);

    auto* labelPtr = control.label.get();
    control.slider->onValueChange = [this, labelPtr, index, sliderPtr = control.slider.get()] {
        auto& param = processor.getParam(index);
        labelPtr->setText(param.getName(32) + "  " + param.getText(param.convertTo0to1((float) sliderPtr->getValue()), 16),
                          juce::dontSendNotification);
    };
    controls.push_back(std::move(control));
}

void YoinReverbEditor::refreshLabel(Control& control, PluginProcessor::ParamIndex index)
{
    auto& param = processor.getParam(index);
    control.label->setText(param.getName(32) + "\n" + param.getCurrentValueAsText(), juce::dontSendNotification);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    g.drawImage(background, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);

    g.setColour(kInk);
    g.setFont(lookAndFeel.makeBoldFont(22.0f));
    g.drawText("YOIN", 22, 10, 100, 30, juce::Justification::centredLeft);

    // Section headings sit on the paper panels.
    g.setFont(lookAndFeel.makeBoldFont(17.0f));
    g.drawText("I. The Registration Notch", 108, 100, 240, 22, juce::Justification::centredLeft);
    g.setFont(lookAndFeel.makeMediumFont(12.0f));
    g.drawText("Pre-Delay & Early Reflections", 108, 122, 240, 16, juce::Justification::centredLeft);

    g.setFont(lookAndFeel.makeBoldFont(17.0f));
    g.drawText("II. Bokashi in Code", 385, 100, 240, 22, juce::Justification::centredLeft);
    g.setFont(lookAndFeel.makeMediumFont(12.0f));
    g.drawText("Diffuser & Sixteen-Block FDN", 385, 122, 240, 16, juce::Justification::centredLeft);

    g.setFont(lookAndFeel.makeBoldFont(17.0f));
    g.drawText("III. Absorbency of Paper", 660, 100, 240, 22, juce::Justification::centredLeft);
    g.setFont(lookAndFeel.makeMediumFont(12.0f));
    g.drawText("Damping & Texture", 660, 122, 240, 16, juce::Justification::centredLeft);

    g.setFont(lookAndFeel.makeMediumFont(12.0f));
    g.drawText("DAMPING", 690, 150, 150, 16, juce::Justification::centredLeft);
    g.drawText("MODULATION", 712, 300, 130, 16, juce::Justification::centred);
    g.drawText("MIX", 762, 428, 40, 16, juce::Justification::centred);

    // Static FDN×16 diagram: sixteen hex cells in a 4×4 field.
    const juce::Point<float> fieldOrigin { 490.0f, 262.0f };
    const float hexRadius = 13.0f;
    g.setColour(kInk.withAlpha(0.7f));
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
        {
            const float x = fieldOrigin.x + (float) column * hexRadius * 1.75f + ((row & 1) ? hexRadius * 0.87f : 0.0f);
            const float y = fieldOrigin.y + (float) row * hexRadius * 1.5f;
            juce::Path hex;
            hex.addPolygon({ x, y }, 6, hexRadius * 0.9f, juce::MathConstants<float>::pi / 6.0f);
            g.strokePath(hex, juce::PathStrokeType(1.0f));
            g.fillEllipse(x - 1.5f, y - 1.5f, 3.0f, 3.0f);
        }
    g.setFont(lookAndFeel.makeBoldFont(12.0f));
    g.drawText("FDN ×16", 490, 414, 110, 16, juce::Justification::centred);

    // Bottom bar label beside the card strip.
    g.setFont(lookAndFeel.makeBoldFont(15.0f));
    g.drawText("The Twelve Cards", 100, 520, 120, 20, juce::Justification::centredLeft);
    g.setFont(lookAndFeel.makeMediumFont(12.0f));
    g.drawText("Macro-Topology", 100, 542, 120, 16, juce::Justification::centredLeft);
    g.drawText("Morphing", 100, 560, 120, 16, juce::Justification::centredLeft);
    g.setColour(kSelectEarly);
    g.drawText("Right-click: Early", 100, 584, 120, 14, juce::Justification::centredLeft);
    g.setColour(kSelectTail);
    g.drawText("Left-click: Tail", 100, 598, 120, 14, juce::Justification::centredLeft);
}
