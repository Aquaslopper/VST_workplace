#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

namespace
{
const juce::Colour kPanelDark      { 0xFF33322E };
const juce::Colour kTextPrimary    { 0xFFE5E0D5 };
const juce::Colour kTextMuted      { 0xFF9F9A8E };
const juce::Colour kAccentAmber    { 0xFFD9953B };
const juce::Colour kGrooveDark     { 0xFF151412 };
const juce::Colour kGrooveLight    { 0xFF494741 };
const juce::Colour kSectionLine    { 0xFF8A8478 };
const juce::Colour kRedLamp        { 0xFFD94A3A };

// Subtle section accent colors (fine lines only, close to shared artstyle)
const juce::Colour kStringsAccent   { 0xFFC9A45A };
const juce::Colour kOrganAccent     { 0xFF8FB7A0 };
const juce::Colour kSelectorAccent  { 0xFFB9A97A };
const juce::Colour kBrassAccent     { 0xFFD08A5A };
const juce::Colour kTransAccent     { 0xFF9FA8B8 };

juce::String formatParamValue(juce::RangedAudioParameter* param)
{
    if (param == nullptr)
        return {};
    return param->getCurrentValueAsText();
}
} // namespace

// ====================== Em25LookAndFeel ======================

void Em25LookAndFeel::drawLinearSlider(juce::Graphics& g,
                                       int x, int y, int width, int height,
                                       float sliderPos, float minSliderPos, float maxSliderPos,
                                       juce::Slider::SliderStyle style,
                                       juce::Slider& slider)
{
    const bool isVertical = (style == juce::Slider::LinearVertical || style == juce::Slider::LinearBarVertical);

    if (isVertical)
    {
        const auto bounds = juce::Rectangle<float>((float)x, (float)y, (float)width, (float)height);
        const float trackW = juce::jmin(8.0f, bounds.getWidth() * 0.28f);
        const float trackX = bounds.getCentreX() - trackW * 0.5f;
        const float trackTop = bounds.getY() + 6.0f;
        const float trackBottom = bounds.getBottom() - 6.0f;
        const float trackH = trackBottom - trackTop;

        // Track groove
        juce::Rectangle<float> track(trackX, trackTop, trackW, trackH);
        g.setColour(kGrooveDark);
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(kGrooveLight.withAlpha(0.45f));
        g.drawRoundedRectangle(track, 2.0f, 1.0f);

        // Tick marks (5 ticks)
        g.setColour(kTextMuted.withAlpha(0.45f));
        for (int i = 0; i < 5; ++i)
        {
            const float t = (float)i / 4.0f;
            const float yy = trackTop + t * trackH;
            const float x1 = trackX - 6.0f;
            const float x2 = trackX - 2.0f;
            const float x3 = track.getRight() + 2.0f;
            const float x4 = track.getRight() + 6.0f;
            g.drawHorizontalLine((int)std::round(yy), x1, x2);
            g.drawHorizontalLine((int)std::round(yy), x3, x4);
        }

        // Filled value
        const float pos = juce::jlimit(trackTop, trackBottom, sliderPos);
        const float fillH = trackBottom - pos;
        if (fillH > 0.0f)
        {
            juce::Rectangle<float> fill(trackX + 1.0f, pos, trackW - 2.0f, fillH);
            g.setColour(kAccentAmber.withAlpha(0.35f));
            g.fillRoundedRectangle(fill, 1.5f);
        }

        // Cap
        const float capW = juce::jmin(bounds.getWidth() - 4.0f, 28.0f);
        const float capH = 12.0f;
        juce::Rectangle<float> cap(bounds.getCentreX() - capW * 0.5f, pos - capH * 0.5f, capW, capH);
        cap = cap.constrainedWithin(bounds.reduced(1.0f));

        const bool hot = slider.isMouseOverOrDragging();
        juce::ColourGradient capGrad(juce::Colour(0xFF5A5852), cap.getX(), cap.getY(),
                                     juce::Colour(0xFF2A2926), cap.getX(), cap.getBottom(), false);
        g.setGradientFill(capGrad);
        g.fillRoundedRectangle(cap, 2.0f);

        g.setColour(hot ? kAccentAmber.withAlpha(0.85f) : kGrooveLight.withAlpha(0.70f));
        g.drawRoundedRectangle(cap, 2.0f, 1.0f);

        // Cap center line
        g.setColour(kTextPrimary.withAlpha(hot ? 0.95f : 0.75f));
        g.drawHorizontalLine((int)std::round(cap.getCentreY()), cap.getX() + 3.0f, cap.getRight() - 3.0f);
        return;
    }

    if (style == juce::Slider::LinearHorizontal || style == juce::Slider::LinearBar)
    {
        const auto bounds = juce::Rectangle<float>((float)x, (float)y, (float)width, (float)height);
        const float trackH = juce::jmin(8.0f, bounds.getHeight() * 0.35f);
        const float trackY = bounds.getCentreY() - trackH * 0.5f;
        const float trackLeft = bounds.getX() + 6.0f;
        const float trackRight = bounds.getRight() - 6.0f;
        const float trackW = trackRight - trackLeft;

        juce::Rectangle<float> track(trackLeft, trackY, trackW, trackH);
        g.setColour(kGrooveDark);
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(kGrooveLight.withAlpha(0.45f));
        g.drawRoundedRectangle(track, 2.0f, 1.0f);

        // center mark
        g.setColour(kTextMuted.withAlpha(0.55f));
        const float midX = track.getCentreX();
        g.drawVerticalLine((int)std::round(midX), trackY - 5.0f, trackY - 1.0f);
        g.drawVerticalLine((int)std::round(midX), track.getBottom() + 1.0f, track.getBottom() + 5.0f);

        const float pos = juce::jlimit(trackLeft, trackRight, sliderPos);
        const float capW = 14.0f;
        const float capH = juce::jmin(bounds.getHeight() - 4.0f, 26.0f);
        juce::Rectangle<float> cap(pos - capW * 0.5f, bounds.getCentreY() - capH * 0.5f, capW, capH);
        cap = cap.constrainedWithin(bounds.reduced(1.0f));

        const bool hot = slider.isMouseOverOrDragging();
        juce::ColourGradient capGrad(juce::Colour(0xFF5A5852), cap.getX(), cap.getY(),
                                     juce::Colour(0xFF2A2926), cap.getX(), cap.getBottom(), false);
        g.setGradientFill(capGrad);
        g.fillRoundedRectangle(cap, 2.0f);

        g.setColour(hot ? kAccentAmber.withAlpha(0.85f) : kGrooveLight.withAlpha(0.70f));
        g.drawRoundedRectangle(cap, 2.0f, 1.0f);

        g.setColour(kTextPrimary.withAlpha(hot ? 0.95f : 0.75f));
        g.drawVerticalLine((int)std::round(cap.getCentreX()), cap.getY() + 3.0f, cap.getBottom() - 3.0f);
        return;
    }

    // Fallback
    juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos, style, slider);
}

