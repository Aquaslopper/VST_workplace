#include "SpaceEchoEditor.h"
#include "SpaceEchoDSP.h"
#include <array>
#include <cmath>
#include <utility>

namespace
{
constexpr int kPanelWidth = 740;
constexpr int kPanelHeight = 386;

const juce::Rectangle<float> kVuBounds { 126.0f, 82.0f, 104.0f, 64.0f };
const juce::Rectangle<float> kPeakLampBounds { 170.0f, 152.0f, 16.0f, 16.0f };
const juce::Rectangle<int> kMetersRepaintBounds { 120, 78, 116, 108 };
const juce::Rectangle<int> kHeadsRepaintBounds { 526, 200, 196, 94 };
} // namespace

SpaceEchoEditor::SpaceEchoEditor(PluginProcessor& owner)
    : BasePluginEditor(owner, CustomPanel{}),
      spaceEchoProcessor(owner)
{
    auto& tree = spaceEchoProcessor.getValueTreeState();

    const SwitchSpec toggleSpec { "direct_dry", Type::Toggle, Finish::Graphite };

    if (auto* p = tree.getParameter("input_drive"))
        placeControl(*p, "Input Drive", { 22, 74, 96, 104 }, Knob::PointerBrown);

    if (auto* p = tree.getParameter("tape_age"))
        placeControl(*p, "Tape Age", { 22, 194, 96, 104 }, Knob::PointerIvory);

    if (auto* p = tree.getParameter("direct_dry"))
        placeControl(*p, "Direct Dry", { 130, 198, 96, 96 }, Knob::Standard, &toggleSpec);

    if (auto* p = tree.getParameter("mode"))
        placeControl(*p, "Mode (1-12)", { 262, 74, 118, 116 }, Knob::SilverRed);

    if (auto* p = tree.getParameter("repeat_rate"))
        placeControl(*p, "Repeat Rate", { 386, 74, 118, 116 }, Knob::PointerBlack);

    if (auto* p = tree.getParameter("intensity"))
        placeControl(*p, "Intensity", { 256, 202, 86, 104 }, Knob::PointerBrown);

    if (auto* p = tree.getParameter("bass"))
        placeControl(*p, "Bass", { 344, 202, 80, 104 }, Knob::Standard);

    if (auto* p = tree.getParameter("treble"))
        placeControl(*p, "Treble", { 426, 202, 80, 104 }, Knob::Standard);

    if (auto* p = tree.getParameter("echo_vol"))
        placeControl(*p, "Echo Vol", { 528, 76, 94, 108 }, Knob::PointerIvory);

    if (auto* p = tree.getParameter("reverb_vol"))
        placeControl(*p, "Reverb Vol", { 624, 76, 94, 108 }, Knob::PointerIvory);

    setSize(kPanelWidth, kPanelHeight);
}

void SpaceEchoEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    auto& ui = hardware();

    // Corner chassis screws
    ui.drawScrew(g, 11.0f, 52.0f, 4.2f);
    ui.drawScrew(g, static_cast<float>(kPanelWidth) - 11.0f, 52.0f, 4.2f);
    ui.drawScrew(g, 11.0f, static_cast<float>(kPanelHeight) - 11.0f, 4.2f);
    ui.drawScrew(g, static_cast<float>(kPanelWidth) - 11.0f, static_cast<float>(kPanelHeight) - 11.0f, 4.2f);

    // Three hardware module sections
    ui.drawModuleBox(g, "INPUT & TAPE", 16, 66, 224, 298);
    ui.drawModuleBox(g, "RE-201 ECHO & EQ", 252, 66, 260, 298);
    ui.drawModuleBox(g, "SPRING & HEADS", 524, 66, 200, 298);

    // Live VU meter + Peak overload lamp
    ui.drawVUMeter(g, kVuBounds, displayedVu);
    ui.drawIndicatorLamp(g, kPeakLampBounds, displayedPeak, juce::Colour(0xFFE84A4A));
    g.setColour(juce::Colour(0xFFA29D90));
    g.setFont(ui.makeMediumFont(10.0f));
    g.drawText("PEAK", 154, 170, 48, 14, juce::Justification::centred, false);

    // Recessed Tape Head Matrix box
    const juce::Rectangle<float> headPanel(536.0f, 202.0f, 176.0f, 76.0f);
    g.setColour(juce::Colour(0xFF141311));
    g.fillRoundedRectangle(headPanel, 4.0f);
    g.setColour(juce::Colour(0xFF494741).withAlpha(0.55f));
    g.drawRoundedRectangle(headPanel, 4.0f, 1.0f);

    const auto cfg = space_echo::kModeTable[static_cast<std::size_t>(juce::jlimit(0, 11, displayedMode))];
    const std::array<std::pair<const char*, bool>, 4> lamps {{
        { "H1", cfg.head1 },
        { "H2", cfg.head2 },
        { "H3", cfg.head3 },
        { "REV", cfg.reverb }
    }};

    for (std::size_t i = 0; i < lamps.size(); ++i)
    {
        const float cx = 560.0f + static_cast<float>(i) * 42.0f;
        const juce::Colour lampCol = (i == 3) ? juce::Colour(0xFFD9953B) : juce::Colour(0xFF48B872);
        ui.drawIndicatorLamp(g, { cx - 8.0f, 218.0f, 16.0f, 16.0f }, lamps[i].second, lampCol);
        g.setColour(lamps[i].second ? juce::Colour(0xFFE5E0D5) : juce::Colour(0xFF8A8579));
        g.setFont(ui.makeBoldFont(10.5f));
        g.drawText(lamps[i].first, static_cast<int>(cx) - 16, 240, 32, 16, juce::Justification::centred, false);
    }

    g.setColour(juce::Colour(0xFF9F9A8E));
    g.setFont(ui.makeRegularFont(10.0f));
    g.drawText("TAPE HEAD MONITOR", 536, 258, 176, 14, juce::Justification::centred, false);

    // Vintage ventilation slots below the head monitor
    ui.drawVentGrille(g, { 544.0f, 298.0f, 160.0f, 44.0f });
}

void SpaceEchoEditor::resized()
{
    BasePluginEditor::resized();
}

void SpaceEchoEditor::refreshMeters()
{
    const float nextVu = spaceEchoProcessor.getVuLevel();
    const bool nextPeak = spaceEchoProcessor.isPeakLit();
    const int nextMode = spaceEchoProcessor.getCurrentModeIndex();

    if (std::abs(nextVu - displayedVu) > 0.004f || nextPeak != displayedPeak)
    {
        displayedVu = nextVu;
        displayedPeak = nextPeak;
        repaint(kMetersRepaintBounds);
    }

    if (nextMode != displayedMode)
    {
        displayedMode = nextMode;
        repaint(kHeadsRepaintBounds);
    }
}
