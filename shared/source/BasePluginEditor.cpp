#include "BasePluginEditor.h"
#include "ButtonParameter.h"
#include "FaderParameter.h"
#include "HorizontalFaderParameter.h"
#include <algorithm>
#include <functional>

namespace
{
constexpr int kHeaderHeight = 42;
constexpr int kSectionHeaderHeight = 26;
constexpr int kSidePadding = 12;
constexpr int kTopPadding = 10;
constexpr int kBottomPadding = 12;
constexpr int kColumnWidth = 124;
constexpr int kControlHeight = 96;
constexpr int kMiniControlWidth = 54;
constexpr int kMiniControlHeight = 68;
constexpr int kFaderWidth = 44;
constexpr int kFaderRowHeight = 88;
constexpr int kMaxFlatColumns = 4;
constexpr int kKeyboardHeight = 116;

const juce::Colour kLabelColour        { 0xFFD9D4C8 };
const juce::Colour kWarningLabelColour { 0xFFE84A4A };
const juce::Colour kSectionColour      { 0xFFB8B3A6 };
const juce::Colour kValueColour        { 0xFFA29D90 };
const juce::Colour kValueHoverColour   { 0xFFE3A145 };

class RotarySlider final : public juce::Slider
{
public:
    RotarySlider(juce::Slider::SliderStyle style,
                 std::function<void(const juce::MouseEvent&)> rightClickCallback)
        : juce::Slider(style, juce::Slider::NoTextBox),
          onRightClick(std::move(rightClickCallback))
    {
        setMouseDragSensitivity(130);
        setScrollWheelEnabled(true);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (onRightClick)
                onRightClick(e);
            return;
        }

        juce::Slider::mouseDown(e);
    }

private:
    std::function<void(const juce::MouseEvent&)> onRightClick;
};

juce::String stripSectionPrefix(const juce::String& paramName, const juce::String& sectionTitle)
{
    if (sectionTitle.isNotEmpty() && paramName.startsWithIgnoreCase(sectionTitle))
    {
        const auto stripped = paramName.substring(sectionTitle.length()).trimStart();
        if (stripped.isNotEmpty())
            return stripped;
    }
    return paramName;
}
} // namespace

