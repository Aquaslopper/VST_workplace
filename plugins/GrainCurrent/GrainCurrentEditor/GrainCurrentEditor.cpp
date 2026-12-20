#include "../source/PluginProcessor.h"
#include "HardwareLookAndFeel.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace
{
using P = GrainCurrentProcessor;
const juce::Colour ink {0xffeee6d4}, muted {0xffb2b3aa}, teal {0xff81d3bc}, amber {0xffffbc72},
                   frame {0xff111817}, plate {0xff202a28}, edge {0xff43514c};

struct ControlCell final : juce::Component
{
    ControlCell(juce::RangedAudioParameter& p, juce::Slider::SliderStyle style)
    {
        label.setText(p.getName(32), juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, ink);
        label.setJustificationType(juce::Justification::centred);
        label.setFont(juce::FontOptions(13.0f));
        addAndMakeVisible(label);
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(&p))
        {
            combo.addItemList(choice->choices, 1);
            combo.setTitle(label.getText());
            addAndMakeVisible(combo);
            select = std::make_unique<juce::ComboBoxParameterAttachment>(p, combo, nullptr);
        }
        else
        {
            slider.setSliderStyle(style);
            slider.setTextBoxStyle(style == juce::Slider::LinearHorizontal ? juce::Slider::TextBoxRight
                                                                          : juce::Slider::TextBoxBelow,
                                   false, style == juce::Slider::LinearHorizontal ? 66 : 62, 19);
            slider.setTitle(label.getText());
            slider.setColour(juce::Slider::textBoxTextColourId, ink);
            slider.setColour(juce::Slider::textBoxOutlineColourId, edge);
            slider.setColour(juce::Slider::textBoxBackgroundColourId, frame);
            addAndMakeVisible(slider);
            adjust = std::make_unique<juce::SliderParameterAttachment>(p, slider, nullptr);
        }
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(2, 0);
        label.setBounds(area.removeFromTop(19));
        if (select) combo.setBounds(area.withSizeKeepingCentre(area.getWidth() - 4, juce::jmin(27, area.getHeight())));
        else
        {
            const auto horizontal = slider.getSliderStyle() == juce::Slider::LinearHorizontal;
            slider.setTextBoxStyle(horizontal ? juce::Slider::TextBoxRight : juce::Slider::TextBoxBelow,
                                   false, juce::jmin(horizontal ? 66 : 62, area.getWidth()), 19);
            slider.setBounds(area);
        }
    }
    juce::Label label;
    juce::Slider slider;
    juce::ComboBox combo;
    std::unique_ptr<juce::SliderParameterAttachment> adjust;
    std::unique_ptr<juce::ComboBoxParameterAttachment> select;
};