void Em25LookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                       bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    auto bounds = button.getLocalBounds().toFloat().reduced(2.0f);
    const bool on = button.getToggleState();
    const bool hot = shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown;

    // Lamp indicator (small dot above button feel)
    const float lampSize = 6.0f;
    juce::Rectangle<float> lamp(bounds.getCentreX() - lampSize * 0.5f, bounds.getY() + 1.0f, lampSize, lampSize);

    // Button body
    juce::Rectangle<float> body = bounds.withTrimmedTop(lampSize + 5.0f);
    body = body.withSizeKeepingCentre(juce::jmin(body.getWidth(), 22.0f), juce::jmin(body.getHeight(), 18.0f));

    // Lamp
    g.setColour(on ? kAccentAmber : juce::Colour(0xFF3A2A1A));
    g.fillEllipse(lamp);
    g.setColour(on ? kAccentAmber.brighter(0.4f) : kGrooveLight.withAlpha(0.5f));
    g.drawEllipse(lamp, 0.8f);
    if (on)
    {
        g.setColour(kAccentAmber.withAlpha(0.25f));
        g.fillEllipse(lamp.expanded(3.0f));
    }

    // Body
    juce::ColourGradient bg(juce::Colour(0xFF4A4843), body.getX(), body.getY(),
                            juce::Colour(0xFF252422), body.getX(), body.getBottom(), false);
    g.setGradientFill(bg);
    g.fillRoundedRectangle(body, 2.0f);

    g.setColour(hot ? kAccentAmber.withAlpha(0.8f) : kGrooveLight.withAlpha(0.6f));
    g.drawRoundedRectangle(body, 2.0f, 1.0f);

    // Pressed/on inner shade
    if (on)
    {
        g.setColour(kAccentAmber.withAlpha(0.12f));
        g.fillRoundedRectangle(body.reduced(1.5f), 1.5f);
    }
}

// ====================== PluginEditor ======================