class BasePluginEditor::RotaryControl final : public juce::Component,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    enum class Style { rotary, fader, hFader, button };

    static Style styleOf(juce::AudioProcessorParameter& p)
    {
        if (dynamic_cast<HorizontalFaderParameter*>(&p) != nullptr)
            return Style::hFader;
        if (dynamic_cast<FaderParameter*>(&p) != nullptr)
            return Style::fader;
        if (dynamic_cast<ButtonParameter*>(&p) != nullptr)
            return Style::button;
        return Style::rotary;
    }

    RotaryControl(BasePluginEditor& ownerEditor,
                  juce::AudioProcessorParameter& parameter,
                  const juce::String& displayLabel,
                  bool compactMode,
                  Style controlStyle)
        : editor(ownerEditor),
          param(parameter),
          style(controlStyle),
          slider(controlStyle == Style::hFader ? juce::Slider::LinearHorizontal
                   : controlStyle == Style::fader ? juce::Slider::LinearVertical
                                                  : juce::Slider::RotaryVerticalDrag,
                 [this](const juce::MouseEvent&) { editor.showContextMenuForParameter(param, slider); }),
          isCompact(compactMode)
    {
        nameLabel.setText(displayLabel.toUpperCase(), juce::dontSendNotification);
        nameLabel.setJustificationType(juce::Justification::centred);
        nameLabel.setFont(editor.lookAndFeel.makeMediumFont(isCompact ? 9.0f : 10.5f));
        const auto* paramWithId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(&param);
        const bool isWarningParam = (paramWithId != nullptr && paramWithId->paramID == "bus_drive");
        nameLabel.setColour(juce::Label::textColourId, isWarningParam ? kWarningLabelColour : kLabelColour);
        nameLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(nameLabel);

        const int numSteps = param.getNumSteps();
        if (numSteps > 1 && numSteps != juce::AudioProcessor::getDefaultNumParameterSteps())
            slider.setRange(0.0, 1.0, 1.0 / static_cast<double>(numSteps - 1));
        else
            slider.setRange(0.0, 1.0, 0.0);

        slider.setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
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
            const float newVal = static_cast<float>(slider.getValue());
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
        if (style != Style::button)
            addAndMakeVisible(slider);

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setFont(editor.lookAndFeel.makeRegularFont(isCompact ? 8.5f : 10.0f));
        valueLabel.setColour(juce::Label::textColourId, kValueColour);
        valueLabel.setInterceptsMouseClicks(false, false);
        if (style != Style::button)
            addAndMakeVisible(valueLabel);

        param.addListener(this);
        syncFromParam();
    }

    ~RotaryControl() override
    {
        slider.removeMouseListener(this);
        param.removeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        if (style != Style::button)
            return;

        auto face = getLocalBounds();
        face.removeFromTop(isCompact ? 13 : 16);
        face = face.reduced(4, 3);
        if (face.isEmpty())
            return;

        const bool on = param.getValue() >= 0.5f;

        g.setColour(on ? juce::Colour(0xFF4A453D) : juce::Colour(0xFF33302B));
        g.fillRoundedRectangle(face.toFloat(), 3.0f);
        g.setColour(kLabelColour.withAlpha(0.45f));
        g.drawRoundedRectangle(face.toFloat(), 3.0f, 1.0f);

        const int lampD = juce::jlimit(8, 14,
            juce::jmin(face.getWidth() - 8, face.getHeight() / 3));
        const auto lamp = juce::Rectangle<int>(face.getX() + (face.getWidth() - lampD) / 2,
                                               face.getY() + 4, lampD, lampD);
        if (on)
        {
            g.setColour(kValueHoverColour.withAlpha(0.25f));
            g.fillEllipse(lamp.expanded(3).toFloat());
        }
        g.setColour(on ? kValueHoverColour : juce::Colour(0xFF22201D));
        g.fillEllipse(lamp.toFloat());
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (style != Style::button)
        {
            juce::Component::mouseDown(e);
            return;
        }

        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }

        param.beginChangeGesture();
        param.setValueNotifyingHost(param.getValue() >= 0.5f ? 0.0f : 1.0f);
        param.endChangeGesture();
        repaint();
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const int labelH = isCompact ? 13 : 16;
        nameLabel.setBounds(area.removeFromTop(labelH));

        if (style == Style::button)
            return;

        valueLabel.setBounds(area.removeFromBottom(labelH));

        if (style == Style::hFader)
        {
            const int faderHeight = juce::jmin(area.getHeight(), 40);
            slider.setBounds(area.withSizeKeepingCentre(area.getWidth(), faderHeight));
        }
        else if (style == Style::fader)
        {
            const int faderWidth = juce::jmin(area.getWidth(), 40);
            slider.setBounds(area.withSizeKeepingCentre(faderWidth, area.getHeight()));
        }
        else
        {
            const int knobSide = juce::jmin(area.getWidth(), area.getHeight());
            slider.setBounds(area.withSizeKeepingCentre(knobSide, knobSide));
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
        slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        refreshValueText();
        if (style == Style::button)
            repaint();
    }

    void refreshValueText()
    {
        valueLabel.setText(param.getCurrentValueAsText(), juce::dontSendNotification);
    }

    void updateValueColour()
    {
        valueLabel.setColour(juce::Label::textColourId, (isHovered || isDragging) ? kValueHoverColour : kValueColour);
    }

    BasePluginEditor& editor;
    juce::AudioProcessorParameter& param;
    Style style = Style::rotary;
    RotarySlider slider;
    juce::Label nameLabel;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isCompact = false;
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RotaryControl)
};

BasePluginEditor::BasePluginEditor(juce::AudioProcessor& processorRef, bool withKeyboard)
    : AudioProcessorEditor(processorRef),
      showKeyboard(withKeyboard)
{
    setLookAndFeel(&lookAndFeel);
    buildControls();

    const bool hasSectionHeaders = sections.size() > 1 || (!sections.empty() && sections[0].title.isNotEmpty());

    int totalColsWidth = 0;
    for (const auto& s : sections)
        totalColsWidth += s.width;

    const int width = sections.empty()
        ? 380
        : (kSidePadding * 2 + totalColsWidth);

    const int height = (sections.empty()
        ? 110
        : (kHeaderHeight + kTopPadding + (hasSectionHeaders ? kSectionHeaderHeight : 0)
           + maxSectionHeight + kBottomPadding))
        + (showKeyboard ? kKeyboardHeight : 0);

    setOpaque(true);
    setSize(width, height);
    startTimerHz(30);
}

BasePluginEditor::~BasePluginEditor()
{
    juce::PopupMenu::dismissAllActiveMenus();
    stopTimer();
    sections.clear();
    setLookAndFeel(nullptr);
}

