#include "BasePluginEditor.h"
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
constexpr int kFaderHeight = 152;
constexpr int kMiniControlWidth = 54;
constexpr int kMiniControlHeight = 68;
constexpr int kMaxFlatColumns = 4;

const juce::Colour kLabelColour        { 0xFFD9D4C8 };
const juce::Colour kWarningLabelColour { 0xFFE84A4A };
const juce::Colour kSectionColour      { 0xFFB8B3A6 };
const juce::Colour kValueColour        { 0xFFA29D90 };
const juce::Colour kValueHoverColour   { 0xFFE3A145 };

class ParameterSlider final : public juce::Slider
{
public:
    explicit ParameterSlider(std::function<void(const juce::MouseEvent&)> rightClickCallback)
        : juce::Slider(juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox),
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

class BasePluginEditor::ParameterControl final : public juce::Component,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    ParameterControl(BasePluginEditor& ownerEditor,
                  juce::AudioProcessorParameter& parameter,
                  const juce::String& displayLabel,
                  bool compactMode, bool verticalFader)
        : editor(ownerEditor),
          param(parameter),
          slider([this](const juce::MouseEvent&) { editor.showContextMenuForParameter(param, slider); }),
          isCompact(compactMode)
    {
        if (verticalFader)
        {
            slider.setSliderStyle(juce::Slider::LinearVertical);
            slider.setSliderSnapsToMousePosition(false); // Drag relatively, like the knob.
        }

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
        addAndMakeVisible(slider);

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setFont(editor.lookAndFeel.makeRegularFont(isCompact ? 8.5f : 10.0f));
        valueLabel.setColour(juce::Label::textColourId, kValueColour);
        valueLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel);

        param.addListener(this);
        syncFromParam();
    }

    ~ParameterControl() override
    {
        slider.removeMouseListener(this);
        param.removeListener(this);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const int labelH = isCompact ? 13 : 16;
        nameLabel.setBounds(area.removeFromTop(labelH));
        valueLabel.setBounds(area.removeFromBottom(labelH));
        if (slider.isVertical())
        {
            slider.setBounds(area.withSizeKeepingCentre(46, area.getHeight()));
            const float travel = slider.getPositionOfValue(0.0) - slider.getPositionOfValue(1.0);
            slider.setMouseDragSensitivity(juce::jmax(1, juce::roundToInt(travel)));
            return;
        }
        const int knobSide = juce::jmin(area.getWidth(), area.getHeight());
        slider.setBounds(area.withSizeKeepingCentre(knobSide, knobSide));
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
    ParameterSlider slider;
    juce::Label nameLabel;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isCompact = false;
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterControl)
};

BasePluginEditor::BasePluginEditor(juce::AudioProcessor& processorRef, const juce::StringArray& verticalFaderIDs)
    : AudioProcessorEditor(processorRef)
{
    setLookAndFeel(&lookAndFeel);
    buildControls(verticalFaderIDs);

    const bool hasSectionHeaders = sections.size() > 1 || (!sections.empty() && sections[0].title.isNotEmpty());

    int totalColsWidth = 0;
    for (const auto& s : sections)
        totalColsWidth += s.width;

    const int width = sections.empty()
        ? 380
        : (kSidePadding * 2 + totalColsWidth);

    const int height = sections.empty()
        ? 110
        : (kHeaderHeight + kTopPadding + (hasSectionHeaders ? kSectionHeaderHeight : 0)
           + maxSectionHeight + kBottomPadding);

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

void BasePluginEditor::buildControls(const juce::StringArray& verticalFaderIDs)
{
    const auto addControl = [&](ControlRow& row, juce::AudioProcessorParameter& param, const juce::String& label)
    {
        const auto* withID = dynamic_cast<const juce::AudioProcessorParameterWithID*>(&param);
        const bool fader = withID != nullptr && verticalFaderIDs.contains(withID->paramID);
        if (fader)
            row.rowHeight = kFaderHeight;

        auto ctrl = std::make_unique<ParameterControl>(*this, param, label, row.isCompactRow, fader);
        addAndMakeVisible(*ctrl);
        row.controls.push_back(std::move(ctrl));
    };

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
                        addControl(row, *param, label);
                        sectionHeight += row.rowHeight;
                        section.rows.push_back(std::move(row));
                    }
                }
                else if (auto* subGroup = node->getGroup())
                {
                    ControlRow row;
                    row.isCompactRow = true;
                    row.rowHeight = kMiniControlHeight;
                    for (auto* subParam : subGroup->getParameters(true))
                    {
                        if (subParam->isAutomatable())
                        {
                            const auto label = stripSectionPrefix(subParam->getName(128), section.title);
                            addControl(row, *subParam, label);
                        }
                    }

                    if (!row.controls.empty())
                    {
                        const int neededWidth = static_cast<int>(row.controls.size()) * kMiniControlWidth + 12;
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
                addControl(row, *param, param->getName(128));
                sections[colIdx].rows.push_back(std::move(row));
            }

            for (const auto& s : sections)
            {
                int height = 0;
                for (const auto& row : s.rows)
                    height += row.rowHeight;
                maxSectionHeight = std::max(maxSectionHeight, height);
            }
        }
    }
}

void BasePluginEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    lookAndFeel.drawHardwarePanel(g, bounds);
    lookAndFeel.drawHeaderBar(g, bounds.withHeight(kHeaderHeight), processor.getName());

    if (sections.empty())
        return;

    const bool hasSectionHeaders = sections.size() > 1 || sections[0].title.isNotEmpty();
    const int contentTop = kHeaderHeight + kTopPadding;
    const int dividerTop = kHeaderHeight + 10;
    const int dividerBottom = getHeight() - 12;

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
