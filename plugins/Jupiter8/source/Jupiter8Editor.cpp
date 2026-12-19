#include "Jupiter8Editor.h"

// ===========================================================================
// Jupiter-8 faithful layout editor
// Uses only HardwareLookAndFeel primitives for 100% DAW context-menu compat
// ===========================================================================

namespace
{
// Jupiter-8 colour palette
const juce::Colour kJupiterOrange { 0xFFE87830 };
const juce::Colour kJupiterRed    { 0xFFD83228 };
const juce::Colour kJupiterDark   { 0xFF1E1D1A };
const juce::Colour kJupiterPanel  { 0xFF33322E };
const juce::Colour kLabelWhite    { 0xFFE5E0D5 };
const juce::Colour kLabelMuted    { 0xFF9F9A8E };
const juce::Colour kGrooveDark    { 0xFF151412 };
const juce::Colour kGrooveLight   { 0xFF494741 };

constexpr int kWidth      = 1300;
constexpr int kHeight     = 460;
constexpr int kHeaderH    = 36;
constexpr int kTabH       = 20;
constexpr int kTabY       = 36;
constexpr int kUpperTop   = 58;
constexpr int kUpperH     = 240;
constexpr int kGrooveY    = 300;
constexpr int kLowerTop   = 306;
constexpr int kLowerH     = 134;

// Section x positions and widths (upper row)
struct Sec { int x, w; const char* name; };
constexpr Sec kUpper[] = {
    {   8, 100, "LFO"      },   // 0
    { 112, 148, "VCO MODULATOR" }, // 1
    { 264, 128, "VCO-1"    },   // 2
    { 396, 152, "VCO-2"    },   // 3
    { 552,  76, "VCO-1\nVCO-2" }, // 4  Mixer
    { 632,  52, "HPF"      },   // 5
    { 688, 180, "VCF"      },   // 6
    { 872,  70, "VCA"      },   // 7
    { 946, 160, "ENV-1"    },   // 8
    {1110, 170, "ENV-2"    },   // 9
};

constexpr Sec kLower[] = {
    {   8,  90, "PORTAMENTO" }, // 0
    { 102, 100, "BEND"       }, // 1
    { 206,  96, "ASSIGN"     }, // 2
    { 306, 196, "ARPEGGIO"   }, // 3
    { 506,  60, "CHORUS"     }, // 4
    { 570, 200, "MASTER"     }, // 5
    { 774, 160, "MOD"        }, // 6
};
} // namespace

// ---------------------------------------------------------------------------
Jupiter8Editor::Jupiter8Editor(juce::AudioProcessor& proc)
    : BasePluginEditor(proc, CustomPanel{})
{
    setSize(kWidth, kHeight);
}

