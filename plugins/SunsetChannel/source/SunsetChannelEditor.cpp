#include "SunsetChannelEditor.h"
#include "SunsetChannelAssets.h"
#include <cmath>

namespace
{
// Editor geometry (1520x880): the TV sprite is drawn 800 px tall at (14, 56);
// glass/LCD coordinates were measured from the sprite in
// plugins/SunsetChannel/assets/build_assets.py.
constexpr int tvX = 14, tvY = 56;
constexpr int glassX = 139, glassY = 124, glassW = 680, glassH = 593;
constexpr int lcdX = 931, lcdY = 127, lcdW = 168, lcdH = 64;
constexpr int bugX = 600, bugY = 628, bugW = 200, bugH = 62;

const juce::Colour amber { 0xFFFFB432 };
const juce::Colour cream { 0xFFEFEAD9 };
const juce::Colour creamMuted { 0xFFB8B0A0 };
const juce::Colour lcdAmber { 0xFFFFAE34 };
} // namespace

SunsetLookAndFeel::SunsetLookAndFeel(HardwareLookAndFeel& hardwareToUse)
    : hardware(hardwareToUse),
      knob(juce::ImageCache::getFromMemory(SunsetChannelAssets::knob_face_128_png,
                                               SunsetChannelAssets::knob_face_128_pngSize))
{
}

void SunsetLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                         float sliderPosProportional, float rotaryStartAngle,
                                         float rotaryEndAngle, juce::Slider&)
{
    const auto bounds = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                               static_cast<float>(width), static_cast<float>(height));
    const float side = juce::jmin(bounds.getWidth(), bounds.getHeight());
    const auto box = bounds.withSizeKeepingCentre(side, side);
    if (knob.isValid())
        g.drawImage(knob, box); // JUCE 8: drawImage(image, Rectangle<float>) — whole image, default placement

    const auto centre = box.getCentre();
    const float angle = rotaryStartAngle + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);
    const float sinA = std::sin(angle), cosA = -std::cos(angle);
    const float radius = side * 0.5f;
    g.setColour(juce::Colour(0xFF5A4632));
    g.drawLine({ centre.getX() + radius * 0.28f * sinA, centre.getY() + radius * 0.28f * cosA,
                 centre.getX() + radius * 0.74f * sinA, centre.getY() + radius * 0.74f * cosA }, 3.5f);
}

juce::Font SunsetLookAndFeel::getPopupMenuFont() { return hardware.getPopupMenuFont(); }

void SunsetLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    hardware.drawPopupMenuBackground(g, width, height);
}

void SunsetLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator,
                                          bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                                          const juce::String& text, const juce::String& shortcutKeyText,
                                          const juce::Drawable* icon, const juce::Colour* textColour)
{
    hardware.drawPopupMenuItem(g, area, isSeparator, isActive, isHighlighted, isTicked,
                               hasSubMenu, text, shortcutKeyText, icon, textColour);
}

