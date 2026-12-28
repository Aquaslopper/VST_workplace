#include "CrimsonDemonEditor.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr int kEditorWidth = 1000;
constexpr int kEditorHeight = 470;
constexpr int kHeaderH = 42;

const juce::Colour kMegumin  { 0xFFE44C35 };
const juce::Colour kDarkness { 0xFFF2C14E };
const juce::Colour kAqua     { 0xFF4EA8E0 };
const juce::Colour kKazuma   { 0xFF63B34C };
const juce::Colour kSkyTop   { 0xFF0B1026 };
const juce::Colour kSkyBottom{ 0xFF160B12 };

juce::Rectangle<int> cell(int x, int y, int w = 56, int h = 82) noexcept
{
    return { x, y, w, h };
}
} // namespace

CrimsonDemonEditor::CrimsonDemonEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}),
      proc(processorRef)
{
    for (auto* p : processorRef.getParameters())
    {
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            params[withId->paramID] = p;
    }

    placeAllControls();
    setSize(kEditorWidth, kEditorHeight);
}

CrimsonDemonEditor::~CrimsonDemonEditor() = default;

void CrimsonDemonEditor::placeAllControls()
{
    using Knob = HardwareLookAndFeel::Knob;

    const auto place = [this](const char* id, const char* label, juce::Rectangle<int> bounds, Knob style)
    {
        auto it = params.find(id);
        if (it != params.end())
            placeControl(*it->second, label, bounds, style);
    };

    // Megumin — oscillators and Explosion.
    place("osc1_wave", "WAVE", cell(38, 74), Knob::SilverRed);
    place("osc1_semi", "SEMI", cell(100, 74), Knob::SilverRed);
    place("osc1_level", "LEVEL", cell(162, 74), Knob::SilverRed);
    place("osc2_wave", "WAVE", cell(224, 74), Knob::SilverRed);
    place("osc2_semi", "SEMI", cell(38, 168), Knob::SilverRed);
    place("osc2_fine", "FINE", cell(100, 168), Knob::SilverRed);
    place("osc2_level", "LEVEL", cell(162, 168), Knob::SilverRed);
    place("detonate", "DETONATE", cell(224, 168), Knob::SilverRed);

    // Darkness — guard filter.
    place("flt_cutoff", "CUTOFF", cell(302, 74, 76), Knob::PointerIvory);
    place("flt_reso", "RESO", cell(390, 74, 76), Knob::PointerIvory);
    place("flt_keytrk", "KEY TRK", cell(302, 168, 76), Knob::PointerIvory);
    place("flt_env", "ENV AMT", cell(390, 168, 76), Knob::PointerIvory);

    // Aqua — blessing chorus.
    place("cho_rate", "RATE", cell(530, 74, 52), Knob::PointerBlue);
    place("cho_depth", "DEPTH", cell(586, 74, 52), Knob::PointerBlue);
    place("cho_mix", "MIX", cell(642, 74, 52), Knob::PointerBlue);

    // Kazuma — luck envelope and master.
    place("env_att", "ATTACK", cell(720, 74), Knob::FlutedSilver);
    place("env_dec", "DECAY", cell(800, 74), Knob::FlutedSilver);
    place("env_sus", "SUSTAIN", cell(880, 74), Knob::FlutedSilver);
    place("env_rel", "RELEASE", cell(720, 168), Knob::FlutedSilver);
    place("glide", "GLIDE", cell(800, 168), Knob::FlutedSilver);
    place("volume", "VOLUME", cell(880, 168), Knob::FlutedSilver);
}