void BasePluginEditor::buildControls()
{
    const auto subgroups = processor.getParameterTree().getSubgroups(false);

    if (!subgroups.isEmpty())
    {
        for (auto* group : subgroups)
        {
            ColumnSection section;
            section.title = group->getName();
            section.width = kColumnWidth;
            int sectionHeight = 0;

            for (auto* node : *group)
            {
                if (auto* param = node->getParameter())
                {
                    if (param->isAutomatable())
                    {
                        ControlRow row;
                        row.isCompactRow = false;
                        row.rowHeight = kControlHeight;
                        const auto label = stripSectionPrefix(param->getName(128), section.title);
                        auto ctrl = std::make_unique<RotaryControl>(
                            *this, *param, label, false, RotaryControl::styleOf(*param));
                        addAndMakeVisible(*ctrl);
                        row.controls.push_back(std::move(ctrl));
                        sectionHeight += row.rowHeight;
                        section.rows.push_back(std::move(row));
                    }
                }
                else if (auto* subGroup = node->getGroup())
                {
                    ControlRow row;
                    row.isCompactRow = true;
                    row.rowHeight = kMiniControlHeight;
                    bool anyFader = false;
                    for (auto* subParam : subGroup->getParameters(true))
                    {
                        if (subParam->isAutomatable())
                        {
                            const auto label = stripSectionPrefix(subParam->getName(128), section.title);
                            const auto st = RotaryControl::styleOf(*subParam);
                            anyFader = anyFader || st == RotaryControl::Style::fader
                                               || st == RotaryControl::Style::hFader;
                            auto ctrl = std::make_unique<RotaryControl>(*this, *subParam, label, true, st);
                            addAndMakeVisible(*ctrl);
                            row.controls.push_back(std::move(ctrl));
                        }
                    }

                    if (!row.controls.empty())
                    {
                        const int slotWidth = anyFader ? kFaderWidth : kMiniControlWidth;
                        if (anyFader)
                            row.rowHeight = kFaderRowHeight;
                        const int neededWidth = static_cast<int>(row.controls.size()) * slotWidth + 12;
                        section.width = std::max(section.width, neededWidth);
                        sectionHeight += row.rowHeight;
                        section.rows.push_back(std::move(row));
                    }
                }
            }

            if (!section.rows.empty())
            {
                maxSectionHeight = std::max(maxSectionHeight, sectionHeight);
                sections.push_back(std::move(section));
            }
        }
    }

    if (sections.empty())
    {
        std::vector<juce::AudioProcessorParameter*> flatParams;
        for (auto* param : processor.getParameters())
        {
            if (param->isAutomatable())
                flatParams.push_back(param);
        }

        if (!flatParams.empty())
        {
            const int numCols = std::min(kMaxFlatColumns, static_cast<int>(flatParams.size()));
            sections.resize(static_cast<size_t>(numCols));

            for (size_t i = 0; i < flatParams.size(); ++i)
            {
                auto* param = flatParams[i];
                const size_t colIdx = i % static_cast<size_t>(numCols);
                ControlRow row;
                row.isCompactRow = false;
                row.rowHeight = kControlHeight;
                auto ctrl = std::make_unique<RotaryControl>(
                    *this, *param, param->getName(128), false, RotaryControl::styleOf(*param));
                addAndMakeVisible(*ctrl);
                row.controls.push_back(std::move(ctrl));
                sections[colIdx].rows.push_back(std::move(row));
            }

            for (const auto& s : sections)
                maxSectionHeight = std::max(maxSectionHeight, static_cast<int>(s.rows.size()) * kControlHeight);
        }
    }
}

void BasePluginEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    lookAndFeel.drawHardwarePanel(g, bounds);
    lookAndFeel.drawHeaderBar(g, bounds.withHeight(kHeaderHeight), processor.getName());

    if (showKeyboard)
        drawKeyboard(g, getLocalBounds().removeFromBottom(kKeyboardHeight));

    if (sections.empty())
        return;

    const bool hasSectionHeaders = sections.size() > 1 || sections[0].title.isNotEmpty();
    const int contentTop = kHeaderHeight + kTopPadding;
    const int dividerTop = kHeaderHeight + 10;
    const int dividerBottom = getHeight() - (showKeyboard ? kKeyboardHeight : 0) - 12;

    int colX = kSidePadding;
    for (size_t col = 0; col < sections.size(); ++col)
    {
        const int colW = sections[col].width;

        if (col > 0)
            lookAndFeel.drawSectionDivider(g, colX, dividerTop, dividerBottom);

        if (hasSectionHeaders && sections[col].title.isNotEmpty())
        {
            g.setColour(kSectionColour);
            g.setFont(lookAndFeel.makeBoldFont(11.5f));
            g.drawText(sections[col].title.toUpperCase(),
                       colX + 4, contentTop, colW - 8, kSectionHeaderHeight - 4,
                       juce::Justification::centred, true);
        }

        colX += colW;
    }
}