PluginProcessor::Editor::Editor(PluginProcessor& owner)
    : BasePluginEditor(owner, CustomPanel {}),
      sunsetLaf(hardware()),
      keyboard(keyState, juce::MidiKeyboardComponent::horizontalKeyboard),
      scope(2),
      fx(owner)
{
    setSize(1520, 880);
    setLookAndFeel(&sunsetLaf);

    tvSprite = scaled(juce::ImageCache::getFromMemory(SunsetChannelAssets::tv_sprite_png,
                                                          SunsetChannelAssets::tv_sprite_pngSize), 1136, 800);
    screenPixel = scaled(juce::ImageCache::getFromMemory(SunsetChannelAssets::screen_pixel_png,
                                                             SunsetChannelAssets::screen_pixel_pngSize), glassW, glassH);

    keyboard.setAvailableRange(48, 84);
    keyboard.setScrollButtonsVisible(false);
    keyboard.setOctaveForMiddleC(4);
    keyboard.setKeyPressBaseOctave(4);
    keyboard.setColour(juce::MidiKeyboardComponent::whiteNoteColourId, juce::Colour(0xFFF2EEE0));
    keyboard.setColour(juce::MidiKeyboardComponent::blackNoteColourId, juce::Colour(0xFF1B1916));
    keyboard.setColour(juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, juce::Colour(0x30FFB432));
    keyboard.setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, juce::Colour(0x55FFB432));
    addAndMakeVisible(keyboard);
    keyState.addListener(this);

    scope.setBufferSize(1024);
    scope.setNumChannels(2);
    scope.setColours(juce::Colour(0xFF100D0B), amber);
    addAndMakeVisible(scope);

    for (int i = 0; i < stationCount; ++i)
    {
        stationButtons[static_cast<size_t>(i)] = std::make_unique<StationButton>(*this, i, stationNames[i]);
        addAndMakeVisible(*stationButtons[static_cast<size_t>(i)]);
    }

    // TUNER plate on the TV's control column.
    placeControl(*fx.params[PluginProcessor::fmRatio], "RATIO", { 871, 232, 88, 96 });
    placeControl(*fx.params[PluginProcessor::fmAmount], "AMOUNT", { 871, 352, 88, 96 });
    placeControl(*fx.params[PluginProcessor::fmDecay], "DECAY", { 871, 472, 88, 96 });
    placeControl(*fx.params[PluginProcessor::detune], "DETUNE", { 871, 592, 88, 96 });
    placeControl(*fx.params[PluginProcessor::cutoff], "CUTOFF", { 981, 232, 88, 96 });
    placeControl(*fx.params[PluginProcessor::resonance], "RESO", { 981, 352, 88, 96 });
    placeControl(*fx.params[PluginProcessor::envAmount], "ENV", { 981, 472, 88, 96 });

    // AMPLIFIER plate on the cabinet front, keyboard to its right.
    placeControl(*fx.params[PluginProcessor::attack], "ATTACK", { 48, 756, 72, 88 });
    placeControl(*fx.params[PluginProcessor::decay], "DECAY", { 116, 756, 72, 88 });
    placeControl(*fx.params[PluginProcessor::sustain], "SUSTAIN", { 184, 756, 72, 88 });
    placeControl(*fx.params[PluginProcessor::release], "RELEASE", { 252, 756, 72, 88 });

    // AMBIENCE plate on the remote.
    placeControl(*fx.params[PluginProcessor::chorusRate], "RATE", { 1201, 382, 88, 96 });
    placeControl(*fx.params[PluginProcessor::chorusDepth], "DEPTH", { 1291, 382, 88, 96 });
    placeControl(*fx.params[PluginProcessor::chorusMix], "MIX", { 1381, 382, 88, 96 });
    placeControl(*fx.params[PluginProcessor::reverbMix], "REVERB", { 1246, 512, 88, 96 });
    placeControl(*fx.params[PluginProcessor::master], "MASTER", { 1381, 512, 88, 96 });
}

PluginProcessor::Editor::~Editor()
{
    keyState.removeListener(this);
    for (auto& button : stationButtons)
            button.reset();
    setLookAndFeel(nullptr);
}

PluginProcessor::Editor::StationButton::StationButton(Editor& ownerEditor, int idx, const char* label)
    : editor(ownerEditor), index(idx), text(label)
{
    setRepaintsOnMouseActivity(true);
}

void PluginProcessor::Editor::StationButton::paint(juce::Graphics& g)
{
    auto& theme = editor.hardware();
    const auto bounds = getLocalBounds().toFloat();
    const bool on = editor.stationIndex() == index;
    theme.drawLatch(g, bounds, HardwareLookAndFeel::Finish::Ochre, on, isDown, isMouseOver());
    g.setFont(theme.makeBoldFont(12.0f));
    g.setColour(on ? juce::Colour(0xFFFFD27A) : creamMuted);
    g.drawText(text, 4, 0, getWidth() - 8, getHeight(), juce::Justification::centred);
}

void PluginProcessor::Editor::StationButton::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        editor.showContextMenuForParameter(*editor.fx.params[PluginProcessor::channel], *this);
        return;
    }
    isDown = true;
    repaint();
}

void PluginProcessor::Editor::StationButton::mouseUp(const juce::MouseEvent& e)
{
    isDown = false;
    repaint();
    if (getLocalBounds().contains(e.getPosition()))
        editor.setStation(index);
}

int PluginProcessor::Editor::stationIndex() const
{
    return juce::jlimit(0, stationCount - 1,
                        juce::roundToInt(fx.params[PluginProcessor::channel]->getValue() / stationNormalizedStep));
}

void PluginProcessor::Editor::setStation(int index)
{
    auto& param = *fx.params[PluginProcessor::channel];
    param.beginChangeGesture();
    param.setValueNotifyingHost(juce::jlimit(0, stationCount - 1, index) * stationNormalizedStep);
    param.endChangeGesture();
    syncStationRepaints();
}

void PluginProcessor::Editor::syncStationRepaints()
{
    for (auto& button : stationButtons)
        if (button != nullptr)
            button->repaint();
    repaint(lcdX, lcdY, lcdW, lcdH);
    repaint(1166, 700, 340, 150);
}

