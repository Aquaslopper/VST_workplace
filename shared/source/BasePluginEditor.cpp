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
constexpr int kPresetBarHeight = 26;
constexpr int kPresetMinWidth = 172;
constexpr int kPresetPreferredWidth = 280;
constexpr int kPresetArrowWidth = 22;
constexpr int kPresetSaveWidth = 40;
constexpr juce::int64 kMaxPresetBytes = 4 * 1024 * 1024;

const juce::Colour kLabelColour        { 0xFFD9D4C8 };
const juce::Colour kWarningLabelColour { 0xFFE84A4A };
const juce::Colour kSectionColour      { 0xFFB8B3A6 };
const juce::Colour kValueColour        { 0xFFA29D90 };
const juce::Colour kValueHoverColour   { 0xFFE3A145 };
const juce::Colour kBarBgTop           { 0xFF1A1916 };
const juce::Colour kBarBgBottom        { 0xFF12110F };
const juce::Colour kBarBorderDark      { 0xFF0E0D0B };
const juce::Colour kBarBorderLight     { 0xFF494741 };
const juce::Colour kBarHoverFill       { 0x33D9953B };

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
        nameLabel.setFont(editor.lookAndFeel.makeMediumFont(isCompact ? 11.5f : 13.0f));
        nameLabel.setMinimumHorizontalScale(0.72f);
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
        valueLabel.setFont(editor.lookAndFeel.makeRegularFont(isCompact ? 11.5f : 13.0f));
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
        const bool narrow = area.getWidth() < 48;
        const int labelH = narrow ? 11 : (isCompact ? 15 : 19);
        if (narrow)
        {
            nameLabel.setFont(editor.lookAndFeel.makeBoldFont(8.0f));
            nameLabel.setMinimumHorizontalScale(0.65f);
            valueLabel.setFont(editor.lookAndFeel.makeBoldFont(7.5f));
        }
        nameLabel.setBounds(area.removeFromTop(labelH));
        if (valueLabel.isVisible())
            valueLabel.setBounds(area.removeFromBottom(labelH));
        else
            valueLabel.setBounds(0, 0, 0, 0);
        if (isLamp) return;
        if (button)
        {
            const int side = juce::jmin(isCompact ? 40 : 52, area.getHeight(), area.getWidth());
            button->setBounds(area.withSizeKeepingCentre(side, side));
            return;
        }
        if (slider.isVertical())
        {
            slider.setBounds(area.withSizeKeepingCentre(juce::jmin(46, area.getWidth()), area.getHeight()));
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
        knobDiameter = juce::jlimit(10, 108, knob.diameter);
        return knobDiameter;
    }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            syncFromParam();
    }

    bool matchesParameter(const juce::AudioProcessorParameter& other) const noexcept { return &param == &other; }

    void setDragSensitivity(int pixels)
    {
        if (!isLamp && !button && !slider.isVertical())
            slider.setMouseDragSensitivity(juce::jmax(1, pixels));
    }

    void refreshDisplay() { syncFromParam(); }
    bool isDiscrete() const { return button != nullptr || dynamic_cast<const juce::AudioParameterChoice*>(&param) != nullptr; }
    void showDiscreteLegend()
    {
        showSwitchLegend = button != nullptr;
        valueLabel.setFont(editor.lookAndFeel.makeBoldFont(button ? 8.0f : 10.0f));
        valueLabel.setMinimumHorizontalScale(0.55f);
        setValueLabelVisible(true);
        refreshValueText();
    }
    void setValueLabelVisible(bool visible)
    {
        valueLabel.setVisible(visible);
        resized();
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
        if (showSwitchLegend)
        {
            auto low = param.getText(0.0f, 20).toUpperCase();
            auto high = param.getText(1.0f, 20).toUpperCase();
            if (low == "NORMAL") low = "NORM";
            if (high == "INVERSE") high = "INV";
            valueLabel.setText(juce::String::fromUTF8("↑") + high + "  "
                               + juce::String::fromUTF8("↓") + low, juce::dontSendNotification);
        }
        else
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
    bool showSwitchLegend = false;
    bool isCompact = false;
    bool isLamp = false;
    bool isDragging = false;
    bool isHovered = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterControl)
};