PluginEditor::PluginEditor(PluginProcessor& p)
    : juce::AudioProcessorEditor(&p),
      processorRef(p),
      keyboard(p.getKeyboardState(), juce::MidiKeyboardComponent::horizontalKeyboard)
{
    setLookAndFeel(&lookAndFeel);
    setOpaque(true);

    buildControls();

    keyboard.setAvailableRange(PluginProcessor::kLowestNote, PluginProcessor::kHighestNote); // C2..C6 (49 keys)
    keyboard.setLowestVisibleKey(PluginProcessor::kLowestNote);
    keyboard.setScrollButtonsVisible(false);
    keyboard.setKeyWidth(18.0f);
    keyboard.setColour(juce::MidiKeyboardComponent::whiteNoteColourId, juce::Colour(0xFFE8E2D6));
    keyboard.setColour(juce::MidiKeyboardComponent::blackNoteColourId, juce::Colour(0xFF1C1B19));
    keyboard.setColour(juce::MidiKeyboardComponent::keySeparatorLineColourId, juce::Colour(0xFF5A5852));
    keyboard.setColour(juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, juce::Colour(0xFFD9953B).withAlpha(0.20f));
    keyboard.setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, juce::Colour(0xFFD9953B).withAlpha(0.40f));
    keyboard.setColour(juce::MidiKeyboardComponent::shadowColourId, juce::Colours::transparentBlack);
    keyboard.setColour(juce::MidiKeyboardComponent::upDownButtonBackgroundColourId, juce::Colour(0xFF33322E));
    addAndMakeVisible(keyboard);

    // Default size (matches blueprint proportions: wide panel + keyboard)
    setSize(1060, 580);
    startTimerHz(15);
}

PluginEditor::~PluginEditor()
{
    stopTimer();
    keyboard.setLookAndFeel(nullptr);
    for (auto& s : sliders) s->slider.setLookAndFeel(nullptr);
    for (auto& b : buttons) b->button.setLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

PluginEditor::SliderControl* PluginEditor::addSlider(const juce::String& paramId, const juce::String& caption, bool horizontal)
{
    juce::RangedAudioParameter* param = nullptr;
    for (auto* p : processorRef.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (withId->paramID == paramId)
            {
                param = dynamic_cast<juce::RangedAudioParameter*>(p);
                break;
            }
        }
    }
    if (param == nullptr)
        return nullptr;

    auto c = std::make_unique<SliderControl>();
    c->param = param;
    c->paramId = paramId;
    c->caption = caption;
    c->isHorizontal = horizontal;

    auto& s = c->slider;
    s.setSliderStyle(horizontal ? juce::Slider::LinearHorizontal : juce::Slider::LinearVertical);
    s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    s.setMouseDragSensitivity(160);
    s.setScrollWheelEnabled(true);
    s.setPopupDisplayEnabled(false, false, this);

    // Range/step
    const auto& range = param->getNormalisableRange();
    if (param->getNumSteps() > 1 && param->getNumSteps() != juce::AudioProcessor::getDefaultNumParameterSteps())
    {
        const double step = 1.0 / static_cast<double>(param->getNumSteps() - 1);
        s.setRange(0.0, 1.0, step);
    }
    else
    {
        s.setRange(0.0, 1.0, 0.0);
    }
    s.setDoubleClickReturnValue(true, param->getDefaultValue());

    c->attachment = std::make_unique<juce::SliderParameterAttachment>(*param, s);

    c->nameLabel.setText(caption, juce::dontSendNotification);
    c->nameLabel.setJustificationType(juce::Justification::centred);
    c->nameLabel.setColour(juce::Label::textColourId, kTextPrimary);
    c->nameLabel.setInterceptsMouseClicks(false, false);

    c->valueLabel.setText(formatParamValue(param), juce::dontSendNotification);
    c->valueLabel.setJustificationType(juce::Justification::centred);
    c->valueLabel.setColour(juce::Label::textColourId, kTextMuted);
    c->valueLabel.setInterceptsMouseClicks(false, false);

    addAndMakeVisible(s);
    addAndMakeVisible(c->nameLabel);
    addAndMakeVisible(c->valueLabel);

    sliders.push_back(std::move(c));
    return sliders.back().get();
}