void CrimsonDemonEditor::paint(juce::Graphics& g)
{
    BasePluginEditor::paint(g);

    const auto bounds = getLocalBounds();

    // Night-sky wash over the shared brushed panel.
    juce::ColourGradient sky(kSkyTop, 0.0f, 0.0f, kSkyBottom, 0.0f, static_cast<float>(getHeight()), false);
    g.setGradientFill(sky);
    g.fillRect(bounds.withTop(kHeaderH));

    // Faint Crimson Demon magic circle behind the party modules.
    const juce::Point<float> circleCentre(500.0f, 163.0f);
    g.setColour(juce::Colours::white.withAlpha(0.04f));
    g.drawEllipse(428.0f, 91.0f, 144.0f, 144.0f, 1.0f);
    g.drawEllipse(444.0f, 107.0f, 112.0f, 112.0f, 1.0f);
    for (int i = 0; i < 8; ++i)
    {
        const float a = static_cast<float>(i) * juce::MathConstants<float>::pi / 4.0f;
        g.drawLine(circleCentre.x + std::cos(a) * 34.0f, circleCentre.y + std::sin(a) * 34.0f,
                   circleCentre.x + std::cos(a) * 70.0f, circleCentre.y + std::sin(a) * 70.0f, 1.0f);
    }

    // Deterministic starfield.
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    uint32_t starRng = 0x5A17C0DEu;
    for (int i = 0; i < 80; ++i)
    {
        starRng ^= starRng << 13;
        starRng ^= starRng >> 17;
        starRng ^= starRng << 5;
        const int sx = 14 + static_cast<int>((starRng >> 8) % static_cast<uint32_t>(bounds.getWidth() - 28));
        starRng ^= starRng << 13;
        starRng ^= starRng >> 17;
        starRng ^= starRng << 5;
        const int sy = kHeaderH + 6
                     + static_cast<int>((starRng >> 8) % static_cast<uint32_t>(bounds.getHeight() - kHeaderH - 12));
        g.fillEllipse(static_cast<float>(sx), static_cast<float>(sy), 1.5f, 1.5f);
    }

    // Module boxes with character-coloured titles.
    hardware().drawModuleBox(g, "", 30, 66, 250, 194, 86);
    hardware().drawModuleBox(g, "", 290, 66, 220, 194, 96);
    hardware().drawModuleBox(g, "", 520, 66, 180, 194, 84);
    hardware().drawModuleBox(g, "", 710, 66, 260, 194, 84);

    const auto title = [this, &g](juce::Colour colour, const char* text, int x, int w)
    {
        g.setColour(colour);
        g.setFont(hardware().makeBoldFont(11.5f));
        g.drawText(text, x, 49, w, 17, juce::Justification::centred, false);
    };
    title(kMegumin, "MEGUMIN", 30, 250);
    title(kDarkness, "DARKNESS", 290, 220);
    title(kAqua, "AQUA", 520, 180);
    title(kKazuma, "KAZUMA", 710, 260);

    // Party emblems.
    const juce::Rectangle<float> emblemAreas[4] = {
        { 40.0f, 284.0f, 60.0f, 60.0f },
        { 110.0f, 284.0f, 60.0f, 60.0f },
        { 180.0f, 284.0f, 60.0f, 60.0f },
        { 250.0f, 284.0f, 60.0f, 60.0f },
    };
    const char* emblemNames[4] = { "AQUA", "MEGUMIN", "DARKNESS", "KAZUMA" };
    const juce::Colour emblemCols[4] = { kAqua, kMegumin, kDarkness, kKazuma };
    for (int i = 0; i < 4; ++i)
    {
        drawEmblem(g, emblemAreas[i], i);
        g.setColour(emblemCols[i]);
        g.setFont(hardware().makeBoldFont(9.5f));
        g.drawText(emblemNames[i], emblemAreas[i].getX() - 10.0f, 348.0f,
                   emblemAreas[i].getWidth() + 20.0f, 14.0f, juce::Justification::centred, false);
    }

    // Party voice lamps.
    g.setColour(juce::Colour(0xFF9F9A8E));
    g.setFont(hardware().makeBoldFont(9.5f));
    g.drawText("PARTY", 340, 284, 260, 14, juce::Justification::centred, false);

    const uint32_t mask = proc.getActiveVoiceMask();
    for (int i = 0; i < 8; ++i)
    {
        const bool lit = (mask & (1u << static_cast<uint32_t>(i))) != 0u;
        const float lx = 352.0f + static_cast<float>(i % 4) * 62.0f;
        const float ly = 306.0f + static_cast<float>(i / 4) * 34.0f;
        hardware().drawIndicatorLamp(g, { lx, ly, 16.0f, 16.0f }, lit, emblemCols[i % 4]);
    }

    // Amber oscilloscope.
    hardware().drawOscilloscope(g, { 640.0f, 284.0f, 330.0f, 92.0f },
                                scopeSamples.data(), static_cast<int>(scopeSamples.size()));

    g.setColour(juce::Colour(0xFF9F9A8E));
    g.setFont(hardware().makeMediumFont(9.5f));
    g.drawText("EXPLOSION!", 640, 386, 330, 14, juce::Justification::centred, false);
    g.drawText("BELZERG - CRIMSON DEMON PARTY", 640, 402, 330, 14, juce::Justification::centred, false);
}