class BasePluginEditor::PresetBar final : public juce::Component
{
public:
    PresetBar(juce::AudioProcessor& proc, HardwareLookAndFeel& look)
        : processor(proc), ui(look)
    {
        setRepaintsOnMouseActivity(true);
        refreshPresetList();
    }

    ~PresetBar() override
    {
        fileChooser.reset();
    }

    void setPanelStyle(bool enabled) { panelStyle = enabled; repaint(); }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        if (b.getWidth() < static_cast<float>(kPresetMinWidth))
            return;
        if (panelStyle)
        {
            paintPanel(g);
            return;
        }

        // Recessed hardware OLED bar sitting inside the dark header strip.
        g.setColour(kBarBorderLight.withAlpha(0.55f));
        g.fillRoundedRectangle(b.translated(0.0f, 0.8f), 4.0f);
        g.setColour(kBarBorderDark);
        g.fillRoundedRectangle(b, 4.0f);

        const auto inner = b.reduced(1.0f);
        juce::ColourGradient bg(kBarBgTop, inner.getCentreX(), inner.getY(),
                                kBarBgBottom, inner.getCentreX(), inner.getBottom(), false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(inner, 3.0f);

        const auto prevRect = prevBounds().toFloat();
        const auto nameRect = nameBounds().toFloat();
        const auto nextRect = nextBounds().toFloat();
        const auto saveRect = saveBounds().toFloat();
        const bool hasPresets = !presetFiles.empty();

        if (hoverZone == Zone::Prev && hasPresets)
        {
            g.setColour(kBarHoverFill);
            g.fillRect(prevRect);
        }
        else if (hoverZone == Zone::Name)
        {
            g.setColour(kBarHoverFill.withAlpha(0.14f));
            g.fillRect(nameRect);
        }
        else if (hoverZone == Zone::Next && hasPresets)
        {
            g.setColour(kBarHoverFill);
            g.fillRect(nextRect);
        }
        else if (hoverZone == Zone::Save)
        {
            g.setColour(kBarHoverFill);
            g.fillRect(saveRect);
        }

        // Hairline segment dividers.
        g.setColour(kBarBorderLight.withAlpha(0.45f));
        g.drawVerticalLine(static_cast<int>(prevRect.getRight()), inner.getY() + 4.0f, inner.getBottom() - 4.0f);
        g.drawVerticalLine(static_cast<int>(nextRect.getX()), inner.getY() + 4.0f, inner.getBottom() - 4.0f);
        g.drawVerticalLine(static_cast<int>(saveRect.getX()), inner.getY() + 4.0f, inner.getBottom() - 4.0f);

        // Prev / Next chevrons.
        auto drawChevron = [&](juce::Rectangle<float> r, float dir, bool active, bool hot)
        {
            const float cx = r.getCentreX();
            const float cy = r.getCentreY();
            juce::Path p;
            p.startNewSubPath(cx + dir * 2.5f, cy - 4.0f);
            p.lineTo(cx - dir * 2.0f, cy);
            p.lineTo(cx + dir * 2.5f, cy + 4.0f);
            g.setColour(!active ? kValueColour.withAlpha(0.32f) : hot ? kValueHoverColour : kLabelColour);
            g.strokePath(p, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };
        drawChevron(prevRect, 1.0f, hasPresets, hoverZone == Zone::Prev);
        drawChevron(nextRect, -1.0f, hasPresets, hoverZone == Zone::Next);

        // Active preset label + tiny menu caret.
        g.setColour(hoverZone == Zone::Name ? kValueHoverColour : kLabelColour);
        g.setFont(ui.makeMediumFont(11.0f));
        g.drawText(currentName, nameRect.reduced(7.0f, 0.0f).withTrimmedRight(10.0f),
                   juce::Justification::centredLeft, true);

        juce::Path caret;
        const float cx = nameRect.getRight() - 9.0f;
        const float cy = nameRect.getCentreY();
        caret.startNewSubPath(cx - 3.0f, cy - 1.5f);
        caret.lineTo(cx, cy + 2.0f);
        caret.lineTo(cx + 3.0f, cy - 1.5f);
        g.strokePath(caret, juce::PathStrokeType(1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // SAVE quick button.
        g.setColour(hoverZone == Zone::Save ? kValueHoverColour : kValueColour);
        g.setFont(ui.makeBoldFont(9.0f));
        g.drawText("SAVE", saveRect, juce::Justification::centred, false);

        g.setColour(hoverZone != Zone::None ? kValueHoverColour.withAlpha(0.65f)
                                            : kBarBorderLight.withAlpha(0.55f));
        g.drawRoundedRectangle(inner, 3.0f, 0.9f);
    }

    void mouseMove(const juce::MouseEvent& e) override { updateHover(zoneAt(e.getPosition())); }
    void mouseExit(const juce::MouseEvent&) override { updateHover(Zone::None); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        switch (zoneAt(e.getPosition()))
        {
            case Zone::Prev: stepPreset(-1); break;
            case Zone::Next: stepPreset(1); break;
            case Zone::Name: showMenu(); break;
            case Zone::Save: savePresetAsync(); break;
            case Zone::None: break;
        }
    }

private:
    enum class Zone { None, Prev, Name, Next, Save };

    void paintPanel(juce::Graphics& g)
    {
        auto display = nameBounds().toFloat();
        g.setColour(juce::Colour(0xff77736c));
        g.fillRoundedRectangle(display, 2.0f);
        g.setColour(juce::Colour(0xff171615));
        g.fillRoundedRectangle(display.reduced(3.0f), 1.5f);
        g.setColour(juce::Colour(0xff050505));
        g.fillRoundedRectangle(display.reduced(7.0f), 1.0f);
        g.setColour(juce::Colour(0xffffaa43));
        g.setFont(ui.makeBoldFont(11.0f));
        g.drawFittedText(currentName, nameBounds().reduced(11, 9), juce::Justification::centredLeft, 1, 0.7f);
        auto button = [&](juce::Rectangle<int> bounds, const char* label, juce::Colour colour, bool enabled)
        {
            g.setColour(juce::Colour(0xffe6dfd5));
            g.setFont(ui.makeBoldFont(7.0f));
            g.drawText(label, bounds.withHeight(11), juce::Justification::centred, false);
            auto cap = bounds.toFloat().withTrimmedTop(12.0f).reduced(2.0f, 1.0f);
            g.setColour(juce::Colours::black);
            g.fillRoundedRectangle(cap.expanded(1.0f), 1.0f);
            g.setGradientFill(juce::ColourGradient(colour.brighter(enabled ? 0.2f : -0.2f),
                                                   cap.getCentreX(), cap.getY(), colour.darker(0.4f),
                                                   cap.getCentreX(), cap.getBottom(), false));
            g.fillRoundedRectangle(cap, 1.0f);
            ui.drawIndicatorLamp(g, {cap.getCentreX() - 2.5f, cap.getY() + 3.0f, 5.0f, 5.0f}, enabled, colour);
        };
        button(prevBounds(), "DEC", juce::Colour(0xff6ab74d), !presetFiles.empty());
        button(nextBounds(), "INC", juce::Colour(0xff6ab74d), !presetFiles.empty());
        button(saveBounds(), "SAVE", juce::Colour(0xff397bc0), true);
    }

    juce::Rectangle<int> prevBounds() const noexcept
    {
        if (panelStyle) return { getWidth() - 72, 3, 23, getHeight() - 6 };
        return { 1, 1, kPresetArrowWidth, getHeight() - 2 };
    }
    juce::Rectangle<int> saveBounds() const noexcept
    {
        if (panelStyle) return { getWidth() - 24, 3, 23, getHeight() - 6 };
        return { getWidth() - 1 - kPresetSaveWidth, 1, kPresetSaveWidth, getHeight() - 2 };
    }
    juce::Rectangle<int> nextBounds() const noexcept
    {
        if (panelStyle) return { getWidth() - 48, 3, 23, getHeight() - 6 };
        return { getWidth() - 1 - kPresetSaveWidth - kPresetArrowWidth, 1, kPresetArrowWidth, getHeight() - 2 };
    }
    juce::Rectangle<int> nameBounds() const noexcept
    {
        if (panelStyle) return { 3, 6, getWidth() - 77, getHeight() - 12 };
        const int x = 1 + kPresetArrowWidth;
        const int right = getWidth() - 1 - kPresetSaveWidth - kPresetArrowWidth;
        return { x, 1, juce::jmax(0, right - x), getHeight() - 2 };
    }

    Zone zoneAt(juce::Point<int> pt) const noexcept
    {
        if (prevBounds().contains(pt)) return Zone::Prev;
        if (nameBounds().contains(pt)) return Zone::Name;
        if (nextBounds().contains(pt)) return Zone::Next;
        if (saveBounds().contains(pt)) return Zone::Save;
        return Zone::None;
    }

    void updateHover(Zone z)
    {
        if (hoverZone != z)
        {
            hoverZone = z;
            setMouseCursor(z == Zone::None ? juce::MouseCursor::NormalCursor
                                           : juce::MouseCursor::PointingHandCursor);
            repaint();
        }
    }

    juce::File presetsDir() const
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Audio Plugin Project")
            .getChildFile("Presets")
            .getChildFile(juce::File::createLegalFileName(processor.getName()));
    }

    void refreshPresetList()
    {
        presetFiles.clear();
        const auto dir = presetsDir();
        if (dir.isDirectory())
        {
            juce::Array<juce::File> found;
            dir.findChildFiles(found, juce::File::findFiles, false, "*.preset");
            for (const auto& f : found)
                presetFiles.push_back(f);
            std::sort(presetFiles.begin(), presetFiles.end(),
                      [](const juce::File& a, const juce::File& b)
                      {
                          return a.getFileNameWithoutExtension().compareNatural(
                                     b.getFileNameWithoutExtension()) < 0;
                      });
        }

        activeIndex = -1;
        for (size_t i = 0; i < presetFiles.size(); ++i)
        {
            if (presetFiles[i].getFileNameWithoutExtension() == currentName)
            {
                activeIndex = static_cast<int>(i);
                break;
            }
        }
    }

    void applyDefault()
    {
        for (auto* p : processor.getParameters())
        {
            if (p == nullptr) continue;
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getDefaultValue());
            p->endChangeGesture();
        }
        currentName = "Default";
        activeIndex = -1;
        repaint();
    }

    void loadPresetFile(const juce::File& file, int listIdx = -1)
    {
        if (!file.existsAsFile()) return;
        const auto bytes = file.getSize();
        if (bytes <= 0 || bytes > kMaxPresetBytes) return;

        juce::MemoryBlock blob;
        if (!file.loadFileAsData(blob) || blob.isEmpty()) return;

        processor.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        currentName = file.getFileNameWithoutExtension();
        activeIndex = listIdx;
        repaint();
    }

    void stepPreset(int delta)
    {
        refreshPresetList();
        if (presetFiles.empty()) return;

        const int count = static_cast<int>(presetFiles.size());
        int nextIdx = 0;
        if (activeIndex < 0)
            nextIdx = (delta > 0) ? 0 : (count - 1);
        else
            nextIdx = (activeIndex + delta + count) % count;

        loadPresetFile(presetFiles[static_cast<size_t>(nextIdx)], nextIdx);
    }

    void savePresetAsync()
    {
        auto dir = presetsDir();
        dir.createDirectory();
        const auto suggested = (currentName.isNotEmpty() && currentName != "Default")
            ? juce::File::createLegalFileName(currentName)
            : "New Preset";
        const auto initial = dir.getChildFile(suggested + ".preset");

        fileChooser = std::make_unique<juce::FileChooser>("Save Preset", initial, "*.preset");
        const int browserFlags = juce::FileBrowserComponent::saveMode
                               | juce::FileBrowserComponent::canSelectFiles
                               | juce::FileBrowserComponent::warnAboutOverwriting;

        juce::Component::SafePointer<PresetBar> safe(this);
        fileChooser->launchAsync(browserFlags, [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            auto target = chooser.getResult();
            safe->fileChooser.reset();
            if (target == juce::File()) return;
            if (!target.hasFileExtension(".preset"))
                target = juce::File(target.getFullPathName() + ".preset");

            juce::MemoryBlock blob;
            safe->processor.getStateInformation(blob);
            if (blob.isEmpty()) return;

            target.getParentDirectory().createDirectory();
            if (target.replaceWithData(blob.getData(), blob.getSize()))
            {
                safe->currentName = target.getFileNameWithoutExtension();
                safe->refreshPresetList();
                safe->repaint();
            }
        });
    }

    void loadPresetFileAsync()
    {
        const auto dir = presetsDir();
        const auto start = dir.isDirectory()
            ? dir
            : juce::File::getSpecialLocation(juce::File::userHomeDirectory);

        fileChooser = std::make_unique<juce::FileChooser>("Load Preset", start, "*.preset");
        const int browserFlags = juce::FileBrowserComponent::openMode
                               | juce::FileBrowserComponent::canSelectFiles;

        juce::Component::SafePointer<PresetBar> safe(this);
        fileChooser->launchAsync(browserFlags, [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            const auto chosen = chooser.getResult();
            safe->fileChooser.reset();
            if (chosen == juce::File()) return;
            safe->loadPresetFile(chosen);
            safe->refreshPresetList();
            safe->repaint();
        });
    }

    void deleteCurrentPreset()
    {
        if (activeIndex < 0 || static_cast<size_t>(activeIndex) >= presetFiles.size())
            return;
        const auto file = presetFiles[static_cast<size_t>(activeIndex)];
        if (file.existsAsFile())
            file.moveToTrash();
        currentName = "Default";
        refreshPresetList();
        repaint();
    }

    void showMenu()
    {
        refreshPresetList();

        juce::PopupMenu menu;
        menu.setLookAndFeel(&ui);
        menu.addItem(1, "Default (Init)", true, activeIndex == -1 && currentName == "Default");

        if (!presetFiles.empty())
        {
            menu.addSeparator();
            for (size_t i = 0; i < presetFiles.size(); ++i)
            {
                const int itemId = 100 + static_cast<int>(i);
                menu.addItem(itemId, presetFiles[i].getFileNameWithoutExtension(),
                             true, activeIndex == static_cast<int>(i));
            }
        }

        menu.addSeparator();
        menu.addItem(2, "Save Preset...");
        menu.addItem(3, "Load Preset File...");
        menu.addItem(4, "Delete Current Preset",
                     activeIndex >= 0 && static_cast<size_t>(activeIndex) < presetFiles.size());
        menu.addItem(5, "Open Presets Folder");

        juce::Component::SafePointer<PresetBar> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                           [safe](int result)
                           {
                               if (safe == nullptr || result == 0) return;
                               if (result == 1) safe->applyDefault();
                               else if (result == 2) safe->savePresetAsync();
                               else if (result == 3) safe->loadPresetFileAsync();
                               else if (result == 4) safe->deleteCurrentPreset();
                               else if (result == 5)
                               {
                                   auto dir = safe->presetsDir();
                                   dir.createDirectory();
                                   dir.revealToUser();
                               }
                               else if (result >= 100)
                               {
                                   const size_t idx = static_cast<size_t>(result - 100);
                                   if (idx < safe->presetFiles.size())
                                       safe->loadPresetFile(safe->presetFiles[idx], static_cast<int>(idx));
                               }
                           });
    }