void BasePluginEditor::resized()
{
    if (sections.empty())
        return;

    const bool hasSectionHeaders = sections.size() > 1 || sections[0].title.isNotEmpty();
    const int startY = kHeaderHeight + kTopPadding + (hasSectionHeaders ? kSectionHeaderHeight : 0);

    int colX = kSidePadding;
    for (size_t col = 0; col < sections.size(); ++col)
    {
        const int colW = sections[col].width;
        int curY = startY;

        for (const auto& row : sections[col].rows)
        {
            if (!row.isCompactRow && row.controls.size() == 1)
            {
                row.controls[0]->setBounds(colX + 8, curY, colW - 16, row.rowHeight - 4);
            }
            else if (!row.controls.empty())
            {
                const int count = static_cast<int>(row.controls.size());
                const int itemW = (colW - 8) / count;
                const int startRowX = colX + (colW - itemW * count) / 2;
                for (int k = 0; k < count; ++k)
                {
                    row.controls[static_cast<size_t>(k)]->setBounds(
                        startRowX + k * itemW, curY, itemW, row.rowHeight - 2);
                }
            }

            curY += row.rowHeight;
        }

        colX += colW;
    }
}

void BasePluginEditor::timerCallback()
{
    for (auto& section : sections)
        for (auto& row : section.rows)
            for (auto& ctrl : row.controls)
                ctrl->syncIfDirty();
}

void BasePluginEditor::showContextMenuForParameter(juce::AudioProcessorParameter& param, juce::Component& target)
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
                hostPopup.setLookAndFeel(&lookAndFeel);
                hostPopup.showMenuAsync(
                    juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition());
                return;
            }
        }
    }

    juce::PopupMenu fallbackMenu;
    fallbackMenu.setLookAndFeel(&lookAndFeel);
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

void BasePluginEditor::drawKeyboard(juce::Graphics& g, juce::Rectangle<int> area)
{
    // Recessed key bed with the same seam language as the header bar
    g.setColour(juce::Colour(0xFF21201D));
    g.fillRect(area);

    g.setColour(juce::Colour(0xFF151412));
    g.drawHorizontalLine(area.getY(),
                         static_cast<float>(area.getX()), static_cast<float>(area.getRight()));
    g.setColour(juce::Colour(0xFF494741).withAlpha(0.42f));
    g.drawHorizontalLine(area.getY() + 1,
                         static_cast<float>(area.getX()), static_cast<float>(area.getRight()));

    // 49 keys, C to C (4 1/12 octaves, manual section 3): 29 white + 20 black
    constexpr int numWhite = 29;
    const auto bed = area.reduced(8, 0);
    const float whiteW = static_cast<float>(bed.getWidth()) / static_cast<float>(numWhite);
    const int whiteTop = area.getY() + 9;
    const int whiteBottom = area.getBottom() - 4;
    const int whiteH = whiteBottom - whiteTop;
    if (whiteH <= 4 || whiteW <= 2.0f)
        return;

    for (int i = 0; i < numWhite; ++i)
    {
        const float x0 = static_cast<float>(bed.getX()) + static_cast<float>(i) * whiteW;
        const auto key = juce::Rectangle<float>(x0, static_cast<float>(whiteTop),
                                                whiteW - 1.0f, static_cast<float>(whiteH));
        g.setColour(juce::Colour(0xFFDAD5C9));
        g.fillRoundedRectangle(key, 2.5f);
        g.setColour(juce::Colour(0xFF9F9A8E).withAlpha(0.45f));
        g.drawHorizontalLine(key.getBottom() - 1.0f, key.getX() + 1.0f, key.getRight() - 1.0f);
    }

    // Black keys sit after C, D, F, G, A of each of the four octaves
    constexpr int pattern[5] = { 0, 1, 3, 4, 5 };
    const float blackW = whiteW * 0.62f;
    const float blackH = static_cast<float>(whiteH) * 0.62f;

    for (int oct = 0; oct < 4; ++oct)
    {
        for (const int off : pattern)
        {
            const int whiteIdx = oct * 7 + off;
            const float boundary = static_cast<float>(bed.getX())
                                 + static_cast<float>(whiteIdx + 1) * whiteW;
            const auto key = juce::Rectangle<float>(boundary - blackW * 0.5f,
                                                    static_cast<float>(whiteTop),
                                                    blackW, blackH);
            g.setColour(juce::Colours::black.withAlpha(0.30f));
            g.fillRoundedRectangle(key.translated(0.0f, 2.0f), 2.0f);
            g.setColour(juce::Colour(0xFF171613));
            g.fillRoundedRectangle(key, 2.0f);
            g.setColour(juce::Colour(0xFF4A4842).withAlpha(0.65f));
            g.drawHorizontalLine(key.getY() + 1.0f, key.getX() + 1.0f, key.getRight() - 1.0f);
        }
    }
}