PluginEditor::ButtonControl* PluginEditor::addButton(const juce::String& paramId, const juce::String& caption)
{
    juce::RangedAudioParameter* param = nullptr;
    for (auto* p : processorRef.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
        {
            if (withId->paramID == paramId)
            {
                param = dynamic_cast<juce::RangedAudioParameter*>(p);
                break;
            }
        }
    }
    if (param == nullptr)
        return nullptr;

    auto c = std::make_unique<ButtonControl>();
    c->param = param;
    c->paramId = paramId;
    c->caption = caption;
    c->button.setClickingTogglesState(true);

    auto* boolParam = dynamic_cast<juce::AudioParameterBool*>(param);
    if (boolParam != nullptr)
        c->attachment = std::make_unique<juce::ButtonParameterAttachment>(*boolParam, c->button);

    c->nameLabel.setText(caption, juce::dontSendNotification);
    c->nameLabel.setJustificationType(juce::Justification::centred);
    c->nameLabel.setColour(juce::Label::textColourId, kTextPrimary);
    c->nameLabel.setInterceptsMouseClicks(false, false);

    addAndMakeVisible(c->button);
    addAndMakeVisible(c->nameLabel);

    buttons.push_back(std::move(c));
    return buttons.back().get();
}

PluginEditor::ButtonControl* PluginEditor::addDecorativeButton(const juce::String& caption)
{
    auto c = std::make_unique<ButtonControl>();
    c->caption = caption;
    c->isPower = true;
    c->button.setClickingTogglesState(false);
    c->button.setEnabled(false);

    c->nameLabel.setText(caption, juce::dontSendNotification);
    c->nameLabel.setJustificationType(juce::Justification::centred);
    c->nameLabel.setColour(juce::Label::textColourId, kTextMuted);
    c->nameLabel.setInterceptsMouseClicks(false, false);

    addAndMakeVisible(c->button);
    addAndMakeVisible(c->nameLabel);

    buttons.push_back(std::move(c));
    return buttons.back().get();
}

PluginEditor::SliderControl* PluginEditor::findSlider(const juce::String& paramId)
{
    for (auto& s : sliders)
        if (s->paramId == paramId)
            return s.get();
    return nullptr;
}

PluginEditor::ButtonControl* PluginEditor::findButton(const juce::String& paramId)
{
    for (auto& b : buttons)
        if (b->paramId == paramId)
            return b.get();
    return nullptr;
}

void PluginEditor::buildControls()
{
    // STRINGS
    addSlider("str_attack", "ATK");
    addSlider("str_decay",  "DEC");
    addButton("str_tails",  "SPAD");
    addSlider("str_16l", "16'");
    addSlider("str_8l",  "8'");
    addSlider("str_4l",  "4'");
    addSlider("str_8r",  "8'");
    addSlider("str_4r",  "4'");

    // ORGAN
    addSlider("org_16l", "16'");
    addSlider("org_8l",  "8'");
    addSlider("org_4l",  "4'");
    addSlider("org_2l",  "2'");
    addSlider("org_8r",  "8'");
    addSlider("org_4r",  "4'");
    addSlider("org_2r",  "2'");

    // SELECTOR
    addButton("sel_strings", "STR");
    addButton("sel_organ",   "ORG");
    addButton("sel_winds",   "WIND");

    // BRASS / WINDS
    addSlider("wnd_vibrato", "VIB");
    addSlider("wnd_16l", "16'");
    addSlider("wnd_8l",  "8'");
    addSlider("wnd_4l",  "4'");
    addSlider("wnd_8r",  "8'");
    addSlider("wnd_4r",  "4'");
    addSlider("wnd_speed", "SPD");
    addSlider("wnd_delay", "DLY");
    addSlider("wnd_attack", "A");
    addSlider("wnd_decay",  "D");
    addSlider("wnd_sustain","S");
    addSlider("wnd_release","R");
    addButton("wnd_mono", "MONO");
    addSlider("wnd_env_amount", "ENV");
    addSlider("wnd_mod_amount", "MOD");
    addSlider("wnd_cutoff", "CUT");
    addSlider("wnd_accent", "ACC");

    // TRANSPOSER
    addSlider("trn_tune", "TUNE");
    addSlider("trn_time", "TIME");
    addSlider("trn_interval", "INT");
    addSlider("trn_volume", "VOL");
    addButton("trn_octave", "OCT");
    addSlider("trn_transposer", "TRANSPOSE", true);

    // POWER
    addButton("pwr_on", "POWER");

    // Font setup
    for (auto& s : sliders)
    {
        s->nameLabel.setFont(lookAndFeel.makeMediumFont(10.0f));
        s->valueLabel.setFont(lookAndFeel.makeRegularFont(9.0f));
    }
    for (auto& b : buttons)
    {
        b->nameLabel.setFont(lookAndFeel.makeMediumFont(9.5f));
    }

    syncAllValues();
}

