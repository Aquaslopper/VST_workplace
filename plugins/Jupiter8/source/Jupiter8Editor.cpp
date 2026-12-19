#include "Jupiter8Editor.h"
#include <cmath>

// ===========================================================================
// Jupiter-8 faithful layout editor
// Uses only HardwareLookAndFeel / BasePluginEditor primitives so DAW
// context menus, host automation and the preset bar keep working.
// ===========================================================================

namespace
{
const juce::Colour kOrOrange  { 0xFFE87830 };
const juce::Colour kSeamDark  { 0xFF151412 };

constexpr int kWidth  = 1684;
constexpr int kHeight = 470;

// BasePluginEditor draws its header in the top 42 px.
constexpr int kTabY        = 44;   // orange section tabs
constexpr int kTabH        = 24;
constexpr int kUpperTop    = 74;   // first control row
constexpr int kGrooveY     = 212;
constexpr int kLowerTitleY = 222;
constexpr int kLowerTop    = 242;
constexpr int kKeyGrooveY  = 320;
constexpr int kKeyY        = 332;
constexpr int kKeyH        = 126;

// ParameterControl needs >= 46 px of width (its vertical fader is 46 px wide
// and knobs are laid out withSizeKeepingCentre), otherwise it gets clipped.
constexpr int kColW = 46;
constexpr int kGap  = 2;
constexpr int kRowK = 62;   // knob
constexpr int kRowC = 58;   // choice knob
constexpr int kRowT = 54;   // toggle lever
constexpr int kRowF = 118;  // vertical fader

struct Sec { int x, w; const char* name; };

constexpr Sec kUpper[] = {
    {    4, 100, "LFO"           }, // 2 cols
    {  104, 198, "VCO MODULATOR" }, // 4 cols: LFO, ENV, Switch/Mode, PWM
    {  302, 148, "VCO-1"         }, // 3 cols: Cross Mod, Range, Waveform
    {  450, 198, "VCO-2"         }, // 4 cols: Low/Sync, Range, Fine/Sub, Waveform
    {  648,  54, "VCO-1\nVCO-2"  }, // 1 col:  stacked VCO-1/VCO-2 knobs
    {  702,  52, "HPF"           }, // 1 col:  Cutoff fader
    {  754, 344, "VCF"           }, // 7 cols: Cutoff, Res, Slope, ENV, Sel, LFO, Key
    { 1098,  98, "VCA"           }, // 2 cols: Level, LFO
    { 1196, 242, "ENV-1"         }, // 4 faders + Key/Pol on right
    { 1438, 242, "ENV-2"         }, // 4 faders + Key on right
};

constexpr Sec kLower[] = {
    {    4, 224, "PORTAMENTO" },
    {  228, 224, "BEND"       },
    {  452, 168, "ASSIGN"     },
    {  620, 360, "ARPEGGIO"   },
    {  980, 168, "CHORUS"     },
    { 1148, 364, "MASTER"     },
    { 1512, 168, "MODULATION" },
};

constexpr int kUpperCount = static_cast<int>(std::size(kUpper));
constexpr int kLowerCount = static_cast<int>(std::size(kLower));

int centredX(const Sec& sec, int contentW)
{
    return sec.x + (sec.w - contentW) / 2;
}
} // namespace