class GrainCurrentEditor final : public juce::AudioProcessorEditor, private juce::Timer,
                                 private juce::MidiKeyboardState::Listener
{
public:
    explicit GrainCurrentEditor(P& p) : AudioProcessorEditor(p), processor(p)
    {
        setLookAndFeel(&hardware);
        setOpaque(true);
        for (int i = 0; i < P::count; ++i)
        {
            auto style = juce::Slider::RotaryHorizontalVerticalDrag;
            if (i == P::oscA + P::index || i == P::oscB + P::index) style = juce::Slider::LinearHorizontal;
            if ((i >= P::oscA + P::attack && i <= P::oscA + P::release)
                || (i >= P::oscB + P::attack && i <= P::oscB + P::release)
                || (i >= P::envAttack && i <= P::envRelease)) style = juce::Slider::LinearVertical;
            cells[i] = std::make_unique<ControlCell>(p.parameter(i), style);
            addAndMakeVisible(*cells[i]);
        }
        keys.setAvailableRange(36, 84);
        keys.setLowestVisibleKey(36);
        keys.setOctaveForMiddleC(4);
        keys.setColour(juce::MidiKeyboardComponent::whiteNoteColourId, ink);
        keys.setColour(juce::MidiKeyboardComponent::blackNoteColourId, frame);
        keys.setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, teal.withAlpha(0.7f));
        addAndMakeVisible(keys);
        keyState.addListener(this);
        addAndMakeVisible(meter);
        addAndMakeVisible(voiceReadout);
        addAndMakeVisible(routeReadout);
        routeReadout.setColour(juce::Label::textColourId, amber);
        routeReadout.setFont(juce::FontOptions(11.0f));
        routeReadout.setJustificationType(juce::Justification::centredLeft);
        voiceReadout.setColour(juce::Label::textColourId, muted);
        voiceReadout.setJustificationType(juce::Justification::centredRight);
        meter.setPercentageDisplay(false);
        meter.setColour(juce::ProgressBar::backgroundColourId, frame);
        meter.setColour(juce::ProgressBar::foregroundColourId, teal);
        setResizable(true, true);
        setResizeLimits(1110, 710, 1840, 1050);
        setSize(1220, 755);
        startTimerHz(30);
    }
    ~GrainCurrentEditor() override
    {
        stopTimer();
        keyState.allNotesOff(1);
        keyState.removeListener(this);
        setLookAndFeel(nullptr);
    }
    void resized() override
    {
        auto area = getLocalBounds().reduced(19, 13);
        auto header = area.removeFromTop(66);
        auto outputBlock = header.removeFromRight(175);
        meter.setBounds(outputBlock.reduced(0, 24));
        voiceReadout.setBounds(outputBlock.removeFromBottom(20));
        row(header.removeFromRight(112).reduced(4, 7), {P::polyphony});
        auto footer = area.removeFromBottom(69);
        keys.setBounds(footer.withTrimmedTop(13));
        keys.setKeyWidth(static_cast<float>(keys.getWidth()) / 29.0f);
        area.removeFromTop(8);
        auto sources = area.removeFromLeft(area.getWidth() * 42 / 100);
        area.removeFromLeft(9);
        auto mods = area.removeFromLeft(area.getWidth() * 39 / 100);
        area.removeFromLeft(9);
        const auto stack = [](juce::Rectangle<int> a, int gap)
        {
            auto top = a.removeFromTop((a.getHeight() - gap) / 2);
            return std::array{ top, a.withTrimmedTop(gap) };
        };
        const auto sourcePanels = stack(sources, 8);
        const auto modPanels = stack(mods, 8);
        auto filterPanels = stack(area, 8);
        panels = {sourcePanels[0], sourcePanels[1], modPanels[0], modPanels[1], filterPanels[0], filterPanels[1]};
        for (int lane = 0; lane < 2; ++lane)
        {
            const auto i = lane * P::grainCount;
            auto body = inset(sourcePanels[lane]);
            auto audio = body.removeFromLeft(body.getWidth() * 56 / 100);
            body.removeFromLeft(8);
            row(audio.removeFromTop(49), {i + P::table, i + P::level});
            row(audio.removeFromTop(45), {i + P::index});
            row(audio, {i + P::motion, i + P::shift, i + P::tune});
            row(body, {i + P::attack, i + P::decay, i + P::sustain, i + P::release});
            const auto m = P::modA + lane * P::modCount;
            auto modulation = inset(modPanels[lane]);
            row(modulation.removeFromTop(47), {m + P::curve, m + P::target});
            row(modulation.removeFromTop(47), {m + P::clock, m + P::run});
            row(modulation.removeFromTop(modulation.getHeight() / 2), {m + P::rate, m + P::first});
            row(modulation, {m + P::second, m + P::third, lane ? P::crossDepth : P::wheelDepth});
        }
        auto tone = inset(filterPanels[0]);
        row(tone.removeFromTop(tone.getHeight() / 2), {P::filterA + P::mode, P::filterA + P::cutoff, P::filterA + P::resonance});
        row(tone, {P::filterB + P::mode, P::filterB + P::cutoff, P::filterB + P::resonance});
        routeReadout.setBounds(filterPanels[1].withTrimmedTop(23).withHeight(16).reduced(15, 0));
        auto mix = inset(filterPanels[1]);
        row(mix.removeFromTop(47), {P::route, P::shapeMode});
        row(mix.removeFromTop(71), {P::drive, P::width, P::output});
        row(mix, {P::envAttack, P::envDecay, P::envSustain, P::envRelease, P::envAmount});
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(frame);
        g.setColour(teal);
        g.fillRect(20, 17, 4, 52);
        g.setColour(ink);
        g.setFont(juce::FontOptions(32.0f, juce::Font::bold));
        g.drawText("GRAIN CURRENT", 34, 11, 430, 42, juce::Justification::centredLeft);
        g.setColour(muted);
        g.setFont(juce::FontOptions(12.0f));
        g.drawText("DUAL SCAN SYNTHESIZER", 36, 51, 410, 18, juce::Justification::centredLeft);
        g.drawText("OUTPUT PEAK", getWidth() - 194, 13, 175, 20, juce::Justification::centredLeft);
        const std::array titles {"01  /  GRAIN A", "02  /  GRAIN B", "03  /  MOD A", "04  /  MOD B", "05  /  FILTER A + B", "06  /  ROUTE + FILTER ENV"};
        const std::array subtitles {"SPECTRAL SCAN  /  AMP A", "SPECTRAL SCAN  /  AMP B", "PITCH  /  INDEX  /  SHIFT",
                                    "MOTION  /  LEVEL  /  FILTER", "A TOP  /  B BOTTOM", ""};
        for (size_t i = 0; i < panels.size(); ++i)
        {
            const auto panel = panels[i];
            const auto accent = i == 1 || i == 3 ? amber : teal;
            g.setColour(plate);
            g.fillRoundedRectangle(panel.toFloat(), 5.0f);
            g.setColour(edge);
            g.drawRoundedRectangle(panel.toFloat().reduced(0.5f), 5.0f, 1.0f);
            g.setColour(accent);
            g.fillRect(panel.getX() + 8, panel.getY() + 10, 3, 22);
            g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
            g.drawText(titles[i], panel.withTrimmedLeft(18).withHeight(27), juce::Justification::centredLeft);
            g.setColour(muted);
            g.setFont(juce::FontOptions(10.0f));
            g.drawText(subtitles[i], panel.withTrimmedLeft(18).withTrimmedTop(25).withHeight(13), juce::Justification::centredLeft);
            g.setColour(edge);
            g.drawHorizontalLine(panel.getY() + 42, static_cast<float>(panel.getX() + 8), static_cast<float>(panel.getRight() - 8));
        }
    }
