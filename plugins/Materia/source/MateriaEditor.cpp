#include "MateriaEditor.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int kEditorW = 920;
constexpr int kEditorH = 540;
constexpr int kSlotY = 54;
constexpr int kSlotH = 344;
constexpr int kSlotW = 210;
constexpr int kMasterY = 406;
constexpr int kMasterH = 118;

// FFVII default window corner colours (researched: Config menu stores
// one RGB per corner; defaults TL 0/88/176, TR 0/0/80, BL 0/0/128,
// BR 0/0/32). Bilinear interpolation reproduces the four-corner blend.
struct Corner { float r, g, b; };
constexpr Corner kTL { 0.0f, 88.0f, 176.0f };
constexpr Corner kTR { 0.0f, 0.0f, 80.0f };
constexpr Corner kBL { 0.0f, 0.0f, 128.0f };
constexpr Corner kBR { 0.0f, 0.0f, 32.0f };

juce::Colour bilinear(float u, float v, float brighten) noexcept
{
    const float rT = kTL.r + (kTR.r - kTL.r) * u;
    const float gT = kTL.g + (kTR.g - kTL.g) * u;
    const float bT = kTL.b + (kTR.b - kTL.b) * u;
    const float rB = kBL.r + (kBR.r - kBL.r) * u;
    const float gB = kBL.g + (kBR.g - kBL.g) * u;
    const float bB = kBL.b + (kBR.b - kBL.b) * u;
    const auto clamp255 = [brighten](float c) { return juce::jlimit(0.0f, 255.0f, c * brighten); };
    return juce::Colour(static_cast<uint8_t>(clamp255(rT + (rB - rT) * v)),
                        static_cast<uint8_t>(clamp255(gT + (gB - gT) * v)),
                        static_cast<uint8_t>(clamp255(bT + (bB - bT) * v)));
}

void fillWindowGradient(juce::Graphics& g, juce::Rectangle<int> rect, float brighten)
{
    constexpr int cell = 6;
    const auto clip = g.getClipBounds();
    for (int y = rect.getY(); y < rect.getBottom(); y += cell)
    {
        const int h = juce::jmin(cell, rect.getBottom() - y);
        const float v = rect.getHeight() > 1 ? static_cast<float>(y - rect.getY()) / rect.getHeight() : 0.0f;
        for (int x = rect.getX(); x < rect.getRight(); x += cell)
        {
            if (!clip.intersects(juce::Rectangle<int> { x, y, cell, cell }))
                continue;
            const int w = juce::jmin(cell, rect.getRight() - x);
            const float u = rect.getWidth() > 1 ? static_cast<float>(x - rect.getX()) / rect.getWidth() : 0.0f;
            g.setColour(bilinear(u + 0.5f * cell / static_cast<float>(juce::jmax(1, rect.getWidth())),
                                 v + 0.5f * cell / static_cast<float>(juce::jmax(1, rect.getHeight())), brighten));
            g.fillRect(x, y, w, h);
        }
    }
}

void drawFfWindow(juce::Graphics& g, juce::Rectangle<int> rect, float brighten = 1.0f)
{
    // Drop shadow, bright bevel line, gradient fill, inner dark line.
    g.setColour(juce::Colour(0xFF000010).withAlpha(0.45f));
    g.fillRect(rect.translated(0, 3));
    g.setColour(juce::Colour(0xFFECEEF2));
    g.fillRect(rect);
    fillWindowGradient(g, rect.reduced(2), brighten);
    g.setColour(juce::Colour(0xFF06062E).withAlpha(0.85f));
    g.drawRect(rect.reduced(2), 1);
}

void drawFfText(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> rect,
                juce::Font font, juce::Justification just = juce::Justification::centred,
                juce::Colour colour = juce::Colour(0xFFFFFFFF))
{
    g.setFont(font);
    g.setColour(juce::Colour(0xFF000028).withAlpha(0.9f));
    g.drawText(text, rect.translated(1, 1), just, false);
    g.setColour(colour);
    g.drawText(text, rect, just, false);
}

