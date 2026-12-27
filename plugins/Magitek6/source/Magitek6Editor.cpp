#include "Magitek6Editor.h"
#include "PluginProcessor.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace
{
constexpr int kEditorWidth = 1000;
constexpr int kEditorHeight = 612;
constexpr int kKeyFirstNote = 36;
constexpr int kKeyLastNote = 84;
constexpr int kKeyWhiteCount = 29; // C2..C6

// Native keyboard styled for the panel; events reach the audio thread only
// through the processor's lock-free SPSC queue (see handleNoteOn below).
class MagitekKeybed final : public juce::MidiKeyboardComponent
{
public:
    explicit MagitekKeybed(juce::MidiKeyboardState& state)
        : juce::MidiKeyboardComponent(state, juce::MidiKeyboardComponent::horizontalKeyboard)
    {
        setAvailableRange(kKeyFirstNote, kKeyLastNote);
        setLowestVisibleKey(48);
        setKeyWidth(952.0f / static_cast<float>(kKeyWhiteCount));
        setBlackNoteLengthProportion(0.62f);
        setBlackNoteWidthProportion(0.68f);
        setScrollButtonsVisible(false);
        setOctaveForMiddleC(4);
        setVelocity(1.0f, true);
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

protected:
    void drawWhiteNote(int, juce::Graphics& g, juce::Rectangle<float> area,
                       bool isDown, bool isOver, juce::Colour, juce::Colour) override
    {
        const auto kr = area.reduced(0.5f, 0.0f);
        const juce::Colour topCol = isDown ? juce::Colour(0xFFE8B04B)
                                  : isOver ? juce::Colour(0xFFFFFCF3)
                                           : juce::Colour(0xFFF4EFE2);
        const juce::Colour botCol = isDown ? juce::Colour(0xFFC98A2B)
                                           : juce::Colour(0xFFCFC8B4);
        juce::ColourGradient grad(topCol, kr.getCentreX(), kr.getY(),
                                  botCol, kr.getCentreX(), kr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(kr, 1.5f);
        g.setColour(juce::Colours::black.withAlpha(0.4f));
        g.drawRoundedRectangle(kr, 1.5f, 0.8f);
    }

    void drawBlackNote(int, juce::Graphics& g, juce::Rectangle<float> area,
                       bool isDown, bool isOver, juce::Colour) override
    {
        const auto kr = area.reduced(0.5f, 0.0f);
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillRoundedRectangle(area.translated(1.5f, 3.0f), 1.5f);
        const juce::Colour topCol = isDown ? juce::Colour(0xFFB37424)
                                  : isOver ? juce::Colour(0xFF4A4238)
                                           : juce::Colour(0xFF2A2521);
        juce::ColourGradient grad(topCol, kr.getCentreX(), kr.getY(),
                                  juce::Colour(0xFF14110F), kr.getCentreX(), kr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(kr, 1.5f);
        g.setColour(juce::Colours::white.withAlpha(0.25f));
        g.drawHorizontalLine(static_cast<int>(kr.getY()) + 1, kr.getX() + 1.0f, kr.getRight() - 1.0f);
    }
};

// FFVI SNES-era menu window: blue vertical gradient, rounded white double
// frame, grey bevel, white shadowed title. All vector-drawn, no game assets.
void drawFFWindow(juce::Graphics& g, juce::Rectangle<int> rect, const juce::String& title)
{
    juce::ColourGradient grad(juce::Colour(0xFF4A74D8), static_cast<float>(rect.getX()), static_cast<float>(rect.getY()),
                              juce::Colour(0xFF14265C), static_cast<float>(rect.getX()), static_cast<float>(rect.getBottom()), false);
    grad.addColour(0.45, juce::Colour(0xFF24479C));
    g.setGradientFill(grad);
    g.fillRoundedRectangle(rect.toFloat(), 10.0f);

    g.setColour(juce::Colours::white.withAlpha(0.95f));
    g.drawRoundedRectangle(rect.reduced(1).toFloat(), 10.0f, 2.0f);
    g.setColour(juce::Colours::white.withAlpha(0.35f));
    g.drawRoundedRectangle(rect.reduced(4).toFloat(), 8.0f, 1.0f);

    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.drawHorizontalLine(rect.getBottom() - 2, static_cast<float>(rect.getX() + 12),
                         static_cast<float>(rect.getRight() - 12));

    if (title.isNotEmpty())
    {
        const auto titleRect = juce::Rectangle<int>(rect.getX() + 14, rect.getY() + 7, rect.getWidth() - 28, 18);
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.setFont(juce::Font(juce::FontOptions().withHeight(12.5f).withStyle("Bold")));
        g.drawText(title, titleRect.translated(1, 1), juce::Justification::centredLeft, false);
        g.setColour(juce::Colours::white);
        g.drawText(title, titleRect, juce::Justification::centredLeft, false);

        // Four-point esper sparkle at the title's trailing edge.
        const float cx = static_cast<float>(rect.getRight() - 22);
        const float cy = static_cast<float>(rect.getY() + 16);
        const float r = 5.0f;
        juce::Path star;
        star.startNewSubPath(cx, cy - r);
        star.lineTo(cx + r * 0.22f, cy - r * 0.22f);
        star.lineTo(cx + r, cy);
        star.lineTo(cx + r * 0.22f, cy + r * 0.22f);
        star.lineTo(cx, cy + r);
        star.lineTo(cx - r * 0.22f, cy + r * 0.22f);
        star.lineTo(cx - r, cy);
        star.lineTo(cx - r * 0.22f, cy - r * 0.22f);
        star.closeSubPath();
        g.setColour(juce::Colour(0xFFFFD76A));
        g.fillPath(star);
    }
}

void drawShadowText(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> rect,
                    juce::Justification justification, float size)
{
    g.setFont(juce::Font(juce::FontOptions().withHeight(size).withStyle("Bold")));
    g.setColour(juce::Colours::black.withAlpha(0.6f));
    g.drawText(text, rect.translated(1.5f, 1.5f), justification, false);
    g.setColour(juce::Colours::white);
    g.drawText(text, rect, justification, false);
}

// Classic pointer cursor, as in the FFVI menus.
void drawCursor(juce::Graphics& g, float x, float y)
{
    juce::Path p;
    p.startNewSubPath(x, y);
    p.lineTo(x, y + 15.0f);
    p.lineTo(x + 4.5f, y + 11.0f);
    p.lineTo(x + 7.5f, y + 17.0f);
    p.lineTo(x + 10.5f, y + 15.5f);
    p.lineTo(x + 7.5f, y + 10.0f);
    p.lineTo(x + 13.0f, y + 10.0f);
    p.closeSubPath();
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillPath(p, juce::AffineTransform::translation(1.0f, 1.0f));
    g.setColour(juce::Colours::white);
    g.fillPath(p);
}
} // namespace

Magitek6Editor::Magitek6Editor(PluginProcessor& processorToUse)
    : BasePluginEditor(processorToUse, CustomPanel{}), synth(processorToUse)
{
    using Knob = HardwareLookAndFeel::Knob;

    auto knob = [this](const char* id, const char* label, juce::Rectangle<int> bounds,
                       Knob style = Knob::Standard)
    {
        if (auto* p = findParam(id))
            placeControl(*p, label, bounds, style, nullptr, false);
    };

    // Oscillator window (12,52,340,248): 4 x 2 grid.
    knob("wave_a",      "WAVE A",  { 24, 92, 82, 98 });
    knob("wave_b",      "WAVE B",  { 106, 92, 82, 98 });
    knob("level_a",     "LEVEL A", { 188, 92, 82, 98 });
    knob("level_b",     "LEVEL B", { 270, 92, 82, 98 });
    knob("osc_b_oct",   "B OCT",   { 24, 196, 82, 98 });
    knob("detune",      "DETUNE",  { 106, 196, 82, 98 });
    knob("pulse_width", "PULSE",   { 188, 196, 82, 98 });
    knob("crush",       "CRUSH",   { 270, 196, 82, 98 });

    // Filter window (364,52,256,248): 3 + 2 grid.
    knob("cutoff",     "CUTOFF",  { 376, 92, 80, 98 }, Knob::FlutedSilver);
    knob("resonance",  "RESO",    { 458, 92, 80, 98 });
    knob("env_amt",    "ENV AMT", { 540, 92, 80, 98 });
    knob("key_follow", "KEY",     { 376, 196, 80, 98 });
    knob("drive",      "DRIVE",   { 458, 196, 80, 98 });

    // Envelope window (632,52,356,248): CRT curve on top, ADSR row below.
    knob("attack",  "ATTACK",  { 640, 176, 80, 110 }, Knob::PointerIvory);
    knob("decay",   "DECAY",   { 728, 176, 80, 110 }, Knob::PointerIvory);
    knob("sustain", "SUSTAIN", { 816, 176, 80, 110 }, Knob::PointerIvory);
    knob("release", "RELEASE", { 904, 176, 80, 110 }, Knob::PointerIvory);

    // LFO window (12,312,340,188): five mini knobs in a row.
    knob("lfo_wave",   "WAVE",  { 24, 356, 62, 104 });
    knob("lfo_rate",   "RATE",  { 90, 356, 62, 104 });
    knob("lfo_pitch",  "PITCH", { 156, 356, 62, 104 });
    knob("lfo_filter", "FLT",   { 222, 356, 62, 104 });
    knob("lfo_amp",    "AMP",   { 288, 356, 62, 104 });

    // SPC Echo window (364,312,256,188): four mini knobs.
    knob("echo_time",     "TIME",   { 372, 356, 58, 104 });
    knob("echo_feedback", "FBACK",  { 434, 356, 58, 104 });
    knob("echo_level",    "LEVEL",  { 496, 356, 58, 104 });
    knob("echo_tone",     "TONE",   { 558, 356, 58, 104 });

    // Master window (632,312,356,188): seven mini knobs.
    knob("volume",     "VOL",    { 644, 356, 46, 104 }, Knob::FlutedSilver);
    knob("tune",       "TUNE",   { 692, 356, 46, 104 });
    knob("glide",      "GLIDE",  { 740, 356, 46, 104 });
    knob("bend_range", "BEND",   { 788, 356, 46, 104 });
    knob("polyphony",  "VOICES", { 836, 356, 46, 104 });
    knob("voice_mode", "MODE",   { 884, 356, 46, 104 });
    knob("spread",     "SPREAD", { 932, 356, 46, 104 });

    keyboardState.addListener(this);
    keyboardComponent = std::make_unique<MagitekKeybed>(keyboardState);
    addAndMakeVisible(*keyboardComponent);
    keyboardComponent->setBounds(24, 524, 952, 68);

    setSize(kEditorWidth, kEditorHeight);
}

Magitek6Editor::~Magitek6Editor()
{
    keyboardState.removeListener(this);
    keyboardComponent.reset();
    setLookAndFeel(nullptr);
}

juce::AudioProcessorParameter* Magitek6Editor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;
    return nullptr;
}

void Magitek6Editor::handleNoteOn(juce::MidiKeyboardState*, int, int midiNoteNumber, float velocity)
{
    synth.enqueueKeyboardNote(midiNoteNumber, velocity, true);
}

void Magitek6Editor::handleNoteOff(juce::MidiKeyboardState*, int, int midiNoteNumber, float)
{
    synth.enqueueKeyboardNote(midiNoteNumber, 0.0f, false);
}

void Magitek6Editor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    // Deep-navy backdrop behind the blue menu windows.
    juce::ColourGradient bg(juce::Colour(0xFF101E4A), 0.0f, 0.0f,
                            juce::Colour(0xFF05091C), 0.0f, static_cast<float>(getHeight()), false);
    g.setGradientFill(bg);
    g.fillAll();

    // Header title, left of the shared preset bar.
    drawShadowText(g, "M A G I T E K - 6", { 18, 8, 300, 28 }, juce::Justification::centredLeft, 17.0f);
    drawCursor(g, 216.0f, 14.0f);
    g.setFont(hardware().makeMediumFont(11.0f));
    g.setColour(juce::Colour(0xFF9DB4E8));
    g.drawText("SPC-700 TRIBUTE SYNTH", juce::Rectangle<int> { 660, 13, 322, 18 }, juce::Justification::centredRight, false);

    drawFFWindow(g, { 12, 52, 340, 248 }, "OSCILLATOR");
    drawFFWindow(g, { 364, 52, 256, 248 }, "FILTER");
    drawFFWindow(g, { 632, 52, 356, 248 }, "ENVELOPE");
    drawFFWindow(g, { 12, 312, 340, 188 }, "LFO");
    drawFFWindow(g, { 364, 312, 256, 188 }, "SPC ECHO");
    drawFFWindow(g, { 632, 312, 356, 188 }, "MASTER");
    drawFFWindow(g, { 12, 512, 976, 92 }, "KEYS");

    // Live ADSR curve from the shared hardware CRT display.
    auto norm = [this](const char* id)
    {
        auto* p = findParam(id);
        return p != nullptr ? p->getValue() : 0.0f;
    };
    HardwareLookAndFeel::ADSR env;
    env.attack = norm("attack");
    env.decay = norm("decay");
    env.sustain = norm("sustain");
    env.release = norm("release");
    hardware().drawADSRDisplay(g, { 648.0f, 90.0f, 324.0f, 70.0f }, env);

    // Output peak cell: dark recess with an amber bar (0..1 linear peak).
    {
        const auto cell = juce::Rectangle<float> { 796.0f, 320.0f, 180.0f, 30.0f };
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.fillRoundedRectangle(cell, 4.0f);
        g.setColour(juce::Colour(0xFF14100A));
        g.fillRoundedRectangle(cell.reduced(2.0f), 3.0f);
        const float level = juce::jlimit(0.0f, 1.0f, synth.meterLevel());
        const auto bar = juce::Rectangle<float>(cell.getX() + 34.0f, cell.getCentreY() - 4.0f,
                                               (cell.getWidth() - 42.0f) * level, 8.0f);
        g.setColour(level > 0.85f ? juce::Colour(0xFFE44C35) : juce::Colour(0xFFD9953B));
        if (bar.getWidth() > 0.0f)
            g.fillRoundedRectangle(bar, 2.0f);
        g.setFont(hardware().makeBoldFont(10.0f));
        g.setColour(juce::Colour(0xFFD9D4C8));
        g.drawText("OUT", juce::Rectangle<int> { static_cast<int>(cell.getX()) + 6, static_cast<int>(cell.getY()),
                                                 26, static_cast<int>(cell.getHeight()) },
                   juce::Justification::centredLeft, false);
    }
}

void Magitek6Editor::resized()
{
    BasePluginEditor::resized();
}

void Magitek6Editor::refreshMeters()
{
    repaint({ 796, 320, 180, 30 });
    repaint({ 648, 90, 324, 70 });
}
