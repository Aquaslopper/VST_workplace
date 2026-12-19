#include "Jupiter8Editor.h"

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
    {
        const Sec& s = kLower[1];
        const int  x = centredX(s, kColW * 2 + kGap);
        placeKnob("bend_pitch",  "Pitch",  { x,      dy, kColW, kRowK }, Knob::FlutedSilver);
        placeKnob("bend_filter", "Filter", { x + 48, dy, kColW, kRowK }, Knob::FlutedSilver);
    }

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
        placeKnob("mod_vco",  "VCO",    { x + 144, dy, kColW, kRowK }, Knob::FlutedSilver);
    }

    // --- MOD --------------------------------------------------------------
    {
        const Sec& s = kLower[6];
        placeKnob("mod_vcf", "VCF", { centredX(s, kColW), dy, kColW, kRowK }, Knob::FlutedSilver);
    }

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
    g.setGradientFill(juce::ColourGradient(kOrOrange.brighter(0.15f), r.getCentreX(), r.getY(),
                                           kOrOrange.darker(0.25f),   r.getCentreX(), r.getBottom(), false));
    g.fillRoundedRectangle(r, 2.5f);
    g.setColour(kOrOrange.darker(0.5f));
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
    hardware().drawMiniKeyboard(g, { keyX, kKeyY, keyW, kKeyH }, keyboardState);
    hardware().drawSectionTitle(g, "FX", getWidth() - 188, kKeyY + 4, 176, 14);

    // Bottom edge
    g.setColour(kSeamDark.withAlpha(0.75f));
    g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));
}