juce::Colour orbColour(int type) noexcept
{
    switch (type)
    {
        case 1: return juce::Colour(0xFFE2483D); // Fire
        case 2: return juce::Colour(0xFFF2C230); // Bolt
        case 3: return juce::Colour(0xFF3E9BE0); // Water
        case 4: return juce::Colour(0xFF57C79A); // Wind
        case 5: return juce::Colour(0xFF9ADCF2); // Ice
        case 6: return juce::Colour(0xFFB07B45); // Earth
        case 7: return juce::Colour(0xFFE8D48A); // Holy
        default: return juce::Colour(0xFF2A2A3A); // Empty socket
    }
}

const char* orbCode(int type) noexcept
{
    switch (type)
    {
        case 1: return "FIR";
        case 2: return "BLT";
        case 3: return "WTR";
        case 4: return "WND";
        case 5: return "ICE";
        case 6: return "ERT";
        case 7: return "HOL";
        default: return "";
    }
}

int slotX(int slot) noexcept
{
    constexpr int xs[4] { 16, 234, 476, 694 };
    return xs[slot];
}

void drawOrb(juce::Graphics& g, float cx, float cy, float r, int type, bool supported, const juce::Font& codeFont)
{
    if (supported)
    {
        g.setColour(juce::Colour(0xFF5AA2FF).withAlpha(0.85f));
        g.drawEllipse(cx - r - 5.0f, cy - r - 5.0f, (r + 5.0f) * 2.0f, (r + 5.0f) * 2.0f, 2.5f);
    }

    if (type == 0)
    {
        // Empty materia socket: dark ring with socket holes.
        g.setColour(juce::Colour(0xFF0A0A2E));
        g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.setColour(juce::Colour(0xFFECEEF2));
        g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 2.0f);
        g.setColour(juce::Colour(0xFF7A86B8));
        for (int i = 0; i < 8; ++i)
        {
            const float a = static_cast<float>(i) * juce::MathConstants<float>::pi * 0.25f;
            const float hx = cx + std::cos(a) * r * 0.62f;
            const float hy = cy + std::sin(a) * r * 0.62f;
            g.fillEllipse(hx - 2.5f, hy - 2.5f, 5.0f, 5.0f);
        }
        g.setColour(juce::Colour(0xFF4A5878));
        g.fillEllipse(cx - r * 0.3f, cy - r * 0.3f, r * 0.6f, r * 0.6f);
        return;
    }

    const auto base = orbColour(type);
    g.setColour(base.withAlpha(0.30f));
    g.fillEllipse(cx - r - 4.0f, cy - r - 4.0f, (r + 4.0f) * 2.0f, (r + 4.0f) * 2.0f);
    g.setColour(base);
    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);

    // Sphere shading: stacked offset highlights, darkened lower rim.
    for (int i = 12; i >= 1; --i)
    {
        const float t = static_cast<float>(i) / 12.0f;
        const float rr = r * (0.25f + 0.75f * t);
        g.setColour(juce::Colour(0xFFFFFFFF).withAlpha(0.055f * (1.0f - t) + 0.01f));
        g.fillEllipse(cx - r * 0.38f - rr, cy - r * 0.42f - rr, rr * 2.0f, rr * 2.0f);
    }
    g.setColour(base.darker(0.45f).withAlpha(0.55f));
    g.fillEllipse(cx - r * 0.95f, cy + r * 0.35f, r * 1.9f, r * 1.1f);
    g.setColour(juce::Colour(0xFFFFFFFF).withAlpha(0.85f));
    g.fillEllipse(cx - r * 0.55f, cy - r * 0.62f, r * 0.42f, r * 0.3f);

    g.setColour(base.brighter(0.65f));
    g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 2.0f);
    g.setColour(juce::Colour(0xFFFFFFFF).withAlpha(0.9f));
    g.drawEllipse(cx - r + 2.0f, cy - r + 2.0f, (r - 2.0f) * 2.0f, (r - 2.0f) * 2.0f, 1.0f);

    const bool lightOrb = base.getBrightness() > 0.72f;
    drawFfText(g, orbCode(type),
               juce::Rectangle<int>(static_cast<int>(cx - r), static_cast<int>(cy - 9.0f),
                                    static_cast<int>(r * 2.0f), 18),
               codeFont, juce::Justification::centred,
               lightOrb ? juce::Colour(0xFF101048) : juce::Colour(0xFFFFFFFF));
}