void PluginProcessor::Editor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);
    g.drawImageAt(tvSprite, tvX, tvY);
    g.drawImageAt(screenPixel, glassX, glassY);

    auto& theme = hardware();
    theme.drawModuleBox(g, "TUNER", 846, 214, 294, 494);
    theme.drawModuleBox(g, "AMPLIFIER", 44, 740, 1062, 118);
    theme.drawModuleBox(g, "STATIONS", 1166, 84, 340, 214);
    theme.drawModuleBox(g, "AMBIENCE", 1166, 336, 340, 336);
    theme.drawModuleBox(g, "BROADCAST", 1166, 700, 340, 150);

    // LCD readout inside the chassis slot.
    g.setFont(theme.makeBoldFont(26.0f));
    g.setColour(lcdAmber);
    g.drawText("CH 84", lcdX, lcdY + 2, lcdW, 34, juce::Justification::centred);
    g.setFont(theme.makeBoldFont(12.0f));
    g.setColour(lcdAmber.withAlpha(0.85f));
    g.drawText(juce::String(stationNames[stationIndex()]).toUpperCase(), lcdX, lcdY + 36, lcdW, 20, juce::Justification::centred);

    // Channel bug in the screen's lower right, clear of the title card.
    g.setColour(juce::Colour(0x90000000u));
    g.fillRoundedRectangle(static_cast<float>(bugX), static_cast<float>(bugY),
                           static_cast<float>(bugW), static_cast<float>(bugH), 10.0f);
    g.setColour(amber);
    g.drawRoundedRectangle(static_cast<float>(bugX) + 0.5f, static_cast<float>(bugY) + 0.5f,
                           static_cast<float>(bugW) - 1.0f, static_cast<float>(bugH) - 1.0f, 10.0f, 1.0f);
    g.setFont(theme.makeBoldFont(15.0f));
    g.setColour(cream);
    g.drawText("SUNSET CHANNEL", bugX + 12, bugY + 8, bugW - 24, 22, juce::Justification::centredLeft);
    g.setFont(theme.makeBoldFont(20.0f));
    g.setColour(amber);
    g.drawText("84", bugX + 12, bugY + 30, bugW - 24, 26, juce::Justification::centredLeft);

    const bool onAir = fx.activeVoices.load(std::memory_order_relaxed) > 0;
    theme.drawIndicatorLamp(g, { 1215.0f, 762.0f, 26.0f, 26.0f }, onAir, juce::Colour(0xFFE44C35));
    g.setFont(theme.makeBoldFont(15.0f));
    g.setColour(cream);
    g.drawText(onAir ? "ON AIR" : "STANDBY", 1252, 756, 150, 38, juce::Justification::centredLeft);
    g.setFont(theme.makeMediumFont(11.0f));
    g.setColour(creamMuted);
    g.drawText(juce::String::formatted("CH %02d - %s", stationIndex() + 1, stationNames[stationIndex()]),
               1215, 806, 260, 22, juce::Justification::centredLeft);
}

juce::Image PluginProcessor::Editor::scaled(const juce::Image& source, int width, int height)
{
    if (!source.isValid()) return {};
    return source.rescaled(width, height, juce::Graphics::mediumResamplingQuality);
}

void PluginProcessor::Editor::refreshMeters()
{
    float left[256], right[256];
    int n = 0;
    while (n < 256 && fx.popScopeSample(left[n], right[n]))
        ++n;
    if (n > 0)
    {
        const float* channels[2] { left, right };
        scope.pushBuffer(channels, 2, n);
    }

    // Host notes light the on-screen keys (flag guards re-entrant UI pushes).
    injectingHost = true;
    int note;
    bool isOn;
    while (fx.popHostNote(note, isOn))
    {
        if (isOn)
            keyState.noteOn(1, note, 1.0f);
        else
            keyState.noteOff(1, note, 1.0f);
    }
    injectingHost = false;

    const int station = stationIndex();
    const int playing = fx.activeVoices.load(std::memory_order_relaxed);
    if (station != lastStation || playing != lastActive)
    {
        lastStation = station;
        lastActive = playing;
        syncStationRepaints();
    }
}

void PluginProcessor::Editor::handleNoteOn(juce::MidiKeyboardState*, int, int midiNoteNumber, float velocity)
{
    if (injectingHost) return;
    fx.pushUiNote(midiNoteNumber, true, juce::roundToInt(velocity * 127.0f));
}

void PluginProcessor::Editor::handleNoteOff(juce::MidiKeyboardState*, int, int midiNoteNumber, float)
{
    if (injectingHost) return;
    fx.pushUiNote(midiNoteNumber, false, 0);
}
