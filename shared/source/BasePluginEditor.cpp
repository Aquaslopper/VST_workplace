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

class ParameterSwitch final : public juce::ToggleButton
{
public:
    ParameterSwitch(const HardwareLookAndFeel& theme, const BasePluginEditor::SwitchSpec& spec)
        : hardware(theme), type(spec.type), finish(spec.finish) {}

    std::function<void()> onPopup;

    void mouseDown(const juce::MouseEvent& e) override
    {
        popup = e.mods.isPopupMenu();
        if (popup)
        {
            if (onPopup) onPopup();
            return;
        }
        juce::ToggleButton::mouseDown(e);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!popup) juce::ToggleButton::mouseUp(e);
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto area = getLocalBounds().toFloat();
        const bool highlight = over || hasKeyboardFocus(false);
        if (type == BasePluginEditor::Type::Toggle)
            hardware.drawToggleLever(g, area, getToggleState(), highlight);
        else
            hardware.drawLatch(g, area, finish, getToggleState(), down, highlight);
    }

private:
    const HardwareLookAndFeel& hardware;
    BasePluginEditor::Type type;
    BasePluginEditor::Finish finish;
    bool popup = false;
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
                  bool compactMode, bool verticalFader, const SwitchSpec* spec)
        : editor(ownerEditor),
          param(parameter),
          slider([this](const juce::MouseEvent&) { editor.showContextMenuForParameter(param, slider); }),
          isCompact(compactMode), isLamp(spec && spec->type == Type::Lamp)
    {
        if (verticalFader)
        {
            slider.setSliderStyle(juce::Slider::LinearVertical);
            slider.setSliderSnapsToMousePosition(false); // Drag relatively, like the knob.
        }

        nameLabel.setText(displayLabel.toUpperCase(), juce::dontSendNotification);
        nameLabel.setJustificationType(juce::Justification::centred);
        nameLabel.setFont(editor.lookAndFeel.makeMediumFont(isCompact ? 10.5f : 12.0f));
        const auto* paramWithId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(&param);
        const bool isWarningParam = (paramWithId != nullptr && paramWithId->paramID == "bus_drive");
        nameLabel.setColour(juce::Label::textColourId, isWarningParam ? kWarningLabelColour : kLabelColour);
        nameLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(nameLabel);

        if (spec == nullptr)
            configureSlider();
        else if (isLamp)
            setInterceptsMouseClicks(false, false);
        else
        {
            button = std::make_unique<ParameterSwitch>(editor.lookAndFeel, *spec);
            button->setTitle(displayLabel);
            button->onPopup = [this] { editor.showContextMenuForParameter(param, *button); };
            button->onClick = [this]
            {
                param.beginChangeGesture();
                param.setValueNotifyingHost(button->getToggleState() ? 1.0f : 0.0f);
                param.endChangeGesture();
                syncFromParam();
            };
            button->addMouseListener(this, false);
            addAndMakeVisible(*button);
        }

        valueLabel.setJustificationType(juce::Justification::centred);
        valueLabel.setFont(editor.lookAndFeel.makeRegularFont(isCompact ? 11.0f : 12.5f));
        valueLabel.setColour(juce::Label::textColourId, kValueColour);
        valueLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel);

        param.addListener(this);
        syncFromParam();
    }

    ~ParameterControl() override
    {
        if (button) button->removeMouseListener(this);
        else if (!isLamp) slider.removeMouseListener(this);
        param.removeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        if (isLamp)
        {
            const float size = isCompact ? 14.0f : 18.0f;
            editor.lookAndFeel.drawIndicatorLamp(g, getLocalBounds().toFloat().withSizeKeepingCentre(size, size),
                                                 param.getValue() >= 0.5f);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const int labelH = isCompact ? 15 : 19;
        nameLabel.setBounds(area.removeFromTop(labelH));
        valueLabel.setBounds(area.removeFromBottom(labelH));
        if (isLamp) return;
        if (button)
        {
            const int side = juce::jmin(isCompact ? 40 : 52, area.getHeight(), area.getWidth());
            button->setBounds(area.withSizeKeepingCentre(side, side));
            return;
        }
        if (slider.isVertical())
        {
            slider.setBounds(area.withSizeKeepingCentre(46, area.getHeight()));
            const float travel = slider.getPositionOfValue(0.0) - slider.getPositionOfValue(1.0);
            slider.setMouseDragSensitivity(juce::jmax(1, juce::roundToInt(travel)));
            return;
        }
        int knobSide = juce::jmin(area.getWidth(), area.getHeight());
        if (knobDiameter > 0) knobSide = juce::jmin(knobSide, knobDiameter);
        slider.setBounds(area.withSizeKeepingCentre(knobSide, knobSide));
    }

    int setKnob(const KnobSpec& knob)
    {
        HardwareLookAndFeel::setKnobStyle(slider, knob.style);
        knobDiameter = juce::jlimit(40, 108, knob.diameter);
        return knobDiameter;
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            syncFromParam();
    }

private:
    void configureSlider()
    {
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
    }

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
        if (button)
            button->setToggleState(param.getValue() >= 0.5f, juce::dontSendNotification);
        else if (!isLamp)
            slider.setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
        else
            repaint();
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
    std::unique_ptr<ParameterSwitch> button;
    juce::Label nameLabel;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    int knobDiameter = 0;
    bool isCompact = false;
    bool isLamp = false;
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterControl)
};