void CrimsonDemonEditor::drawEmblem(juce::Graphics& g, juce::Rectangle<float> b, int index) const
{
    const juce::Colour cols[4] = { kAqua, kMegumin, kDarkness, kKazuma };
    const juce::Colour col = cols[index];
    const juce::Point<float> c = b.getCentre();
    const float r = juce::jmin(b.getWidth(), b.getHeight()) * 0.34f;

    g.setColour(col.withAlpha(0.16f));
    g.fillEllipse(c.x - r * 1.4f, c.y - r * 1.4f, r * 2.8f, r * 2.8f);

    juce::Path p;
    switch (index)
    {
        case 0: // Aqua: water molecule (oxygen + two hydrogen).
        {
            g.setColour(col);
            g.fillEllipse(c.x - r * 0.45f, c.y - r * 0.45f, r * 0.9f, r * 0.9f);
            g.setColour(col.withAlpha(0.8f));
            g.fillEllipse(c.x - r * 1.05f, c.y - r * 0.22f, r * 0.5f, r * 0.5f);
            g.fillEllipse(c.x + r * 0.55f, c.y - r * 0.22f, r * 0.5f, r * 0.5f);
            g.setColour(col.darker(0.35f));
            g.drawLine(c.x - r * 0.58f, c.y - r * 0.08f, c.x - r * 0.85f, c.y - r * 0.08f, 1.5f);
            g.drawLine(c.x + r * 0.58f, c.y - r * 0.08f, c.x + r * 0.85f, c.y - r * 0.08f, 1.5f);
            break;
        }

        case 1: // Megumin: explosion starburst.
        {
            constexpr int spikes = 12;
            for (int i = 0; i <= spikes * 2; ++i)
            {
                const float a = static_cast<float>(i) * juce::MathConstants<float>::pi / static_cast<float>(spikes);
                const float rr = (i % 2 == 0) ? r * 1.15f : r * 0.42f;
                const juce::Point<float> pt(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr);
                if (i == 0)
                    p.startNewSubPath(pt);
                else
                    p.lineTo(pt);
            }
            p.closeSubPath();
            g.setColour(col);
            g.fillPath(p);
            g.setColour(juce::Colours::white.withAlpha(0.55f));
            g.fillEllipse(c.x - r * 0.28f, c.y - r * 0.28f, r * 0.56f, r * 0.56f);
            break;
        }

        case 2: // Darkness: shield.
        {
            p.startNewSubPath(c.x, c.y - r * 1.1f);
            p.lineTo(c.x + r * 0.85f, c.y - r * 0.65f);
            p.lineTo(c.x + r * 0.85f, c.y + r * 0.25f);
            p.quadraticTo(c.x + r * 0.85f, c.y + r * 0.85f, c.x, c.y + r * 1.15f);
            p.quadraticTo(c.x - r * 0.85f, c.y + r * 0.85f, c.x - r * 0.85f, c.y + r * 0.25f);
            p.lineTo(c.x - r * 0.85f, c.y - r * 0.65f);
            p.closeSubPath();
            g.setColour(col);
            g.fillPath(p);
            g.setColour(col.darker(0.45f));
            g.strokePath(p, juce::PathStrokeType(1.6f));
            break;
        }

        default: // Kazuma: two-leaf sprout.
        {
            p.startNewSubPath(c.x, c.y + r * 1.0f);
            p.quadraticTo(c.x, c.y - r * 0.2f, c.x, c.y - r * 1.05f);
            g.setColour(col.darker(0.3f));
            g.strokePath(p, juce::PathStrokeType(1.8f));

            juce::Path leafL;
            leafL.startNewSubPath(c.x, c.y - r * 0.1f);
            leafL.quadraticTo(c.x - r * 0.9f, c.y - r * 0.5f, c.x - r * 0.85f, c.y - r * 0.95f);
            leafL.quadraticTo(c.x - r * 0.35f, c.y - r * 0.9f, c.x, c.y - r * 0.1f);

            juce::Path leafR;
            leafR.startNewSubPath(c.x, c.y - r * 0.1f);
            leafR.quadraticTo(c.x + r * 0.9f, c.y - r * 0.5f, c.x + r * 0.85f, c.y - r * 0.95f);
            leafR.quadraticTo(c.x + r * 0.35f, c.y - r * 0.9f, c.x, c.y - r * 0.1f);

            g.setColour(col);
            g.fillPath(leafL);
            g.fillPath(leafR);
            break;
        }
    }
}

void CrimsonDemonEditor::resized()
{
    BasePluginEditor::resized();
}

void CrimsonDemonEditor::refreshMeters()
{
    const int head = proc.getScopeHead();
    for (int i = 0; i < PluginProcessor::scopeCapacity; ++i)
    {
        const int index = (head + i) & (PluginProcessor::scopeCapacity - 1);
        scopeSamples[static_cast<size_t>(i)] = proc.getScopeSample(index);
    }

    repaint(640, 284, 330, 92);
    repaint(340, 284, 260, 76);
    repaint(30, 284, 280, 80);
}