// ---------------------------------------------------------------------------
// Parameter lookup by string ID
// ---------------------------------------------------------------------------
juce::AudioProcessorParameter* Jupiter8Editor::findParam(const juce::String& id)
{
    for (auto* p : getAudioProcessor()->getParameters())
    {
        if (auto* pid = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            if (pid->paramID == id)
                return p;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Control placement helpers — delegate to BasePluginEditor::placeControl
// ---------------------------------------------------------------------------
void Jupiter8Editor::placeKnob(const juce::String& id, juce::Rectangle<int> bounds,
                               HardwareLookAndFeel::Knob style)
{
    if (auto* p = findParam(id))
        placeControl(*p, p->getName(32), bounds, style);
}

void Jupiter8Editor::placeFader(const juce::String& id, juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
    {
        BasePluginEditor::SwitchSpec dummy;
        placeControl(*p, p->getName(32), bounds,
                     HardwareLookAndFeel::Knob::Standard, nullptr, true);
    }
}

void Jupiter8Editor::placeToggle(const juce::String& id, juce::Rectangle<int> bounds)
{
    if (auto* p = findParam(id))
    {
        static const BasePluginEditor::SwitchSpec toggleSpec { {}, BasePluginEditor::Type::Toggle };
        placeControl(*p, p->getName(32), bounds,
                     HardwareLookAndFeel::Knob::Standard, &toggleSpec);
    }
}

void Jupiter8Editor::placeChoice(const juce::String& id, juce::Rectangle<int> bounds,
                                 HardwareLookAndFeel::Knob style)
{
    // Choice parameters rendered as small knobs (stepped)
    if (auto* p = findParam(id))
        placeControl(*p, p->getName(32), bounds, style);
}

// ---------------------------------------------------------------------------
// Orange / red header tab drawing
// ---------------------------------------------------------------------------
void Jupiter8Editor::drawOrangeTab(juce::Graphics& g, int x, int y, int w, int h,
                                   const juce::String& text) const
{
    const auto r = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                           static_cast<float>(w), static_cast<float>(h));
    // Gradient from bright to slightly darker orange
    juce::ColourGradient grad(kJupiterOrange.brighter(0.15f), r.getCentreX(), r.getY(),
                              kJupiterOrange.darker(0.25f),   r.getCentreX(), r.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(r, 2.5f);

    // Subtle rim
    g.setColour(kJupiterOrange.darker(0.5f));
    g.drawRoundedRectangle(r, 2.5f, 0.8f);

    // Text
    g.setColour(juce::Colours::white);
    g.setFont(hardware().makeBoldFont(9.5f));
    g.drawFittedText(text, x + 3, y + 1, w - 6, h - 2,
                     juce::Justification::centred, 2, 0.8f);
}

void Jupiter8Editor::drawRedTab(juce::Graphics& g, int x, int y, int w, int h,
                                const juce::String& text) const
{
    const auto r = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                           static_cast<float>(w), static_cast<float>(h));
    juce::ColourGradient grad(kJupiterRed.brighter(0.1f), r.getCentreX(), r.getY(),
                              kJupiterRed.darker(0.3f),   r.getCentreX(), r.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(r, 2.5f);
    g.setColour(kJupiterRed.darker(0.5f));
    g.drawRoundedRectangle(r, 2.5f, 0.8f);
    g.setColour(juce::Colours::white);
    g.setFont(hardware().makeBoldFont(9.0f));
    g.drawFittedText(text, x + 3, y + 1, w - 6, h - 2,
                     juce::Justification::centred, 1, 0.8f);
}

// ---------------------------------------------------------------------------
// Paint — Jupiter-8 panel
// ---------------------------------------------------------------------------
void Jupiter8Editor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();

    // 1. Dark hardware panel background
    hardware().drawHardwarePanel(g, bounds);

    // 2. Header bar — dark strip with JUPITER-8 title
    {
        const auto hdr = bounds.withHeight(kHeaderH);
        juce::ColourGradient grad(juce::Colour(0xFF2B2A26), 0, 0,
                                  juce::Colour(0xFF1A1916), 0, static_cast<float>(kHeaderH), false);
        g.setGradientFill(grad);
        g.fillRect(hdr);

        // Bottom edge bevel
        g.setColour(kGrooveDark);
        g.drawHorizontalLine(kHeaderH - 2, 0, static_cast<float>(getWidth()));
        g.setColour(kGrooveLight.withAlpha(0.42f));
        g.drawHorizontalLine(kHeaderH - 1, 0, static_cast<float>(getWidth()));

        // Title
        g.setColour(kJupiterOrange);
        g.setFont(hardware().makeBoldFont(16.0f));
        g.drawText("J U P I T E R - 8", 14, 4, 220, kHeaderH - 8,
                   juce::Justification::centredLeft, false);

        // Subtitle
        g.setColour(kLabelMuted);
        g.setFont(hardware().makeRegularFont(10.0f));
        g.drawText("PROGRAMMABLE POLYPHONIC SYNTHESIZER", 240, 10, 320, 16,
                   juce::Justification::centredLeft, false);
    }

    // 3. Orange section tabs (upper row)
    for (const auto& sec : kUpper)
        drawOrangeTab(g, sec.x, kTabY, sec.w, kTabH, sec.name);

    // 4. Section dividers (upper row)
    for (int i = 1; i < 10; ++i)
        hardware().drawSectionDivider(g, kUpper[i].x - 2, kUpperTop, kGrooveY);

    // 5. Horizontal groove between upper and lower sections
    hardware().drawGroove(g, kGrooveY, 6, getWidth() - 6);

    // 6. Lower section labels
    for (const auto& sec : kLower)
    {
        hardware().drawSectionTitle(g, sec.name,
                                    sec.x, kLowerTop, sec.w, 16);
    }

    // 7. Lower section dividers
    for (int i = 1; i < 7; ++i)
        hardware().drawSectionDivider(g, kLower[i].x - 2, kLowerTop, getHeight() - 12);

    // 8. Small silk-screen labels for sub-sections
    g.setColour(kLabelMuted);
    g.setFont(hardware().makeRegularFont(9.0f));

    // LFO sub-labels
    g.drawText("RATE",     kUpper[0].x, kUpperTop + 80, 46, 12, juce::Justification::centred);
    g.drawText("DELAY",    kUpper[0].x + 50, kUpperTop + 80, 46, 12, juce::Justification::centred);

    // Red accent tabs for certain sub-sections on the real Jupiter-8
    drawRedTab(g, kUpper[0].x + 10, kUpperTop + kUpperH - 30, 36, 14, "LFO");
    drawRedTab(g, kUpper[1].x + kUpper[1].w - 50, kUpperTop + kUpperH - 30, 44, 14, "ENV-1");

    // VCO-2 accent tabs
    drawRedTab(g, kUpper[3].x + 10, kUpperTop + kUpperH - 30, 44, 14, "VCO-2");

    // VCF accent tabs
    drawRedTab(g, kUpper[6].x + 5, kUpperTop + kUpperH - 30, 44, 14, "ENV-1");
    drawRedTab(g, kUpper[6].x + 90, kUpperTop + kUpperH - 30, 44, 14, "LFO");

    // ENV accent tabs
    drawRedTab(g, kUpper[8].x + 5, kUpperTop + kUpperH - 30, 44, 14, "ENV-1");
    drawRedTab(g, kUpper[9].x + 5, kUpperTop + kUpperH - 30, 44, 14, "ENV-2");

    // KYBD labels
    drawRedTab(g, kUpper[6].x + kUpper[6].w - 48, kUpperTop + kUpperH - 30, 42, 14, "KYBD");
    drawRedTab(g, kUpper[8].x + kUpper[8].w - 48, kUpperTop + kUpperH - 30, 42, 14, "KYBD");

    // 9. Bottom edge highlight
    g.setColour(kGrooveDark.withAlpha(0.75f));
    g.drawHorizontalLine(getHeight() - 1, 0, static_cast<float>(getWidth()));
}

// ---------------------------------------------------------------------------
// Resized — place all controls in Jupiter-8 layout
// ---------------------------------------------------------------------------
void Jupiter8Editor::resized()
{
    if (controlsPlaced) return;
    controlsPlaced = true;

    using Knob = HardwareLookAndFeel::Knob;

    const int kY  = kUpperTop + 4;   // top of control area
    const int kH  = kUpperH - 40;    // available height for controls
    const int knobW = 70;            // standard knob cell width
    const int knobH = 80;            // standard knob cell height
    const int faderW = 30;           // fader column width
    const int faderH = 160;          // fader height

    // ======================================================================
    // UPPER ROW
    // ======================================================================

    // --- 0. LFO Section ---------------------------------------------------
    {
        const int sx = kUpper[0].x;
        placeKnob("lfo_rate", { sx + 4, kY, 46, 68 }, Knob::PointerBlack);
        placeKnob("env2_lfo_delay", { sx + 50, kY, 46, 68 }, Knob::PointerBlack);
        placeChoice("lfo_wave", { sx + 14, kY + 90, 70, 68 }, Knob::PointerIvory);
    }

    // --- 1. VCO MODULATOR -------------------------------------------------
    {
        const int sx = kUpper[1].x;
        placeFader("vco_lfo_mod", { sx + 8,  kY, faderW, faderH });
        placeFader("vco_env_mod", { sx + 42, kY, faderW, faderH });
        placeChoice("vco_mod_sw", { sx + 76, kY, 68, 68 }, Knob::PointerIvory);
        placeKnob("pwm",          { sx + 76, kY + 76, 68, 68 }, Knob::PointerBlack);
        placeChoice("pwm_mode",   { sx + 76, kY + 150, 68, 48 }, Knob::PointerIvory);
    }

    // --- 2. VCO-1 ---------------------------------------------------------
    {
        const int sx = kUpper[2].x;
        placeChoice("vco1_range", { sx + 4,  kY, 58, 68 }, Knob::PointerIvory);
        placeChoice("vco1_wave",  { sx + 66, kY, 58, 68 }, Knob::PointerIvory);
        placeKnob("cross_mod",    { sx + 28, kY + 76, 70, 70 }, Knob::PointerBlack);
    }

    // --- 3. VCO-2 ---------------------------------------------------------
    {
        const int sx = kUpper[3].x;
        placeChoice("vco2_range", { sx + 4,  kY, 58, 68 }, Knob::PointerIvory);
        placeKnob("vco2_fine",    { sx + 66, kY, 68, 68 }, Knob::PointerBlack);
        placeChoice("vco2_wave",  { sx + 4,  kY + 76, 58, 68 }, Knob::PointerIvory);
        placeKnob("vco2_sub",     { sx + 66, kY + 76, 68, 68 }, Knob::PointerBlack);
        placeToggle("vco2_low",   { sx + 10, kY + 154, 42, 36 });
        placeToggle("vco2_sync",  { sx + 60, kY + 154, 42, 36 });
    }

    // --- 4. Mixer (VCO-1 / VCO-2 levels) ----------------------------------
    {
        const int sx = kUpper[4].x;
        placeFader("vco1_level", { sx + 8,  kY, faderW, faderH });
        placeFader("vco2_level", { sx + 42, kY, faderW, faderH });
    }

    // --- 5. HPF -----------------------------------------------------------
    {
        const int sx = kUpper[5].x;
        placeFader("hpf_cutoff", { sx + 10, kY, faderW, faderH });
    }

    // --- 6. VCF -----------------------------------------------------------
    {
        const int sx = kUpper[6].x;
        placeKnob("vcf_cutoff",   { sx + 4,   kY, 70, 78 }, Knob::PointerBlack);
        placeKnob("vcf_reso",     { sx + 76,  kY, 70, 78 }, Knob::PointerBlack);
        placeChoice("vcf_slope",  { sx + 150, kY, 28, 56 }, Knob::PointerIvory);
        placeFader("vcf_env_mod", { sx + 10,  kY + 86, faderW, 110 });
        placeChoice("vcf_env_sel",{ sx + 44,  kY + 86, 44, 48 }, Knob::PointerIvory);
        placeFader("vcf_lfo_mod", { sx + 92,  kY + 86, faderW, 110 });
        placeFader("vcf_key",     { sx + 134, kY + 86, faderW, 110 });
    }

    // --- 7. VCA -----------------------------------------------------------
    {
        const int sx = kUpper[7].x;
        placeFader("vca_level", { sx + 10, kY, faderW, faderH });
        placeChoice("vca_lfo",  { sx + 10, kY + faderH + 4, 50, 36 }, Knob::PointerIvory);
    }

    // --- 8. ENV-1 ---------------------------------------------------------
    {
        const int sx = kUpper[8].x;
        const int fw = 28;
        const int gap = 6;
        const int startX = sx + 10;
        placeFader("env1_a", { startX,                    kY, fw, faderH });
        placeFader("env1_d", { startX + (fw + gap),       kY, fw, faderH });
        placeFader("env1_s", { startX + (fw + gap) * 2,   kY, fw, faderH });
        placeFader("env1_r", { startX + (fw + gap) * 3,   kY, fw, faderH });
        placeToggle("env1_key", { startX + 4,  kY + faderH + 4, 42, 32 });
        placeChoice("env1_pol", { startX + 60, kY + faderH + 4, 60, 32 }, Knob::PointerIvory);
    }

    // --- 9. ENV-2 ---------------------------------------------------------
    {
        const int sx = kUpper[9].x;
        const int fw = 28;
        const int gap = 6;
        const int startX = sx + 14;
        placeFader("env2_a", { startX,                    kY, fw, faderH });
        placeFader("env2_d", { startX + (fw + gap),       kY, fw, faderH });
        placeFader("env2_s", { startX + (fw + gap) * 2,   kY, fw, faderH });
        placeFader("env2_r", { startX + (fw + gap) * 3,   kY, fw, faderH });
        placeToggle("env2_key", { startX + 20, kY + faderH + 4, 42, 32 });
    }

    // ======================================================================
    // LOWER ROW
    // ======================================================================
    const int lY = kLowerTop + 20;
    const int lH = kLowerH - 36;

    // --- 0. PORTAMENTO ----------------------------------------------------
    {
        const int sx = kLower[0].x;
        placeToggle("porta_on",   { sx + 8,  lY, 36, 32 });
        placeKnob("porta_time",   { sx + 36, lY, 50, 68 }, Knob::PointerBlack);
    }

    // --- 1. BEND ----------------------------------------------------------
    {
        const int sx = kLower[1].x;
        placeKnob("bend_pitch",  { sx + 4,  lY, 46, 68 }, Knob::PointerBlack);
        placeKnob("bend_filter", { sx + 50, lY, 46, 68 }, Knob::PointerBlack);
    }

    // --- 2. ASSIGN --------------------------------------------------------
    {
        const int sx = kLower[2].x;
        placeChoice("assigner", { sx + 14, lY, 68, 68 }, Knob::PointerIvory);
    }

    // --- 3. ARPEGGIO ------------------------------------------------------
    {
        const int sx = kLower[3].x;
        placeToggle("arp_on",    { sx + 8,   lY,      36, 32 });
        placeKnob("arp_rate",    { sx + 46,  lY,      50, 68 }, Knob::PointerBlack);
        placeChoice("arp_range", { sx + 98,  lY,      46, 68 }, Knob::PointerIvory);
        placeChoice("arp_mode",  { sx + 146, lY,      46, 68 }, Knob::PointerIvory);
    }

    // --- 4. CHORUS --------------------------------------------------------
    {
        const int sx = kLower[4].x;
        placeChoice("chorus",    { sx + 4, lY, 52, 68 }, Knob::PointerIvory);
    }

    // --- 5. MASTER --------------------------------------------------------
    {
        const int sx = kLower[5].x;
        placeKnob("tune",   { sx + 4,   lY, 50, 68 }, Knob::PointerBlack);
        placeKnob("volume", { sx + 56,  lY, 50, 68 }, Knob::PointerBlack);
        // Modulation sub-section
        placeKnob("mod_rise", { sx + 112, lY, 42, 60 }, Knob::PointerBlack);
        placeKnob("mod_vco",  { sx + 154, lY, 42, 60 }, Knob::PointerBlack);
    }

    // --- 6. MOD -----------------------------------------------------------
    {
        const int sx = kLower[6].x;
        placeKnob("mod_vcf",    { sx + 10, lY, 50, 68 }, Knob::PointerBlack);
    }
}