    juce::AudioProcessor& processor;
    HardwareLookAndFeel& ui;
    std::vector<juce::File> presetFiles;
    juce::String currentName { "Default" };
    int activeIndex = -1;
    Zone hoverZone = Zone::None;
    bool panelStyle = false;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PresetBar)
};

BasePluginEditor::BasePluginEditor(juce::AudioProcessor& processorRef, const juce::StringArray& verticalFaderIDs,
                                   const std::vector<SwitchSpec>& switches,
                                   const std::atomic<int>* stepSource, const std::vector<KnobSpec>& knobs)
    : AudioProcessorEditor(processorRef), runningStep(stepSource)
{
    setLookAndFeel(&lookAndFeel);
    initPresetBar();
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
    initPresetBar();
    setOpaque(true);
    startTimerHz(30);
}

void BasePluginEditor::initPresetBar()
{
    if (processor.getParameters().isEmpty())
        return;
    presetBar = std::make_unique<PresetBar>(processor, lookAndFeel);
    addAndMakeVisible(*presetBar);
}

void BasePluginEditor::layoutPresetBar()
{
    if (!presetBar) return;
    if (presetBarSuppressed)
    {
        presetBar->setVisible(false);
        return;
    }

    if (!customPresetBounds.isEmpty())
    {
        presetBar->setVisible(true);
        presetBar->setBounds(customPresetBounds);
        return;
    }

    juce::String spacedTitle;
    const auto upper = processor.getName().toUpperCase();
    for (int i = 0; i < upper.length(); ++i)
    {
        if (i > 0) spacedTitle << ' ';
        spacedTitle << upper[i];
    }

    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(lookAndFeel.makeMediumFont(16.0f), spacedTitle, 0.0f, 0.0f);
    const int titleW = static_cast<int>(std::ceil(glyphs.getBoundingBox(0, -1, false).getWidth()));
    const int minX = 18 + titleW + 16;
    const int maxLogoW = static_cast<int>(std::ceil(static_cast<float>(getWidth()) * 0.25f));
    const int logoW = juce::jmin(maxLogoW, 54);
    const int maxX = getWidth() - 10 - logoW - 14;
    const int avail = maxX - minX;

    if (avail < kPresetMinWidth)
    {
        presetBar->setVisible(false);
        return;
    }

    const int w = juce::jlimit(kPresetMinWidth, kPresetPreferredWidth, avail);
    const int x = juce::jlimit(minX, maxX - w, (getWidth() - w) / 2);
    presetBar->setVisible(true);
    presetBar->setBounds(x, (kHeaderHeight - kPresetBarHeight) / 2, w, kPresetBarHeight);
}

