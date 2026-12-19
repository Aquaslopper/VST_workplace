#include "Jupiter8Editor.h"

// ===========================================================================
// Jupiter-8 faithful layout editor
// Uses only HardwareLookAndFeel / BasePluginEditor primitives so DAW
// context menus, host automation and the preset bar keep working.
// ===========================================================================

namespace
{
const juce::Colour kOrOrange  { 0xFFE87830 };
const juce::Colour kRedChip   { 0xFFD83228 };
const juce::Colour kSeamDark  { 0xFF151412 };

constexpr int kWidth  = 1300;
constexpr int kHeight = 500;

// BasePluginEditor draws its header in the top 42 px.
constexpr int kTabY        = 44;   // orange section tabs
constexpr int kTabH        = 20;
constexpr int kChipY       = 64;   // red sub-section chips
constexpr int kChipH       = 14;
constexpr int kUpperTop    = 82;   // first control row
constexpr int kGrooveY     = 318;
constexpr int kLowerTitleY = 328;
constexpr int kLowerTop    = 348;

// ParameterControl needs >= 46 px of width (its vertical fader is 46 px wide
// and knobs are laid out withSizeKeepingCentre), otherwise it gets clipped.
constexpr int kColW = 46;
constexpr int kGap  = 2;
constexpr int kRowK = 80;   // knob
constexpr int kRowC = 72;   // choice knob
constexpr int kRowT = 66;   // toggle lever
constexpr int kRowF = 140;  // vertical fader

struct Sec { int x, w; const char* name; };

constexpr Sec kUpper[] = {
    {   4,  94, "LFO"     },
    {  98, 142, "VCO MOD" },
    { 240, 142, "VCO-1"   },
    { 382,  94, "VCO-2"   },
    { 476,  94, "MIXER"   },
    { 570,  46, "HPF"     },
    { 616, 190, "VCF"     },
    { 806,  94, "VCA"     },
    { 900, 190, "ENV-1"   },
    {1090, 190, "ENV-2"   },
};

constexpr Sec kLower[] = {
    {   4, 175, "PORTAMENTO" },
    { 179, 175, "BEND"       },
    { 354, 127, "ASSIGN"     },
    { 481, 271, "ARPEGGIO"   },
    { 752, 127, "CHORUS"     },
    { 879, 271, "MASTER"     },
    {1150, 130, "MOD"        },
};

struct Chip { int section, x, w; const char* text; };

constexpr Chip kChips[] = {
    { 0,  4, 36, "LFO"   },
    { 1, 86, 44, "ENV-1" },
    { 3,  4, 44, "VCO-2" },
    { 6,  4, 44, "ENV-1" }, { 6, 96, 44, "LFO"  },
    { 8,  4, 44, "ENV-1" }, { 8, 96, 42, "KYBD" },
    { 9,  4, 44, "ENV-2" }, { 9, 96, 42, "KYBD" },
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
    const int y2  = y + kRowK + kGap;               // 164
    const int y3  = y2 + kRowK + kGap;              // 246
    const int yF  = y + kRowF + kGap;               // 224 (below a knob row)
    const int dy  = kLowerTop;

    // ======================================================================
    // UPPER ROW
    // ======================================================================

    // --- LFO --------------------------------------------------------------
    {
        const Sec& s = kUpper[0];
        placeKnob  ("lfo_rate",       "Rate",  { s.x,      y,  kColW, kRowK }, Knob::PointerBlack);
        placeKnob  ("env2_lfo_delay", "Delay", { s.x + 48, y,  kColW, kRowK }, Knob::PointerBlack);
        placeChoice("lfo_wave",       "Wave",  { s.x,      y2, kColW, kRowC });
    }

    // --- VCO MODULATOR ----------------------------------------------------
    {
        const Sec& s = kUpper[1];
        placeFader ("vco_lfo_mod", "LFO",    { s.x,       y, kColW, kRowF });
        placeFader ("vco_env_mod", "ENV",    { s.x + 48,  y, kColW, kRowF });
        placeChoice("vco_mod_sw",  "Switch", { s.x + 96,  y, kColW, kRowC });
        placeKnob  ("pwm",         "PWM",    { s.x,       yF, kColW, kRowK }, Knob::PointerBlack);
        placeChoice("pwm_mode",    "Mode",   { s.x + 48,  yF, kColW, kRowC });
    }

    // --- VCO-1 ------------------------------------------------------------
    {
        const Sec& s = kUpper[2];
        placeChoice("vco1_range", "Range", { s.x,       y, kColW, kRowC });
        placeChoice("vco1_wave",  "Wave",  { s.x + 48,  y, kColW, kRowC });
        placeKnob  ("cross_mod",  "Cross", { s.x + 96,  y, kColW, kRowK }, Knob::PointerBlack);
    }

    // --- VCO-2 ------------------------------------------------------------
    {
        const Sec& s = kUpper[3];
        placeChoice("vco2_range", "Range", { s.x,      y,  kColW, kRowC });
        placeKnob  ("vco2_fine",  "Fine",  { s.x + 48, y,  kColW, kRowK }, Knob::PointerBlack);
        placeChoice("vco2_wave",  "Wave",  { s.x,      y2, kColW, kRowC });
        placeKnob  ("vco2_sub",   "Sub",   { s.x + 48, y2, kColW, kRowK }, Knob::PointerBlack);
        placeToggle("vco2_low",   "Low",   { s.x,      y3, kColW, kRowT });
        placeToggle("vco2_sync",  "Sync",  { s.x + 48, y3, kColW, kRowT });
    }

    // --- MIXER ------------------------------------------------------------
    {
        const Sec& s = kUpper[4];
        placeFader("vco1_level", "VCO-1", { s.x,      y, kColW, kRowF });
        placeFader("vco2_level", "VCO-2", { s.x + 48, y, kColW, kRowF });
    }

    // --- HPF --------------------------------------------------------------
    {
        placeFader("hpf_cutoff", "Cutoff", { kUpper[5].x, y, kColW, kRowF });
    }

    // --- VCF --------------------------------------------------------------
    {
        const Sec& s = kUpper[6];
        const int  xr = centredX(s, kColW * 3 + kGap * 2);
        placeKnob  ("vcf_cutoff",  "Cutoff", { xr,       y,  kColW, kRowK }, Knob::PointerBlack);
        placeKnob  ("vcf_reso",    "Reso",   { xr + 48,  y,  kColW, kRowK }, Knob::PointerBlack);
        placeChoice("vcf_slope",   "Slope",  { xr + 96,  y,  kColW, kRowC });

        const int  xf = centredX(s, kColW * 4 + kGap * 3);
        placeFader ("vcf_env_mod", "ENV",    { xf,       y2, kColW, kRowF });
        placeChoice("vcf_env_sel", "Sel",    { xf + 48,  y2, kColW, kRowC });
        placeFader ("vcf_lfo_mod", "LFO",    { xf + 96,  y2, kColW, kRowF });
        placeFader ("vcf_key",     "Key",    { xf + 144, y2, kColW, kRowF });
    }

    // --- VCA --------------------------------------------------------------
    {
        const Sec& s = kUpper[7];
        placeFader ("vca_level", "Level", { s.x,      y, kColW, kRowF });
        placeChoice("vca_lfo",   "LFO",   { s.x + 48, y, kColW, kRowC });
    }

    // --- ENV-1 ------------------------------------------------------------
    {
        const Sec& s = kUpper[8];
        placeFader ("env1_a",   "A",   { s.x,       y, kColW, kRowF });
        placeFader ("env1_d",   "D",   { s.x + 48,  y, kColW, kRowF });
        placeFader ("env1_s",   "S",   { s.x + 96,  y, kColW, kRowF });
        placeFader ("env1_r",   "R",   { s.x + 144, y, kColW, kRowF });
        placeToggle("env1_key", "Key", { s.x,       yF, kColW, kRowT });
        placeToggle("env1_pol", "Pol", { s.x + 48,  yF, kColW, kRowT });
    }

    // --- ENV-2 ------------------------------------------------------------
    {
        const Sec& s = kUpper[9];
        placeFader ("env2_a",   "A",   { s.x,       y, kColW, kRowF });
        placeFader ("env2_d",   "D",   { s.x + 48,  y, kColW, kRowF });
        placeFader ("env2_s",   "S",   { s.x + 96,  y, kColW, kRowF });
        placeFader ("env2_r",   "R",   { s.x + 144, y, kColW, kRowF });
        placeToggle("env2_key", "Key", { s.x,       yF, kColW, kRowT });
    }

    // ======================================================================
    // LOWER ROW
    // ======================================================================

    // --- PORTAMENTO -------------------------------------------------------
    {
        const Sec& s = kLower[0];
        const int  x = centredX(s, kColW * 2 + kGap);
        placeToggle("porta_on",   "On",   { x,      dy, kColW, kRowT });
        placeKnob  ("porta_time", "Time", { x + 48, dy, kColW, kRowK }, Knob::PointerBlack);
    }

    // --- BEND -------------------------------------------------------------
    {
        const Sec& s = kLower[1];
        const int  x = centredX(s, kColW * 2 + kGap);
        placeKnob("bend_pitch",  "Pitch",  { x,      dy, kColW, kRowK }, Knob::PointerBlack);
        placeKnob("bend_filter", "Filter", { x + 48, dy, kColW, kRowK }, Knob::PointerBlack);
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
        placeKnob  ("arp_rate",  "Rate",  { x + 48,  dy, kColW, kRowK }, Knob::PointerBlack);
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
        placeKnob("tune",     "Tune",   { x,       dy, kColW, kRowK }, Knob::PointerBlack);
        placeKnob("volume",   "Volume", { x + 48,  dy, kColW, kRowK }, Knob::PointerBlack);
        placeKnob("mod_rise", "Rise",   { x + 96,  dy, kColW, kRowK }, Knob::PointerBlack);
        placeKnob("mod_vco",  "VCO",    { x + 144, dy, kColW, kRowK }, Knob::PointerBlack);
    }

    // --- MOD --------------------------------------------------------------
    {
        const Sec& s = kLower[6];
        placeKnob("mod_vcf", "VCF", { centredX(s, kColW), dy, kColW, kRowK }, Knob::PointerBlack);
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
        placeControl(*p, label, bounds, HardwareLookAndFeel::Knob::PointerIvory);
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
    g.drawFittedText(text, x + 2, y + 1, w - 4, h - 2, juce::Justification::centred, 1, 0.8f);
}

void Jupiter8Editor::drawRedChip(juce::Graphics& g, int x, int y, int w, int h,
                                 const juce::String& text)
{
    const auto r = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                          static_cast<float>(w), static_cast<float>(h));
    g.setGradientFill(juce::ColourGradient(kRedChip.brighter(0.1f), r.getCentreX(), r.getY(),
                                           kRedChip.darker(0.3f),   r.getCentreX(), r.getBottom(), false));
    g.fillRoundedRectangle(r, 2.0f);
    g.setColour(kRedChip.darker(0.5f));
    g.drawRoundedRectangle(r, 2.0f, 0.8f);
    g.setColour(juce::Colours::white);
    g.setFont(hardware().makeBoldFont(9.0f));
    g.drawFittedText(text, x + 2, y + 1, w - 4, h - 2, juce::Justification::centred, 1, 0.75f);
}

// ---------------------------------------------------------------------------
// Paint — panel furniture above the shared BasePluginEditor background/header
// ---------------------------------------------------------------------------
void Jupiter8Editor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);   // hardware panel + header + preset bar area

    // Orange section tabs + red sub-section chips (upper row)
    for (const auto& sec : kUpper)
        drawOrangeTab(g, sec.x, kTabY, sec.w - 2, kTabH, sec.name);

    for (const auto& chip : kChips)
    {
        const Sec& sec = kUpper[chip.section];
        drawRedChip(g, sec.x + chip.x, kChipY, chip.w, kChipH, chip.text);
    }

    // Section dividers (upper row)
    for (int i = 1; i < kUpperCount; ++i)
        hardware().drawSectionDivider(g, kUpper[i].x - 2, kTabY, kGrooveY);

    // Horizontal groove between the two rows
    hardware().drawGroove(g, kGrooveY, 4, getWidth() - 4);

    // Lower row titles + dividers
    for (const auto& sec : kLower)
        hardware().drawSectionTitle(g, sec.name, sec.x, kLowerTitleY, sec.w, 14);

    for (int i = 1; i < kLowerCount; ++i)
        hardware().drawSectionDivider(g, kLower[i].x - 2, kLowerTitleY, getHeight() - 10);

    // Bottom edge
    g.setColour(kSeamDark.withAlpha(0.75f));
    g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));
}