void PluginEditor::syncAllValues()
{
    for (auto& s : sliders)
    {
        if (s->param != nullptr)
            s->valueLabel.setText(formatParamValue(s->param), juce::dontSendNotification);
    }
}

void PluginEditor::timerCallback()
{
    syncAllValues();
}

void PluginEditor::layoutSlider(SliderControl& c, juce::Rectangle<int> area, bool horizontal)
{
    if (horizontal)
    {
        auto r = area.reduced(6, 2);
        c.nameLabel.setBounds(r.removeFromTop(14));
        c.valueLabel.setBounds(r.removeFromBottom(14));
        c.slider.setBounds(r.reduced(4, 0));
        c.nameLabel.setVisible(true);
        c.valueLabel.setVisible(true);
        return;
    }

    auto r = area.reduced(2, 2);
    c.nameLabel.setBounds(r.removeFromTop(14));
    c.valueLabel.setBounds(r.removeFromBottom(14));
    c.slider.setBounds(r.reduced(6, 2));
    c.nameLabel.setVisible(true);
    c.valueLabel.setVisible(true);
}

void PluginEditor::layoutButton(ButtonControl& c, juce::Rectangle<int> area)
{
    auto r = area.reduced(4, 2);
    c.nameLabel.setBounds(r.removeFromTop(14));
    // button gets the rest (drawToggleButton paints lamp + body)
    c.button.setBounds(r.reduced(2, 4));
    c.nameLabel.setVisible(true);
}