void BasePluginEditor::placeControl(juce::AudioProcessorParameter& param, const juce::String& label,
                                    juce::Rectangle<int> bounds, Knob style, const SwitchSpec* spec,
                                    bool verticalFader, int knobDiameter)
{
    auto ctrl = std::make_unique<ParameterControl>(*this, param, label, bounds.getHeight() < 90, verticalFader, spec);
    if (!verticalFader && (style != Knob::Standard || knobDiameter > 0))
        ctrl->setKnob({ {}, style, knobDiameter > 0 ? knobDiameter : bounds.getHeight() - 32 });
    addAndMakeVisible(*ctrl);
    ctrl->setBounds(bounds);
    panelControls.push_back(std::move(ctrl));
}

void BasePluginEditor::setControlEnabled(juce::AudioProcessorParameter& param, bool enabled, float disabledAlpha)
{
    for (auto& ctrl : panelControls)
    {
        if (!ctrl->matchesParameter(param)) continue;
        ctrl->setEnabled(enabled);
        ctrl->setAlpha(enabled ? 1.0f : disabledAlpha);
        ctrl->refreshDisplay();
    }
}

void BasePluginEditor::setControlDragSensitivity(juce::AudioProcessorParameter& param, int pixels)
{
    for (auto& ctrl : panelControls)
        if (ctrl->matchesParameter(param))
            ctrl->setDragSensitivity(pixels);
}

void BasePluginEditor::setPanelValueLabelsVisible(bool visible)
{
    for (auto& ctrl : panelControls)
        ctrl->setValueLabelVisible(visible);
}

void BasePluginEditor::setDiscretePanelValueLabelsVisible()
{
    for (auto& ctrl : panelControls)
        if (ctrl->isDiscrete()) ctrl->showDiscreteLegend();
}

void BasePluginEditor::setPresetBarBounds(juce::Rectangle<int> bounds)
{
    customPresetBounds = bounds;
    if (presetBar) presetBar->setPanelStyle(!bounds.isEmpty());
    layoutPresetBar();
}

void BasePluginEditor::setPresetBarVisible(bool visible)
{
    presetBarSuppressed = !visible;
    if (presetBar) presetBar->setVisible(visible);
}

BasePluginEditor::~BasePluginEditor()
{
    juce::PopupMenu::dismissAllActiveMenus();
    stopTimer();
    presetBar.reset();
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
    layoutPresetBar();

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