// FFVII-style push button: mini window surface with bevel + label.
class FfButton final : public juce::Component
{
public:
    FfButton(PluginProcessor& p, HardwareLookAndFeel& look, const juce::String& paramId,
             const juce::String& label, bool isLimit)
        : proc(p), ui(look), id(paramId), text(label), limit(isLimit)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds();
        auto* param = proc.findParam(id);
        const bool on = param != nullptr && param->getValue() >= 0.5f;

        drawFfWindow(g, b, on ? 1.35f : 1.0f);

        juce::Colour textColour(0xFFECEEF2);
        if (limit)
        {
            if (proc.isLimitActive())
                textColour = juce::Colour(0xFFFFD24A);
            else if (proc.getLimitMeter() < 0.02f)
                textColour = juce::Colour(0xFFECEEF2).withAlpha(0.45f);
        }
        else if (on)
        {
            textColour = juce::Colour(0xFF8FC2FF);
        }

        drawFfText(g, limit && proc.isLimitActive() ? "LIMIT BREAK!" : text, b.reduced(4),
                   ui.makeBoldFont(limit ? 15.0f : 11.0f),
                   juce::Justification::centred, textColour);
    }

    void mouseDown(const juce::MouseEvent&) override
    {
        auto* param = proc.findParam(id);
        const bool on = param != nullptr && param->getValue() >= 0.5f;
        proc.setBoolParam(id, !on);
        repaint();
    }

private:
    PluginProcessor& proc;
    HardwareLookAndFeel& ui;
    juce::String id;
    juce::String text;
    bool limit;
};
} // namespace

MateriaEditor::MateriaEditor(PluginProcessor& processorRef)
    : BasePluginEditor(processorRef, CustomPanel {}), proc(processorRef)
{
    const auto& names = PluginProcessor::orbChoiceNames();

    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        orbBoxes[s] = std::make_unique<juce::ComboBox>();
        auto& box = *orbBoxes[s];
        box.addItemList(names, 1);
        box.setSelectedId(proc.getOrb(i) + 1, juce::dontSendNotification);
        box.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xFF05056E));
        box.setColour(juce::ComboBox::textColourId, juce::Colour(0xFFFFFFFF));
        box.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xFFECEEF2));
        box.setColour(juce::ComboBox::arrowColourId, juce::Colour(0xFFFFFFFF));
        box.onChange = [this, i] {
            if (auto* p = proc.findParam("orb_" + juce::String(i + 1)))
            {
                const float norm = static_cast<float>(orbBoxes[static_cast<size_t>(i)]->getSelectedId() - 1)
                                 / static_cast<float>(PluginProcessor::orbChoiceNames().size() - 1);
                p->beginChangeGesture();
                p->setValueNotifyingHost(norm);
                p->endChangeGesture();
            }
        };
        addAndMakeVisible(box);

        if (auto* p = proc.findParam("orb_" + juce::String(i + 1)))
            p->addListener(this);
    }

    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
    {
        const auto n = juce::String(i + 1);
        const auto x = slotX(i);
        auto knob = [this](const juce::String& id, const juce::String& label, juce::Rectangle<int> bounds) {
            if (auto* p = proc.findParam(id))
                placeControl(*p, label, bounds);
        };
        knob("amt_" + n, "AMOUNT", { x + 12, kSlotY + 140, 93, 92 });
        knob("time_" + n, "TIME", { x + 105, kSlotY + 140, 93, 92 });
        knob("tone_" + n, "TONE", { x + 12, kSlotY + 238, 93, 92 });
        knob("lvl_" + n, "LEVEL", { x + 105, kSlotY + 238, 93, 92 });
    }

    auto masterKnob = [this](const char* id, const char* label, int x) {
        if (auto* p = proc.findParam(id))
            placeControl(*p, label, { x, kMasterY + 12, 100, 98 });
    };
    masterKnob("hpf", "HPF", 540);
    masterKnob("mix", "MIX", 644);
    masterKnob("output", "OUTPUT", 748);

    limitButton = std::make_unique<FfButton>(proc, hardware(), "limit_break", "LIMIT BREAK", true);
    addAndMakeVisible(*limitButton);

    linkButtons[0] = std::make_unique<FfButton>(proc, hardware(), "link_a", "SUPPORT", false);
    linkButtons[1] = std::make_unique<FfButton>(proc, hardware(), "link_b", "SUPPORT", false);
    addAndMakeVisible(*linkButtons[0]);
    addAndMakeVisible(*linkButtons[1]);

    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
        updateSlotEnabled(i);

    setOpaque(true);
    setSize(kEditorW, kEditorH);
}

