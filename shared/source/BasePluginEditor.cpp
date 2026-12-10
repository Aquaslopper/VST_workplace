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
constexpr int kMaxFlatColumns = 4;

const juce::Colour kLabelColour { 0xFFD9D4C8 };
const juce::Colour kSectionColour { 0xFFB8B3A6 };
const juce::Colour kValueColour { 0xFFA29D90 };
const juce::Colour kValueHoverColour { 0xFFE3A145 };

class RotarySlider final : public juce::Slider
{
public:
    explicit RotarySlider(std::function<void(const juce::MouseEvent&)> rightClickCallback)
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

class BasePluginEditor::RotaryControl final : public juce::Component,
                                            private juce::AudioProcessorParameter::Listener
{
public:
    RotaryControl(BasePluginEditor& ownerEditor,
                  juce::AudioProcessorParameter& parameter,
                  const juce::String& displayLabel)
        : editor(ownerEditor),
          param(parameter),
          slider([this](const juce::MouseEvent&) { editor.showContextMenuForParameter(param, slider); })
    {
        nameLabel.setText(displayLabel.toUpperCase(), juce::dontSendNotification);
        nameLabel.setJustificationType(juce::Justification::centred);
        nameLabel.setFont(editor.lookAndFeel.makeMediumFont(10.5f));
        nameLabel.setColour(juce::Label::textColourId, kLabelColour);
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
        valueLabel.setFont(editor.lookAndFeel.makeRegularFont(10.0f));
        valueLabel.setColour(juce::Label::textColourId, kValueColour);
        valueLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(valueLabel);

        param.addListener(this);
        syncFromParam();
    }

    ~RotaryControl() override
    {
        slider.removeMouseListener(this);
        param.removeListener(this);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        nameLabel.setBounds(area.removeFromTop(16));
        valueLabel.setBounds(area.removeFromBottom(16));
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
    RotarySlider slider;
    juce::Label nameLabel;
    juce::Label valueLabel;
    std::atomic<bool> dirty { false };
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RotaryControl)
};

BasePluginEditor::BasePluginEditor(juce::AudioProcessor& processorRef)
    : AudioProcessorEditor(processorRef)
{
    setLookAndFeel(&lookAndFeel);
    buildControls();

    const int numCols = std::max(1, static_cast<int>(sections.size()));
    const bool hasSectionHeaders = sections.size() > 1 || (!sections.empty() && sections[0].title.isNotEmpty());

    const int width = sections.empty()
        ? 380
        : (kSidePadding * 2 + numCols * kColumnWidth);

    const int height = sections.empty()
        ? 110
        : (kHeaderHeight + kTopPadding + (hasSectionHeaders ? kSectionHeaderHeight : 0)
           + maxRowsInSection * kControlHeight + kBottomPadding);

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

            for (auto* param : group->getParameters(true))
            {
                if (param->isAutomatable())
                {
                    const auto label = stripSectionPrefix(param->getName(128), section.title);
                    auto ctrl = std::make_unique<RotaryControl>(*this, *param, label);
                    addAndMakeVisible(*ctrl);
                    section.controls.push_back(std::move(ctrl));
                }
            }

            if (!section.controls.empty())
            {
                maxRowsInSection = std::max(maxRowsInSection, static_cast<int>(section.controls.size()));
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
                auto ctrl = std::make_unique<RotaryControl>(*this, *param, param->getName(128));
                addAndMakeVisible(*ctrl);
                sections[colIdx].controls.push_back(std::move(ctrl));
            }

            for (const auto& s : sections)
                maxRowsInSection = std::max(maxRowsInSection, static_cast<int>(s.controls.size()));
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

    for (size_t col = 0; col < sections.size(); ++col)
    {
        const int colX = kSidePadding + static_cast<int>(col) * kColumnWidth;

        if (col > 0)
            lookAndFeel.drawSectionDivider(g, colX, dividerTop, dividerBottom);

        if (hasSectionHeaders && sections[col].title.isNotEmpty())
        {
            g.setColour(kSectionColour);
            g.setFont(lookAndFeel.makeBoldFont(11.5f));
            g.drawText(sections[col].title.toUpperCase(),
                       colX + 4, contentTop, kColumnWidth - 8, kSectionHeaderHeight - 4,
                       juce::Justification::centred, true);
        }
    }
}

void BasePluginEditor::resized()
{
    if (sections.empty())
        return;

    const bool hasSectionHeaders = sections.size() > 1 || sections[0].title.isNotEmpty();
    const int startY = kHeaderHeight + kTopPadding + (hasSectionHeaders ? kSectionHeaderHeight : 0);

    for (size_t col = 0; col < sections.size(); ++col)
    {
        const int colX = kSidePadding + static_cast<int>(col) * kColumnWidth;
        const auto& controls = sections[col].controls;

        for (size_t row = 0; row < controls.size(); ++row)
        {
            const int ctrlY = startY + static_cast<int>(row) * kControlHeight;
            controls[row]->setBounds(colX + 8, ctrlY, kColumnWidth - 16, kControlHeight - 4);
        }
    }
}

void BasePluginEditor::timerCallback()
{
    for (auto& section : sections)
        for (auto& ctrl : section.controls)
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