void PluginEditor::resized()
{
    auto bounds = getLocalBounds();

    // Header is painted in paint() (42px)
    bounds.removeFromTop(42);
    bounds.reduce(8, 6);

    // Top panel
    auto top = bounds.removeFromTop(juce::jmax(210, (int)(bounds.getHeight() * 0.48f)));

    // Name strip
    nameStripArea = juce::Rectangle<int>(top.getX(), top.getBottom() + 2, top.getWidth(), 26);
    auto bottom = bounds;
    bottom.setY(nameStripArea.getBottom() + 4);

    // ---- Top sections (left to right: POWER | STRINGS | ORGAN | SELECTOR | BRASS) ----
    auto topRow = top;
    powerArea    = topRow.removeFromLeft(58);
    topRow.removeFromLeft(3);
    stringsArea  = topRow.removeFromLeft(juce::jmax(220, (int)(topRow.getWidth() * 0.23f)));
    topRow.removeFromLeft(3);
    organArea    = topRow.removeFromLeft(juce::jmax(200, (int)(topRow.getWidth() * 0.22f)));
    topRow.removeFromLeft(3);
    selectorArea = topRow.removeFromLeft(78);
    topRow.removeFromLeft(3);
    brassArea    = topRow; // rest

    // ---- POWER ----
    {
        auto r = powerArea.reduced(4, 6);
        r.removeFromTop(20);
        if (auto* b = findButton("pwr_on"))
        {
            auto area = r.withSizeKeepingCentre(40, 64).translated(0, 16);
            layoutButton(*b, area);
            b->nameLabel.setText("NET", juce::dontSendNotification); // СЕТЬ
        }
    }

    // ---- STRINGS ----
    {
        auto r = stringsArea.reduced(4, 6);
        r.removeFromTop(20); // title
        // 8 columns: ATK, DEC, SPAD, 16L, 8L, 4L, 8R, 4R
        const int n = 8;
        const int colW = r.getWidth() / n;
        auto col = [&](int i) { return juce::Rectangle<int>(r.getX() + i * colW, r.getY(), colW, r.getHeight()); };

        if (auto* s = findSlider("str_attack")) layoutSlider(*s, col(0), false);
        if (auto* s = findSlider("str_decay"))  layoutSlider(*s, col(1), false);
        if (auto* b = findButton("str_tails"))
        {
            auto bArea = col(2).withTrimmedBottom(col(2).getHeight() / 2).reduced(0, 4);
            layoutButton(*b, bArea);
            b->nameLabel.setText("SPAD", juce::dontSendNotification);
        }
        // 16' 8' 4' left, 8' 4' right
        if (auto* s = findSlider("str_16l")) layoutSlider(*s, col(3), false);
        if (auto* s = findSlider("str_8l"))  layoutSlider(*s, col(4), false);
        if (auto* s = findSlider("str_4l"))  layoutSlider(*s, col(5), false);
        if (auto* s = findSlider("str_8r"))  layoutSlider(*s, col(6), false);
        if (auto* s = findSlider("str_4r"))  layoutSlider(*s, col(7), false);
    }

    // ---- ORGAN ----
    {
        auto r = organArea.reduced(4, 6);
        r.removeFromTop(20);
        const int n = 7;
        const int colW = r.getWidth() / n;
        auto col = [&](int i) { return juce::Rectangle<int>(r.getX() + i * colW, r.getY(), colW, r.getHeight()); };

        if (auto* s = findSlider("org_16l")) layoutSlider(*s, col(0), false);
        if (auto* s = findSlider("org_8l"))  layoutSlider(*s, col(1), false);
        if (auto* s = findSlider("org_4l"))  layoutSlider(*s, col(2), false);
        if (auto* s = findSlider("org_2l"))  layoutSlider(*s, col(3), false);
        if (auto* s = findSlider("org_8r"))  layoutSlider(*s, col(4), false);
        if (auto* s = findSlider("org_4r"))  layoutSlider(*s, col(5), false);
        if (auto* s = findSlider("org_2r"))  layoutSlider(*s, col(6), false);
    }

    // ---- SELECTOR (order as on panel: organ, string, brass) ----
    {
        auto r = selectorArea.reduced(4, 6);
        r.removeFromTop(20);
        const int rowH = r.getHeight() / 3;
        if (auto* b = findButton("sel_organ"))   { layoutButton(*b, r.removeFromTop(rowH).reduced(2, 4)); b->nameLabel.setText("ORGAN", juce::dontSendNotification); }
        if (auto* b = findButton("sel_strings")) { layoutButton(*b, r.removeFromTop(rowH).reduced(2, 4)); b->nameLabel.setText("STRING", juce::dontSendNotification); }
        if (auto* b = findButton("sel_winds"))   { layoutButton(*b, r.removeFromTop(rowH).reduced(2, 4)); b->nameLabel.setText("BRASS", juce::dontSendNotification); }
    }

    // ---- BRASS / WINDS ----
    {
        auto r = brassArea.reduced(4, 6);
        r.removeFromTop(20);
        // 17 items: VIB, 16L,8L,4L,8R,4R, SPD,DLY, A,D,S,R, MONO, ENV,MOD,CUT,ACC
        const int n = 17;
        const int colW = r.getWidth() / n;
        auto col = [&](int i) { return juce::Rectangle<int>(r.getX() + i * colW, r.getY(), colW, r.getHeight()); };

        if (auto* s = findSlider("wnd_vibrato"))    layoutSlider(*s, col(0), false);
        if (auto* s = findSlider("wnd_16l"))        layoutSlider(*s, col(1), false);
        if (auto* s = findSlider("wnd_8l"))         layoutSlider(*s, col(2), false);
        if (auto* s = findSlider("wnd_4l"))         layoutSlider(*s, col(3), false);
        if (auto* s = findSlider("wnd_8r"))         layoutSlider(*s, col(4), false);
        if (auto* s = findSlider("wnd_4r"))         layoutSlider(*s, col(5), false);

        if (auto* s = findSlider("wnd_speed"))       layoutSlider(*s, col(6), false);
        if (auto* s = findSlider("wnd_delay"))       layoutSlider(*s, col(7), false);

        if (auto* s = findSlider("wnd_attack"))      layoutSlider(*s, col(8), false);
        if (auto* s = findSlider("wnd_decay"))       layoutSlider(*s, col(9), false);
        if (auto* s = findSlider("wnd_sustain"))     layoutSlider(*s, col(10), false);
        if (auto* s = findSlider("wnd_release"))     layoutSlider(*s, col(11), false);

        if (auto* b = findButton("wnd_mono"))
        {
            auto bArea = col(12).withTrimmedBottom(col(12).getHeight() / 2).reduced(0, 4);
            layoutButton(*b, bArea);
            b->nameLabel.setText("MONO", juce::dontSendNotification);
        }

        if (auto* s = findSlider("wnd_env_amount")) layoutSlider(*s, col(13), false);
        if (auto* s = findSlider("wnd_mod_amount")) layoutSlider(*s, col(14), false);
        if (auto* s = findSlider("wnd_cutoff"))     layoutSlider(*s, col(15), false);
        if (auto* s = findSlider("wnd_accent"))     layoutSlider(*s, col(16), false);
    }

    // ---- Bottom: TRANSPOSER | KEYBOARD ----
    transposerArea = bottom.removeFromLeft(juce::jmax(280, (int)(bottom.getWidth() * 0.30f)));
    bottom.removeFromLeft(6);
    keyboardArea = bottom;

    // ---- TRANSPOSER ----
    {
        auto r = transposerArea.reduced(8, 6);
        r.removeFromTop(18); // title

        // Top knobs row: TUNE, TIME, INTERVAL, VOLUME
        auto knobsRow = r.removeFromTop(juce::jmax(90, (int)(r.getHeight() * 0.56f)));
        const int kw = knobsRow.getWidth() / 4;
        auto kcol = [&](int i) { return juce::Rectangle<int>(knobsRow.getX() + i * kw, knobsRow.getY(), kw, knobsRow.getHeight()); };

        if (auto* s = findSlider("trn_tune"))     { s->slider.setSliderStyle(juce::Slider::RotaryVerticalDrag); layoutSlider(*s, kcol(0), false); }
        if (auto* s = findSlider("trn_time"))     { s->slider.setSliderStyle(juce::Slider::RotaryVerticalDrag); layoutSlider(*s, kcol(1), false); }
        if (auto* s = findSlider("trn_interval")) { s->slider.setSliderStyle(juce::Slider::RotaryVerticalDrag); layoutSlider(*s, kcol(2), false); }
        if (auto* s = findSlider("trn_volume"))   { s->slider.setSliderStyle(juce::Slider::RotaryVerticalDrag); layoutSlider(*s, kcol(3), false); }

        r.removeFromTop(4);

        // Bottom row: OCT button + horizontal transposer slider
        auto bottomRow = r;
        auto octArea = bottomRow.removeFromLeft(64);
        if (auto* b = findButton("trn_octave"))
        {
            layoutButton(*b, octArea.reduced(2, 0));
            b->nameLabel.setText("OCT", juce::dontSendNotification);
        }

        bottomRow.removeFromLeft(6);
        if (auto* s = findSlider("trn_transposer"))
        {
            s->slider.setSliderStyle(juce::Slider::LinearHorizontal);
            layoutSlider(*s, bottomRow, true);
        }
    }

    // ---- KEYBOARD ----
    keyboard.setBounds(keyboardArea.reduced(4, 4));
}
void PluginEditor::drawSectionBox(juce::Graphics& g, juce::Rectangle<int> bounds,
                                  const juce::String& title, const juce::Colour& accent)
{
    auto r = bounds.toFloat();

    // Subtle panel fill (slightly lifted)
    g.setColour(juce::Colour(0xFF3A3935).withAlpha(0.35f));
    g.fillRoundedRectangle(r, 3.0f);

    // Fine colored line border
    g.setColour(accent.withAlpha(0.55f));
    g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1.0f);

    // Inner subtle line
    g.setColour(kGrooveDark.withAlpha(0.35f));
    g.drawRoundedRectangle(r.reduced(2.0f), 2.0f, 0.8f);

    // Title
    if (title.isNotEmpty())
    {
        auto titleArea = bounds.removeFromTop(18).translated(0, 3);
        g.setColour(accent.withAlpha(0.95f));
        g.setFont(lookAndFeel.makeMediumFont(11.5f));
        g.drawText(title, titleArea, juce::Justification::centred, false);
    }
}