MateriaEditor::~MateriaEditor()
{
    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
        if (auto* p = proc.findParam("orb_" + juce::String(i + 1)))
            p->removeListener(this);
    linkButtons = {};
    limitButton.reset();
}

void MateriaEditor::parameterValueChanged(int, float)
{
    // The message index is not the slot; mark all and let the timer sync
    // only boxes whose selection actually differs.
    for (auto& dirty : orbDirty)
        dirty.store(true, std::memory_order_release);
}

void MateriaEditor::updateSlotEnabled(int slot)
{
    const auto s = static_cast<size_t>(slot);
    const int type = proc.getOrb(slot);
    lastType[s] = type;
    const auto n = juce::String(slot + 1);
    const bool empty = type == 0;
    const bool timeIrrelevant = empty || type == 1 || type == 7; // Fire, Holy
    if (auto* p = proc.findParam("amt_" + n)) setControlEnabled(*p, !empty);
    if (auto* p = proc.findParam("time_" + n)) setControlEnabled(*p, !timeIrrelevant);
    if (auto* p = proc.findParam("tone_" + n)) setControlEnabled(*p, !empty);
    if (auto* p = proc.findParam("lvl_" + n)) setControlEnabled(*p, !empty);
}

juce::String MateriaEditor::hintText(int slot, int type) const
{
    const auto n = juce::String(slot + 1);
    double timeMs = 800.0;
    if (auto* f = dynamic_cast<juce::AudioParameterFloat*>(proc.findParam("time_" + n)))
        timeMs = static_cast<double>(f->get());

    juce::String hint;
    switch (type)
    {
        case 1: hint = "DRIVE - AMT = GAIN"; break;
        case 2: hint = "FEEDBACK - TIME = MS"; break;
        case 3: hint = "CHORUS - RATE " + juce::String(PluginProcessor::timeMsToHz(timeMs, 0.05, 8.0), 2) + " HZ"; break;
        case 4: hint = "PHASER - RATE " + juce::String(PluginProcessor::timeMsToHz(timeMs, 0.05, 6.0), 2) + " HZ"; break;
        case 5: hint = "GATE - RATE " + juce::String(PluginProcessor::timeMsToHz(timeMs, 0.1, 20.0), 1) + " HZ"; break;
        case 6: hint = "CRUSH - HOLD " + juce::String(static_cast<int>(PluginProcessor::timeMsToHz(timeMs, 200.0, 20000.0))) + " HZ"; break;
        case 7: hint = "TILT - 50% = FLAT"; break;
        default: hint = "NO ORB EQUIPPED"; break;
    }

    const bool secondInPair = (slot % 2) == 1;
    if (secondInPair && type != 0)
    {
        if (auto* link = proc.findParam(slot == 1 ? "link_a" : "link_b"))
            if (link->getValue() >= 0.5f && proc.getOrb(slot - 1) != 0)
                hint += "  + SUPPORT";
    }
    return hint;
}

