#pragma once

#include "PluginProcessor.h"
#include "HardwareLookAndFeel.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <vector>


// EM-25 front panel, laid out like the hardware photo:
//
//   [СЕТЬ][ СТРИНГС ][ ОРГАН ][СЕЛЕКТОР][ ДУХОВЫЕ ................ ]
//   ЭЛЕКТРОНИКА ЭМ-25 ────────────────────────── СИНТЕЗАТОР-СТРИНГС
//   [ТРАНСПОЗЕР]  [ 49 white keys C2..C6, playable ]
//
// Painting materials (brushed panel, knob, fader groove/cap) come from the
// shared HardwareLookAndFeel; every control is attached to the same parameter
// the DSP reads. Nothing outside this plugin is modified.
class PluginEditor final : public juce::AudioProcessorEditor,
                           private juce::AudioProcessorParameter::Listener,
                           private juce::Timer
{
public:
    explicit PluginEditor(PluginProcessor& processor);
    ~PluginEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    juce::Font legendFont(float height, bool bold = false) const;

    void parameterValueChanged(int parameterIndex, float newValue) override;
    void parameterGestureChanged(int, bool) override {}
    void timerCallback() override;

    juce::RangedAudioParameter* paramFor(const juce::String& paramId) const;
    bool paramIsOn(const char* paramId) const;
    static const char* wndLabel(const char* paramId);

    // One silkscreened caption. `rotated` captions read bottom-to-top above a
    // fader, the way the dense ДУХОВЫЕ groups are printed on the real panel.
    struct Caption
    {
        juce::Rectangle<int> rect;
        juce::String text;
        bool rotated = false;
        float height = 10.0f;
        bool bold = false;
        juce::Justification just = juce::Justification::centred;
    };
    void addCaption(juce::Rectangle<int> rect, juce::String text, bool rotated,
                    float height, juce::Justification just = juce::Justification::centred,
                    bool bold = false);
    juce::Rectangle<int> sectionRect(int index) const;

    enum class Role { knob, fader, button, toggle };
    struct Control
    {
        juce::Component* comp = nullptr;
        Role role = Role::knob;
        juce::String id;
        int col = 0;      // knob: grid column
        int row = 0;      // fader: row inside its section
        juce::Colour lamp {};
        juce::Colour body {};
    };

    void addSlider(const juce::String& id, Role role);
    void addButton(const juce::String& id, Role role, juce::Colour lamp, juce::Colour body);

    // A panel switch: recessed bakelite body, and a lamp that lights when the
    // parameter is on. The shared LookAndFeel only styles faders and knobs, so
    // the plugin draws its own switches rather than shipping default V2 blocks.
    class Switch final : public juce::Button
    {
    public:
        Switch(juce::Colour lampColour, juce::Colour bodyColour)
            : juce::Button({}), lamp(lampColour), body(bodyColour)
        {
            setClickingTogglesState(true);
        }

        void paintButton(juce::Graphics& g, bool isMouseOver, bool isButtonDown) override
        {
            auto r = getLocalBounds().toFloat().reduced(0.5f);
            const float corner = juce::jmin(3.0f, r.getHeight() * 0.18f);

            // body: dark bakelite with a soft vertical falloff
            juce::ColourGradient grad(body.brighter(0.10f), r.getX(), r.getY(),
                                      body.darker(0.45f), r.getX(), r.getBottom(), false);
            g.setGradientFill(grad);
            g.fillRoundedRectangle(r, corner);

            g.setColour(juce::Colours::black.withAlpha(0.55f));
            g.drawRoundedRectangle(r, corner, 1.0f);
            g.setColour(juce::Colours::white.withAlpha(0.10f));
            g.drawRoundedRectangle(r.translated(0.0f, 1.0f), corner, 1.0f);

            // the lamp: recessed when off, warm glow when on
            auto lampR = r.reduced(r.getWidth() * 0.26f, r.getHeight() * 0.26f);
            const bool on = getToggleState();
            if (on)
            {
                g.setColour(lamp.withAlpha(0.28f));
                g.fillRoundedRectangle(lampR.expanded(r.getWidth() * 0.16f), corner);
            }
            g.setColour(on ? lamp : lamp.withMultipliedBrightness(0.16f).withSaturation(0.25f));
            g.fillRoundedRectangle(lampR, juce::jmin(2.5f, lampR.getHeight() * 0.3f));

            if (on)
            {
                g.setColour(juce::Colours::white.withAlpha(0.55f));
                g.fillRoundedRectangle(lampR.reduced(lampR.getWidth() * 0.30f,
                                                     lampR.getHeight() * 0.34f),
                                       juce::jmin(2.0f, lampR.getHeight() * 0.2f));
            }

            if (isMouseOver || isButtonDown)
            {
                g.setColour(juce::Colours::white.withAlpha(isButtonDown ? 0.16f : 0.08f));
                g.fillRoundedRectangle(r, corner);
            }
        }

    private:
        juce::Colour lamp, body;
    };

    // Playable 49-key keyboard wired into the processor's MidiKeyboardState.
    class Keyboard final : public juce::Component
    {
    public:
        explicit Keyboard(PluginProcessor& p);

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        bool keyPressed(const juce::KeyPress& key) override;
        bool keyStateChanged(bool isKeyDown) override;
        void focusLost(FocusChangeType) override;

    private:
        void releaseTyped();
        static bool isBlack(int note);
        static int whiteIndex(int note);   // index among white keys, -1 for black
        int whiteWidth() const;
        int bedOffset() const;
        juce::Rectangle<int> whiteRect(int whiteIdx) const;
        juce::Rectangle<int> blackRect(int whiteIdxBefore) const;
        int hitTest(juce::Point<int> pos) const;
        void allOff();

        juce::MidiKeyboardState& state;
        int mouseNote = -1;
        std::array<bool, 128> typed {};
    };

    // ТРАНСПОЗЕР lever: springs back to centre on release, like the hardware.
    class Lever final : public juce::Slider
    {
    public:
        Lever()
            : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox)
        {
            setRange(-12.0, 12.0, 1.0);
            setValue(0.0, juce::dontSendNotification);
        }

        void mouseUp(const juce::MouseEvent& e) override
        {
            juce::Slider::mouseUp(e);
            setValue(0.0, juce::sendNotificationSync);
        }
    };

    HardwareLookAndFeel lookAndFeel;
    PluginProcessor& processor;

    std::vector<Control> controls;
    std::vector<std::unique_ptr<juce::Component>> owned;
    std::vector<std::unique_ptr<juce::SliderParameterAttachment>> sliderAttachments;
    std::vector<std::unique_ptr<juce::ButtonParameterAttachment>> buttonAttachments;
    std::vector<juce::AudioProcessorParameter*> listened;

    juce::Typeface::Ptr legendRegular;
    juce::Typeface::Ptr legendBold;
    Lever* lever = nullptr;
    Keyboard* keyboard = nullptr;
    juce::Rectangle<int> panelArea;
    juce::Rectangle<int> transposerArea;
    std::array<juce::Rectangle<int>, 5> sectionFrames {};
    std::vector<Caption> captions;   // rebuilt in resized(), drawn in paint()
    bool lampWasLit = false;
    std::vector<juce::Rectangle<int>> dividers;   // printed split lines, from resized()

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginEditor)
};