BasePluginEditor::BasePluginEditor(juce::AudioProcessor& processorRef, const juce::StringArray& verticalFaderIDs,
                                   const std::vector<SwitchSpec>& switches,
                                   const std::atomic<int>* stepSource, const std::vector<KnobSpec>& knobs)
    : AudioProcessorEditor(processorRef), runningStep(stepSource)
{
    setLookAndFeel(&lookAndFeel);
    buildControls(verticalFaderIDs, switches, knobs);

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

BasePluginEditor::BasePluginEditor(juce::AudioProcessor& owner, CustomPanel)
    : AudioProcessorEditor(owner), runningStep(nullptr)
{
    setLookAndFeel(&lookAndFeel);
    setOpaque(true);
    startTimerHz(30);
}

void BasePluginEditor::placeControl(juce::AudioProcessorParameter& param, const juce::String& label,
                                    juce::Rectangle<int> bounds, Knob style, const SwitchSpec* spec,
                                    bool verticalFader)
{
    auto ctrl = std::make_unique<ParameterControl>(*this, param, label, bounds.getHeight() < 90, verticalFader, spec);
    if (!verticalFader && style != Knob::Standard)
        ctrl->setKnob({ {}, style, bounds.getHeight() - 32 });
    addAndMakeVisible(*ctrl);
    ctrl->setBounds(bounds);
    panelControls.push_back(std::move(ctrl));
}

BasePluginEditor::~BasePluginEditor()
{
    juce::PopupMenu::dismissAllActiveMenus();
    stopTimer();
    panelControls.clear();
    sections.clear();
    setLookAndFeel(nullptr);
}

void BasePluginEditor::buildControls(const juce::StringArray& verticalFaderIDs,
                                   const std::vector<SwitchSpec>& switches, const std::vector<KnobSpec>& knobs)
{
    const auto addControl = [&](ControlRow& row, juce::AudioProcessorParameter& param, const juce::String& label)
    {
        const auto* withID = dynamic_cast<const juce::AudioProcessorParameterWithID*>(&param);
        const bool fader = withID != nullptr && verticalFaderIDs.contains(withID->paramID);
        if (fader)
            row.rowHeight = std::max(row.rowHeight, kFaderHeight);

        // Never reduce a continuous or multi-choice parameter to an on/off control.
        const SwitchSpec* spec = nullptr;
        if (withID && !fader)
            for (const auto& item : switches)
                if (item.id == withID->paramID && (item.type == Type::Lamp || param.getNumSteps() == 2))
                {
                    spec = &item;
                    break;
                }

        auto ctrl = std::make_unique<ParameterControl>(*this, param, label, row.isCompactRow, fader, spec);
        if (withID && !fader && !spec)
        {
            for (const auto& knob : knobs)
            {
                if (knob.id != withID->paramID) continue;
                row.knobWidth = std::max(row.knobWidth, ctrl->setKnob(knob));
                row.rowHeight = std::max(row.rowHeight, row.knobWidth + (row.isCompactRow ? 28 : 36));
                break;
            }
        }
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
                    const auto rowParameters = subGroup->getParameters(true);
                    // A shorter row below the step banks holds full-size master controls.
                    row.isCompactRow = !runningStep || section.rows.empty()
                        || static_cast<size_t>(rowParameters.size()) >= section.rows.front().controls.size();
                    row.rowHeight = row.isCompactRow ? kMiniControlHeight : kControlHeight;
                    for (auto* subParam : rowParameters)
                    {
                        if (subParam->isAutomatable())
                        {
                            const auto label = stripSectionPrefix(subParam->getName(128), section.title);
                            addControl(row, *subParam, label);
                        }
                    }

                    if (!row.controls.empty())
                    {
                        const int cellWidth = std::max(kMiniControlWidth, row.knobWidth + 6);
                        const int neededWidth = static_cast<int>(row.controls.size()) * cellWidth + 12;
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

        if (runningStep && col == 0)
        {
            const auto& steps = sections.front().rows.front().controls;
            for (size_t i = 0; i < steps.size(); ++i)
            {
                const float cx = static_cast<float>(steps[i]->getBounds().getCentreX());
                lookAndFeel.drawIndicatorLamp(g, { cx - 7.0f, static_cast<float>(contentTop + 6), 14.0f, 14.0f },
                                              displayedStep == static_cast<int>(i));
            }
        }
        else if (hasSectionHeaders && sections[col].title.isNotEmpty())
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
                const bool masters = runningStep && !row.isCompactRow;
                const int itemW = masters ? juce::jmin(kColumnWidth, (colW - 8) / (count + 1)) : (colW - 8) / count;
                // Centre the knob bank; reserve a matching slot at the right for the mode switch.
                const int startRowX = colX + (colW - itemW * (masters ? count - 1 : count)) / 2;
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
    for (auto& control : panelControls) control->syncIfDirty();
    refreshMeters();
    if (runningStep)
    {
        const int step = runningStep->load(std::memory_order_relaxed);
        if (step != displayedStep)
        {
            displayedStep = step;
            repaint(0, kHeaderHeight, getWidth(), kTopPadding + kSectionHeaderHeight + 2);
        }
    }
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