// ---------------------------------------------------------------------------
Jupiter8Editor::Jupiter8Editor(juce::AudioProcessor& proc)
    : BasePluginEditor(proc, CustomPanel{})
{
    using Knob = HardwareLookAndFeel::Knob;

    const int y   = kUpperTop;
    const int y2  = y + kRowK + kGap;
    const int dy  = kLowerTop;

    // ======================================================================
    // UPPER ROW
    // ======================================================================

    // --- LFO --------------------------------------------------------------
    {
        const Sec& s = kUpper[0];
        placeKnob  ("lfo_rate",       "Rate",       { s.x,      y,  kColW, kRowK }, Knob::FlutedSilver);
        placeKnob  ("env2_lfo_delay", "Delay Time", { s.x + 48, y,  kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("lfo_wave",       "Wave",       { s.x,      y2, kColW, kRowC });
    }

    // --- VCO MODULATOR ----------------------------------------------------
    {
        const Sec& s = kUpper[1];
        placeFader ("vco_lfo_mod", "LFO",    { s.x,       y,  kColW, kRowF });
        placeFader ("vco_env_mod", "ENV",    { s.x + 48,  y,  kColW, kRowF });
        placeChoice("vco_mod_sw",  "Switch", { s.x + 96,  y,  kColW, kRowC });
        placeChoice("pwm_mode",    "Mode",   { s.x + 96,  y2, kColW, kRowC });
        placeFader ("pwm",         "PWM",    { s.x + 144, y,  kColW, kRowF });
    }

    // --- VCO-1 ------------------------------------------------------------
    {
        const Sec& s = kUpper[2];
        placeKnob  ("cross_mod",  "Cross Mod", { s.x,       y, kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("vco1_range", "Range",     { s.x + 48,  y, kColW, kRowC });
        placeChoice("vco1_wave",  "Waveform",  { s.x + 96,  y, kColW, kRowC });
    }

    // --- VCO-2 ------------------------------------------------------------
    {
        const Sec& s = kUpper[3];
        placeToggle("vco2_low",   "Low Freq", { s.x,       y,  kColW, kRowT });
        placeToggle("vco2_sync",  "Sync",     { s.x,       y2, kColW, kRowT });
        placeChoice("vco2_range", "Range",    { s.x + 48,  y,  kColW, kRowC });
        placeKnob  ("vco2_fine",  "Fine",     { s.x + 96,  y,  kColW, kRowK }, Knob::FlutedSilver);
        placeKnob  ("vco2_sub",   "Sub",      { s.x + 96,  y2, kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("vco2_wave",  "Waveform", { s.x + 144, y,  kColW, kRowC });
    }

    // --- VCO-1 / VCO-2 ----------------------------------------------------
    {
        const Sec& s = kUpper[4];
        const int  x = centredX(s, kColW);
        placeKnob("vco1_level", "VCO-1", { x, y,  kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("vco2_level", "VCO-2", { x, y2, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- HPF --------------------------------------------------------------
    {
        const Sec& s = kUpper[5];
        placeFader("hpf_cutoff", "Cutoff", { centredX(s, kColW), y, kColW, kRowF });
    }

    // --- VCF --------------------------------------------------------------
    {
        const Sec& s = kUpper[6];
        const int  x = centredX(s, kColW * 7 + kGap * 6);
        placeFader ("vcf_cutoff",  "Cutoff",    { x,       y, kColW, kRowF });
        placeFader ("vcf_reso",    "Resonance", { x + 48,  y, kColW, kRowF });
        placeChoice("vcf_slope",   "Slope",     { x + 96,  y, kColW, kRowC });
        placeFader ("vcf_env_mod", "ENV Mod",   { x + 144, y, kColW, kRowF });
        placeChoice("vcf_env_sel", "ENV Sel",   { x + 192, y, kColW, kRowC });
        placeFader ("vcf_lfo_mod", "LFO Mod",   { x + 240, y, kColW, kRowF });
        placeFader ("vcf_key",     "Key Flw",   { x + 288, y, kColW, kRowF });
    }

    // --- VCA --------------------------------------------------------------
    {
        const Sec& s = kUpper[7];
        placeFader ("vca_level", "Level",   { s.x,      y, kColW, kRowF });
        placeChoice("vca_lfo",   "LFO Mod", { s.x + 48, y, kColW, kRowC });
    }

    // --- ENV-1 ------------------------------------------------------------
    {
        const Sec& s = kUpper[8];
        placeFader ("env1_a",   "A",        { s.x,       y,  kColW, kRowF });
        placeFader ("env1_d",   "D",        { s.x + 48,  y,  kColW, kRowF });
        placeFader ("env1_s",   "S",        { s.x + 96,  y,  kColW, kRowF });
        placeFader ("env1_r",   "R",        { s.x + 144, y,  kColW, kRowF });
        placeToggle("env1_key", "Key Flw",  { s.x + 192, y,  kColW, kRowT });
        placeToggle("env1_pol", "Polarity", { s.x + 192, y2, kColW, kRowT });
    }

    // --- ENV-2 ------------------------------------------------------------
    {
        const Sec& s = kUpper[9];
        placeFader ("env2_a",   "A",       { s.x,       y, kColW, kRowF });
        placeFader ("env2_d",   "D",       { s.x + 48,  y, kColW, kRowF });
        placeFader ("env2_s",   "S",       { s.x + 96,  y, kColW, kRowF });
        placeFader ("env2_r",   "R",       { s.x + 144, y, kColW, kRowF });
        placeToggle("env2_key", "Key Flw", { s.x + 192, y, kColW, kRowT });
    }

    // ======================================================================
    // LOWER ROW
    // ======================================================================

    // --- PORTAMENTO -------------------------------------------------------
    {
        const Sec& s = kLower[0];
        const int  x = centredX(s, kColW * 2 + kGap);
        placeToggle("porta_on",   "On",   { x,      dy, kColW, kRowT });
        placeKnob  ("porta_time", "Time", { x + 48, dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- BEND -------------------------------------------------------------
    // Pitch/filter bend sensitivities are placed in the dedicated lower-left
    // bender bay, matching the hardware control location.

    // --- ASSIGN -----------------------------------------------------------
    {
        const Sec& s = kLower[2];
        placeChoice("assigner", "Assign", { centredX(s, kColW), dy, kColW, kRowC });
    }

    // --- ARPEGGIO ---------------------------------------------------------
    {
        const Sec& s = kLower[3];
        const int  x = centredX(s, kColW * 4 + kGap * 3);
        placeToggle("arp_on",    "On",    { x,       dy, kColW, kRowT });
        placeKnob  ("arp_rate",  "Rate",  { x + 48,  dy, kColW, kRowK }, Knob::FlutedSilver);
        placeChoice("arp_range", "Range", { x + 96,  dy, kColW, kRowC });
        placeChoice("arp_mode",  "Mode",  { x + 144, dy, kColW, kRowC });
    }

    // --- CHORUS -----------------------------------------------------------
    {
        const Sec& s = kLower[4];
        placeChoice("chorus", "Mode", { centredX(s, kColW), dy, kColW, kRowC });
    }

    // --- MASTER -----------------------------------------------------------
    {
        const Sec& s = kLower[5];
        const int  x = centredX(s, kColW * 4 + kGap * 3);
        placeKnob("tune",     "Tune",   { x,       dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("volume",   "Volume", { x + 48,  dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("mod_rise", "Rise",   { x + 96,  dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // Hardware bender/modulation bay. These controls bind to the existing
    // parameters driven by incoming MIDI pitch wheel and modulation wheel.
    placeFader("bend_pitch", "Pitch Bend", { 12, 347, 46, 108 });
    placeFader("bend_filter", "Filter Bend", { 58, 347, 46, 108 });
    placeFader("mod_vco", "VCO Mod", { 104, 347, 46, 108 });
    placeFader("mod_vcf", "VCF Mod", { 150, 347, 46, 108 });

    // Real effect panel controls from the Jupiter-8 software reference:
    // three type selectors over Tone/Time/Time and Depth/Level/Level rows.
    constexpr int fxX = kWidth - 192 + 4;
    constexpr int fxY = 346;
    constexpr int fxCol = 60;
    constexpr int fxW = 56;
    constexpr int fxH = 36;
    placeChoice("effect_type", "Effect", { fxX, fxY, fxW, fxH });
    placeChoice("delay_type", "Delay", { fxX + fxCol, fxY, fxW, fxH });
    placeChoice("reverb_type", "Reverb", { fxX + 2 * fxCol, fxY, fxW, fxH });
    placeKnob("effect_tone", "Tone", { fxX, fxY + fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("delay_time", "Time", { fxX + fxCol, fxY + fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("reverb_time", "Time", { fxX + 2 * fxCol, fxY + fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("effect_depth", "Depth", { fxX, fxY + 2 * fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("delay_level", "Level", { fxX + fxCol, fxY + 2 * fxH, fxW, fxH }, Knob::FlutedSilver);
    placeKnob("reverb_level", "Level", { fxX + 2 * fxCol, fxY + 2 * fxH, fxW, fxH }, Knob::FlutedSilver);

    // Jupiter panel is a hardware faceplate, not a DAW preset browser.
    setPanelValueLabelsVisible(false);
    setPresetBarVisible(false);
    setSize(kWidth, kHeight);
}

// ---------------------------------------------------------------------------
// Parameter lookup by string ID
// ---------------------------------------------------------------------------
juce::AudioProcessorParameter* Jupiter8Editor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (withId->paramID == id)
                return p;

    return nullptr;
}

void Jupiter8Editor::placeKnob(const juce::String& id, const juce::String& label,
                               juce::Rectangle<int> bounds, HardwareLookAndFeel::Knob style)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, style);
}

void Jupiter8Editor::placeFader(const juce::String& id, const juce::String& label,
                                juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard, nullptr, true);
}

void Jupiter8Editor::placeToggle(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds)
{
    static const SwitchSpec toggleSpec { {}, Type::Toggle };

    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::Standard, &toggleSpec);
}

void Jupiter8Editor::placeChoice(const juce::String& id, const juce::String& label,
                                 juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::SilverRed);
}

// ---------------------------------------------------------------------------
// Chrome
// ---------------------------------------------------------------------------
void Jupiter8Editor::drawOrangeTab(juce::Graphics& g, int x, int y, int w, int h,
                                      const juce::String& text)
{
    const auto r = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                          static_cast<float>(w), static_cast<float>(h));
    // Cast shadow, warm enamel gradient and a fine rolled-metal highlight.
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillRoundedRectangle(r.translated(0.0f, 3.0f), 2.5f);
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xFFFF9A45), r.getCentreX(), r.getY(),
                                           juce::Colour(0xFFCE4F14), r.getCentreX(), r.getBottom(), false));
    g.fillRoundedRectangle(r, 2.5f);
    g.setColour(juce::Colour(0xFFFFBE78).withAlpha(0.75f));
    g.drawHorizontalLine(y + 1, x + 3.0f, x + w - 3.0f);
    g.setColour(juce::Colour(0xFF7F2D0B));
    g.drawRoundedRectangle(r, 2.5f, 0.8f);
    g.setColour(juce::Colours::white);
    g.setFont(hardware().makeBoldFont(9.5f));
    g.drawFittedText(text, x + 2, y + 1, w - 4, h - 2, juce::Justification::centred, 2, 0.8f);
}

// ---------------------------------------------------------------------------
// Paint — panel furniture above the shared BasePluginEditor background/header
// ---------------------------------------------------------------------------
void Jupiter8Editor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);   // hardware panel + header + preset bar area

    // Recessed program display and the Jupiter's unmistakable colored patch keys.
    {
        const juce::Rectangle<float> bezel(616.0f, 5.0f, 420.0f, 32.0f);
        juce::ColourGradient metal(juce::Colour(0xFF77746D), bezel.getX(), bezel.getY(),
                                   juce::Colour(0xFF292824), bezel.getX(), bezel.getBottom(), false);
        g.setGradientFill(metal);
        g.fillRoundedRectangle(bezel, 3.0f);
        g.setColour(juce::Colours::black.withAlpha(0.8f));
        g.drawRoundedRectangle(bezel, 3.0f, 1.0f);
        g.setColour(juce::Colour(0xFF090A0B));
        g.fillRoundedRectangle(bezel.reduced(5.0f), 2.0f);
        g.setColour(juce::Colour(0xFFFFA43C));
        g.setFont(hardware().makeBoldFont(15.0f));
        g.drawText("PD Jupiter Glide", juce::Rectangle<int>(628, 8, 320, 24),
                   juce::Justification::centredLeft, true);
        for (int i = 0; i < 2; ++i)
        {
            const int bx = 962 + i * 34;
            const juce::Rectangle<float> key(static_cast<float>(bx), 9.0f, 27.0f, 22.0f);
            g.setColour(juce::Colour(0xFF11100E));
            g.fillRoundedRectangle(key, 2.0f);
            g.setColour(juce::Colour(0xFFAAA69A));
            g.drawRoundedRectangle(key, 2.0f, 0.8f);
            g.setColour(juce::Colour(0xFFE5DED0));
            g.setFont(hardware().makeBoldFont(7.0f));
            g.drawText(i == 0 ? "DEC" : "INC", key.toNearestInt(), juce::Justification::centred, true);
        }
        for (int i = 0; i < 4; ++i)
            hardware().drawScrew(g, bezel.getX() + 4.0f + (i % 2) * (bezel.getWidth() - 8.0f),
                                 bezel.getY() + 4.0f + (i / 2) * (bezel.getHeight() - 8.0f), 2.0f);
        const juce::Colour patchColours[] = { juce::Colour(0xFFE46A35), juce::Colour(0xFFE5B83F),
                                                juce::Colour(0xFF6DAD58), juce::Colour(0xFF4E82C2) };
        for (int i = 0; i < 4; ++i)
        {
            const float bx = 1060.0f + static_cast<float>(i) * 35.0f;
            const juce::Rectangle<float> key(bx, 8.0f, 28.0f, 24.0f);
            g.setColour(juce::Colours::black.withAlpha(0.7f));
            g.fillRoundedRectangle(key.translated(0.0f, 2.0f), 2.0f);
            g.setGradientFill(juce::ColourGradient(patchColours[i].brighter(0.35f), bx, 8.0f,
                                                   patchColours[i].darker(0.25f), bx, 32.0f, false));
            g.fillRoundedRectangle(key, 2.0f);
            g.setColour(juce::Colours::white.withAlpha(0.65f));
            g.drawHorizontalLine(9, bx + 2.0f, bx + 26.0f);
            hardware().drawIndicatorLamp(g, { bx + 11.0f, 11.0f, 6.0f, 6.0f }, i == 0, patchColours[i]);
        }
    }

    // Recessed panel screws and chassis frame line.
    g.setColour(juce::Colour(0xFF090908).withAlpha(0.8f));
    g.drawRect(getLocalBounds().reduced(2), 1);
    for (const auto p : { juce::Point<float>(9, 10), juce::Point<float>(1675, 10),
                           juce::Point<float>(9, 460), juce::Point<float>(1675, 460) })
        hardware().drawScrew(g, p.x, p.y, 3.0f);

    // Signal-flow routing marks: fine ivory brackets and arrows between sections.
    g.setColour(juce::Colour(0xFFE7E1D0).withAlpha(0.75f));
    for (int i = 0; i < 8; ++i)
    {
        const float sx = static_cast<float>(kUpper[i].x + kUpper[i].w / 2);
        const float ex = static_cast<float>(kUpper[i + 1].x + kUpper[i + 1].w / 2);
        g.drawLine(sx, 70.0f, sx, 74.0f, 1.0f);
        g.drawLine(sx, 70.0f, ex, 70.0f, 1.0f);
        g.drawLine(ex, 70.0f, ex, 74.0f, 1.0f);
        g.drawLine(ex - 2.0f, 72.0f, ex, 74.0f, 1.0f);
        g.drawLine(ex + 2.0f, 72.0f, ex, 74.0f, 1.0f);
    }

    // Orange section tabs (upper row)
    for (const auto& sec : kUpper)
        drawOrangeTab(g, sec.x, kTabY, sec.w - 2, kTabH, sec.name);

    // Section dividers (upper row)
    for (int i = 1; i < kUpperCount; ++i)
        hardware().drawSectionDivider(g, kUpper[i].x - 2, kTabY, kGrooveY);

    // Horizontal groove between the two rows
    hardware().drawGroove(g, kGrooveY, 4, getWidth() - 4);

    // Lower row titles + dividers
    for (const auto& sec : kLower)
        hardware().drawSectionTitle(g, sec.name, sec.x, kLowerTitleY, sec.w, 14);

    for (int i = 1; i < kLowerCount; ++i)
        hardware().drawSectionDivider(g, kLower[i].x - 2, kLowerTitleY, kKeyGrooveY);

    // Visual latch-LED button placeholders in the middle row (design-only)
    {
        using Finish = HardwareLookAndFeel::Finish;
        const float btnY = static_cast<float>(kLowerTop + 14);
        const float btnW = 24.0f;
        const float btnH = 38.0f;

        // ASSIGN MODE latch bank (4 buttons: MONO, UNI, POLY-1, POLY-2)
        const char* assignLabels[] = { "MONO", "UNI", "POLY-1", "POLY-2" };
        for (int i = 0; i < 4; ++i)
        {
            const float bx = static_cast<float>(kLower[2].x + 22 + i * 32);
            hardware().drawLatch(g, { bx, btnY, btnW, btnH }, Finish::Ochre, i == 3, false, false);
            g.setColour(juce::Colours::white.withAlpha(0.75f));
            g.setFont(hardware().makeMediumFont(7.5f));
            g.drawText(assignLabels[i], static_cast<int>(bx - 4), static_cast<int>(btnY + btnH + 2), 32, 10,
                       juce::Justification::centred, false);
        }

        // ARPEGGIO latch bank (Range 1-4 in ochre, Mode UP/DOWN/U&D/RND in ivory)
        const char* arpLabels[] = { "1", "2", "3", "4", "UP", "DN", "U&D", "RND" };
        for (int i = 0; i < 8; ++i)
        {
            const float bx = static_cast<float>(kLower[3].x + 208 + i * 18);
            if (bx + 15.0f > static_cast<float>(kLower[3].x + kLower[3].w))
                break;
            const auto fin = (i < 4) ? Finish::Ochre : Finish::Ivory;
            hardware().drawLatch(g, { bx, btnY + 4.0f, 15.0f, 30.0f }, fin, (i == 1 || i == 4), false, false);
            g.setColour(juce::Colours::white.withAlpha(0.65f));
            g.setFont(hardware().makeMediumFont(6.5f));
            g.drawText(arpLabels[i], static_cast<int>(bx - 2), static_cast<int>(btnY + 36), 19, 9,
                       juce::Justification::centred, false);
        }
    }

    // Horizontal groove above the keyboard strip
    hardware().drawGroove(g, kKeyGrooveY, 4, getWidth() - 4);

    // Keyboard strip: left reserved for BEND/MOD SENS sliders, right reserved for FX knobs
    const int keyX = 200;
    const int keyW = getWidth() - 400;
    hardware().drawSectionTitle(g, "BEND / MOD SENS", 12, kKeyY + 4, 176, 14);
    // Framed hardware wells for the live, parameter-bound bender and chorus
    // controls. The controls themselves are child components painted above.
    g.setColour(juce::Colour(0xFF0E0D0B).withAlpha(0.72f));
    g.fillRoundedRectangle(8.0f, 344.0f, 192.0f, 112.0f, 3.0f);
    g.setColour(juce::Colour(0xFF77736B).withAlpha(0.75f));
    g.drawRoundedRectangle(8.0f, 344.0f, 192.0f, 112.0f, 3.0f, 1.0f);
    g.setColour(juce::Colour(0xFF0E0D0B).withAlpha(0.72f));
    g.fillRoundedRectangle(static_cast<float>(getWidth() - 192), 344.0f, 184.0f, 112.0f, 3.0f);
    g.setColour(juce::Colour(0xFF77736B).withAlpha(0.75f));
    g.drawRoundedRectangle(static_cast<float>(getWidth() - 192), 344.0f, 184.0f, 112.0f, 3.0f, 1.0f);
    hardware().drawMiniKeyboard(g, { keyX, kKeyY, keyW, kKeyH }, keyboardState);
    hardware().drawSectionTitle(g, "EFFECT / DELAY / REVERB", getWidth() - 188, kKeyY + 4, 176, 14);

    // Bottom edge
    g.setColour(kSeamDark.withAlpha(0.75f));
    g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));
}