void PluginEditor::paint(juce::Graphics& g)
{
    lookAndFeel.drawHardwarePanel(g, getLocalBounds());
    lookAndFeel.drawHeaderBar(g, juce::Rectangle<int>(0, 0, getWidth(), 42), "ELECTRONICA EM-25");

    // Section boxes (fine colored lines, as requested)
    drawSectionBox(g, powerArea,    "СЕТЬ",      kSelectorAccent);
    drawSectionBox(g, stringsArea,  "СТРИНГС",  kStringsAccent);
    drawSectionBox(g, organArea,    "ОРГАН",    kOrganAccent);
    drawSectionBox(g, selectorArea, "СЕЛЕКТОР", kSelectorAccent);
    drawSectionBox(g, brassArea,    "ДУХОВЫЕ",  kBrassAccent);
    drawSectionBox(g, transposerArea, "ТРАНСПОЗЕР", kTransAccent);

    // Group separator lines + labels
    auto drawVLine = [&](juce::Rectangle<int> area, int colIndex, int colCount, juce::Colour c)
    {
        auto r = area.reduced(4, 6);
        r.removeFromTop(20);
        const int colW = r.getWidth() / colCount;
        const int x = r.getX() + colIndex * colW;
        g.setColour(c.withAlpha(0.35f));
        g.drawVerticalLine(x, (float)r.getY() + 4.0f, (float)r.getBottom() - 6.0f);
    };

    g.setFont(lookAndFeel.makeRegularFont(9.0f));

    // STRINGS: [ATK DEC SPAD] | [16 8 4 L] | [8 4 R]
    {
        auto r = stringsArea.reduced(4, 6);
        r.removeFromTop(20);
        const int colW = r.getWidth() / 8;
        auto labelArea = [&](int start, int count) {
            return juce::Rectangle<int>(r.getX() + start * colW, r.getBottom() - 14, colW * count, 14);
        };
        drawVLine(stringsArea, 3, 8, kStringsAccent);
        drawVLine(stringsArea, 6, 8, kStringsAccent);
        g.setColour(kStringsAccent.withAlpha(0.60f));
        g.drawText("L", labelArea(3, 3), juce::Justification::centred, false);
        g.drawText("R", labelArea(6, 2), juce::Justification::centred, false);
    }

    // ORGAN: [16 8 4 2 L] | [8 4 2 R]
    {
        auto r = organArea.reduced(4, 6);
        r.removeFromTop(20);
        const int colW = r.getWidth() / 7;
        auto labelArea = [&](int start, int count) {
            return juce::Rectangle<int>(r.getX() + start * colW, r.getBottom() - 14, colW * count, 14);
        };
        drawVLine(organArea, 4, 7, kOrganAccent);
        g.setColour(kOrganAccent.withAlpha(0.60f));
        g.drawText("L", labelArea(0, 4), juce::Justification::centred, false);
        g.drawText("R", labelArea(4, 3), juce::Justification::centred, false);
    }

    // BRASS: [VIB] | [16 8 4 L | 8 4 R] | [SPD DLY] | [A D S R] | [MONO] | [ENV MOD CUT ACC]
    {
        auto r = brassArea.reduced(4, 6);
        r.removeFromTop(20);
        const int colW = r.getWidth() / 17;
        auto labelArea = [&](int start, int count) {
            return juce::Rectangle<int>(r.getX() + start * colW, r.getBottom() - 14, colW * count, 14);
        };
        drawVLine(brassArea, 1, 17, kBrassAccent);
        drawVLine(brassArea, 4, 17, kBrassAccent);
        drawVLine(brassArea, 6, 17, kBrassAccent);
        drawVLine(brassArea, 8, 17, kBrassAccent);
        drawVLine(brassArea, 12, 17, kBrassAccent);
        drawVLine(brassArea, 13, 17, kBrassAccent);
        g.setColour(kBrassAccent.withAlpha(0.60f));
        g.drawText("L", labelArea(1, 3), juce::Justification::centred, false);
        g.drawText("R", labelArea(4, 2), juce::Justification::centred, false);
        g.drawText("LFO", labelArea(6, 2), juce::Justification::centred, false);
        g.drawText("ADSR", labelArea(8, 4), juce::Justification::centred, false);
        g.drawText("FILTER", labelArea(13, 4), juce::Justification::centred, false);
    }

    // Name strip (between top and keyboard, like the real panel)
    {
        auto r = nameStripArea.toFloat();
        g.setColour(kGrooveDark.withAlpha(0.35f));
        g.fillRoundedRectangle(r, 2.0f);
        g.setColour(kSectionLine.withAlpha(0.25f));
        g.drawRoundedRectangle(r, 2.0f, 0.8f);

        g.setColour(kTextPrimary.withAlpha(0.92f));
        g.setFont(lookAndFeel.makeBoldFont(14.0f));
        g.drawText("ELEKTRONIKA  EM-25", nameStripArea.reduced(12, 0), juce::Justification::centredLeft, false);

        g.setColour(kTextMuted.withAlpha(0.85f));
        g.setFont(lookAndFeel.makeMediumFont(11.0f));
        g.drawText("SYNTHESIZER  STRINGS", nameStripArea.reduced(12, 0), juce::Justification::centredRight, false);
    }

    // Keyboard surround
    {
        auto r = keyboardArea.toFloat().expanded(1.0f);
        g.setColour(kGrooveDark.withAlpha(0.7f));
        g.drawRoundedRectangle(r, 2.0f, 1.0f);
    }

    // Fine separator line under top panel
    g.setColour(kGrooveLight.withAlpha(0.20f));
    g.drawHorizontalLine(nameStripArea.getY() - 2, (float)powerArea.getX(), (float)brassArea.getRight());
}