private:
    static juce::Rectangle<int> inset(juce::Rectangle<int> r) { return r.reduced(8, 5).withTrimmedTop(42); }
    void row(juce::Rectangle<int> area, std::initializer_list<int> ids)
    {
        auto remaining = static_cast<int>(ids.size());
        for (auto i : ids) cells[i]->setBounds(area.removeFromLeft(area.getWidth() / remaining--));
    }
    void timerCallback() override
    {
        const auto dB = juce::Decibels::gainToDecibels(processor.getPeak(), -60.0f);
        meterValue = juce::jlimit(0.0, 1.0, (dB + 60.0) / 60.0);
        meter.setTextToDisplay(juce::String(dB, 1) + " dB");
        const auto& routing = static_cast<const juce::AudioParameterChoice&>(processor.parameter(P::route));
        constexpr std::array paths {"A/B > SHAPE > A/B FILTER", "B FILTER + A > SHAPE > A FILTER",
            "A FILTER + B > SHAPE > B FILTER", "A + B > DIRECT OUT", "A + B > SHAPE > A FILTER", "A + B > B FILTER",
            "A > SHAPE  /  B > DIRECT OUT", "A > SHAPE  /  B > B FILTER"};
        routeReadout.setText(juce::String::fromUTF8(paths[static_cast<size_t>(routing.getIndex())]), juce::dontSendNotification);
        voiceReadout.setText(juce::String(processor.getActiveVoices()) + " active", juce::dontSendNotification);
    }
    void handleNoteOn(juce::MidiKeyboardState*, int, int key, float velocity) override { processor.audition(key, velocity); }
    void handleNoteOff(juce::MidiKeyboardState*, int, int key, float) override { processor.audition(key, 0); }
    P& processor;
    HardwareLookAndFeel hardware;
    std::array<std::unique_ptr<ControlCell>, P::count> cells;
    std::array<juce::Rectangle<int>, 6> panels;
    juce::MidiKeyboardState keyState;
    juce::MidiKeyboardComponent keys {keyState, juce::MidiKeyboardComponent::horizontalKeyboard};
    double meterValue = 0;
    juce::ProgressBar meter {meterValue};
    juce::Label voiceReadout, routeReadout;
};
}

juce::AudioProcessorEditor* GrainCurrentProcessor::createEditor() { return new GrainCurrentEditor(*this); }