void MateriaEditor::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();

    // Full-window four-corner gradient + bevel.
    drawFfWindow(g, bounds, 1.0f);

    // Header title (the shared preset bar sits centre; keep clear of it).
    drawFfText(g, "MATERIA CHAIN", { 16, 6, 230, 30 },
               hardware().makeBoldFont(17.0f), juce::Justification::centredLeft);
    drawFfText(g, "AUDIO PLUGIN PROJECT", { 16, 32, 230, 14 },
               hardware().makeRegularFont(8.5f), juce::Justification::centredLeft,
               juce::Colour(0xFFECEEF2).withAlpha(0.75f));

    const auto codeFont = hardware().makeBoldFont(13.0f);

    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        const int x = slotX(i);
        const juce::Rectangle<int> win { x, kSlotY, kSlotW, kSlotH };
        drawFfWindow(g, win, 1.18f);

        const int type = proc.getOrb(i);
        drawFfText(g, "SLOT " + juce::String(i + 1), { x + 12, kSlotY + 8, 90, 16 },
                   hardware().makeBoldFont(11.0f), juce::Justification::centredLeft);

        const bool secondInPair = (i % 2) == 1;
        bool supported = false;
        if (secondInPair && type != 0 && proc.getOrb(i - 1) != 0)
        {
            if (auto* link = proc.findParam(i == 1 ? "link_a" : "link_b"))
                supported = link->getValue() >= 0.5f;
        }

        drawOrb(g, static_cast<float>(x + kSlotW / 2), kSlotY + 54.0f, 30.0f, type, supported, codeFont);

        const auto hintColour = supported ? juce::Colour(0xFF8FC2FF) : juce::Colour(0xFFECEEF2).withAlpha(0.85f);
        drawFfText(g, hintText(i, type), { x + 8, kSlotY + 118, kSlotW - 16, 14 },
                   hardware().makeRegularFont(9.5f), juce::Justification::centred, hintColour);
        (void) s;
    }

    // Joined-pair link bars between the slot windows.
    for (int pair = 0; pair < 2; ++pair)
    {
        const int cx = (pair == 0) ? 230 : 690;
        auto* link = proc.findParam(pair == 0 ? "link_a" : "link_b");
        const bool on = link != nullptr && link->getValue() >= 0.5f
                     && proc.getOrb(pair * 2) != 0 && proc.getOrb(pair * 2 + 1) != 0;
        const juce::Rectangle<int> bar { cx - 4, kSlotY + 44, 8, 24 };
        g.setColour(juce::Colour(0xFF101038));
        g.fillRect(bar);
        g.setColour(on ? juce::Colour(0xFF5AA2FF) : juce::Colour(0xFF5A6A9A));
        g.fillRect(bar.reduced(1));
        g.setColour(juce::Colour(0xFFECEEF2));
        g.drawRect(bar, 1);
    }

    // Master window: Limit gauge (battle style) + master knobs area.
    const juce::Rectangle<int> master { 16, kMasterY, kEditorW - 32, kMasterH };
    drawFfWindow(g, master, 1.18f);
    drawFfText(g, "MASTER", { 32, kMasterY + 8, 90, 16 },
               hardware().makeBoldFont(11.0f), juce::Justification::centredLeft);

    drawFfText(g, "LIMIT", { 32, kMasterY + 30, 60, 16 },
               hardware().makeBoldFont(12.0f), juce::Justification::centredLeft);

    const juce::Rectangle<int> gauge { 32, kMasterY + 50, 330, 18 };
    g.setColour(juce::Colour(0xFF05052A));
    g.fillRect(gauge);
    const float meter = proc.getLimitMeter();
    const int fillW = static_cast<int>(static_cast<float>(gauge.getWidth()) * meter);
    if (fillW > 0)
    {
        if (meter >= 0.999f)
        {
            // Original FFVII: the Limit bar goes rainbow at maximum.
            const float t = static_cast<float>(juce::Time::getMillisecondCounter()) * 0.00008f;
            for (int x = 0; x < fillW; x += 3)
            {
                const float hue = std::fmod(t + static_cast<float>(x) / static_cast<float>(gauge.getWidth()), 1.0f);
                g.setColour(juce::Colour::fromHSL(hue, 0.85f, 0.55f, 1.0f));
                g.fillRect(gauge.getX() + x, gauge.getY(), juce::jmin(3, fillW - x), gauge.getHeight());
            }
        }
        else
        {
            for (int x = 0; x < fillW; x += 3)
            {
                const float u = static_cast<float>(x) / static_cast<float>(juce::jmax(1, gauge.getWidth()));
                g.setColour(juce::Colour(0xFFFF7A1A).interpolatedWith(juce::Colour(0xFFFFD24A), u));
                g.fillRect(gauge.getX() + x, gauge.getY(), juce::jmin(3, fillW - x), gauge.getHeight());
            }
        }
    }
    g.setColour(juce::Colour(0xFFECEEF2));
    g.drawRect(gauge, 1);
    drawFfText(g, juce::String(static_cast<int>(meter * 100.0f)) + " %",
               { gauge.getRight() + 10, kMasterY + 48, 52, 22 },
               hardware().makeMediumFont(14.0f), juce::Justification::centredLeft);

    drawFfText(g, "Fill LIMIT with loud hits - then break it", { 32, kMasterY + 74, 360, 14 },
               hardware().makeRegularFont(10.0f), juce::Justification::centredLeft,
               juce::Colour(0xFFECEEF2).withAlpha(0.8f));

    drawFfText(g, "Equip orbs - link pairs with SUPPORT - send signal left to right",
               { 0, kEditorH - 20, kEditorW, 14 },
               hardware().makeRegularFont(10.0f), juce::Justification::centred,
               juce::Colour(0xFFECEEF2).withAlpha(0.75f));
}

void MateriaEditor::resized()
{
    BasePluginEditor::resized();

    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        if (orbBoxes[s] != nullptr)
            orbBoxes[s]->setBounds(slotX(i) + 12, kSlotY + 92, kSlotW - 24, 24);
    }

    if (limitButton != nullptr)
        limitButton->setBounds(32, kMasterY + 92, 200, 24);

    if (linkButtons[0] != nullptr)
        linkButtons[0]->setBounds(198, kSlotY + 38, 64, 30);
    if (linkButtons[1] != nullptr)
        linkButtons[1]->setBounds(658, kSlotY + 38, 64, 30);
}

void MateriaEditor::refreshMeters()
{
    for (int i = 0; i < PluginProcessor::kNumSlots; ++i)
    {
        const auto s = static_cast<size_t>(i);
        if (orbDirty[s].exchange(false, std::memory_order_acquire) && orbBoxes[s] != nullptr
            && !orbBoxes[s]->isPopupActive())
        {
            const int wanted = proc.getOrb(i) + 1;
            if (orbBoxes[s]->getSelectedId() != wanted)
                orbBoxes[s]->setSelectedId(wanted, juce::dontSendNotification);
        }
        if (proc.getOrb(i) != lastType[s])
        {
            updateSlotEnabled(i);
            repaint(slotX(i), kSlotY, kSlotW, kSlotH);
        }
    }

    // Limit gauge area only (knobs are children outside this rect).
    repaint(32, kMasterY + 30, 420, 58);

    const bool active = proc.isLimitActive();
    const bool ready = proc.getLimitMeter() >= 0.999f;
    if (active != lastLimitActive || ready != lastLimitReady)
    {
        lastLimitActive = active;
        lastLimitReady = ready;
        if (limitButton != nullptr)
            limitButton->repaint();
    }
}
