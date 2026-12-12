#include "PluginEditor.h"
#include "BinaryData.h"

namespace
{
// Panel geometry measured from the hardware photo.
constexpr int kPanelHeight = 236;
constexpr int kBrandHeight = 26;
constexpr int kLowerHeight = 176;
constexpr int kPad = 10;
constexpr int kTransposerWidth = 178;
constexpr int kKnobSize = 40;
constexpr int kFullWidth = 1000;

const juce::Colour kLegend { 0xFFE8E4DA };
const juce::Colour kLegendMuted { 0xFFA8A49A };
const juce::Colour kFrameLine { 0xFF6E6B64 };
const juce::Colour kLampYellow { 0xFFF0C41E };
const juce::Colour kLampOrange { 0xFFF08A1E };
const juce::Colour kLampRed { 0xFFE23B2E };
const juce::Colour kKeyIvory { 0xFFEDE9DE };
const juce::Colour kKeyBlack { 0xFF171614 };
const juce::Colour kKeyIvoryDown { 0xFFC9C4B6 };

juce::String ru(const char* text) { return juce::String::fromUTF8(text); }

struct Section
{
    const char* title;
    float x, w; // fractions of the panel width
};

// The five boxes of the top strip, left to right, exactly as on the instrument.
// Fractions of the panel strip, measured off the photo: the strip itself runs
// from x=53 to x=616 px there, and these are each box's offset and width
// relative to that strip, so the windows tile it edge to edge.
const Section kSections[] = {
    { "СЕТЬ",     0.0000f, 0.0995f },
    { "СТРИНГС",  0.0995f, 0.2060f },
    { "ОРГАН",    0.3055f, 0.1563f },
    { "СЕЛЕКТОР", 0.4689f, 0.0870f },
    { "ДУХОВЫЕ",  0.5560f, 0.4440f },
};
constexpr int kNumSections = 5;
} // namespace

//==============================================================================
PluginEditor::PluginEditor(PluginProcessor& p)
    : juce::AudioProcessorEditor(&p), processor(p)
{
    setLookAndFeel(&lookAndFeel);
    setWantsKeyboardFocus(false);

    legendRegular = juce::Typeface::createSystemTypefaceFor(
        BinaryData::PTSansNarrowRegular_ttf, static_cast<size_t>(BinaryData::PTSansNarrowRegular_ttfSize));
    legendBold = juce::Typeface::createSystemTypefaceFor(
        BinaryData::PTSansNarrowBold_ttf, static_cast<size_t>(BinaryData::PTSansNarrowBold_ttfSize));
    setSize(kFullWidth, kPanelHeight + kBrandHeight + kLowerHeight);

    // ---- TRANSPOSER (рис. 5): knobs, ОКТАВА button, lever ----
    addSlider("trn_tune", Role::knob);
    controls.back().col = 0;
    addSlider("trn_time", Role::knob);
    controls.back().col = 1;
    addSlider("trn_interval", Role::knob);
    controls.back().col = 2;
    addSlider("trn_volume", Role::knob);
    controls.back().col = 4;
    addButton("trn_octave", Role::toggle, kLampOrange, juce::Colour(0xFF4A463F));

    lever = new Lever();
    owned.emplace_back(lever);
    addAndMakeVisible(lever);
    if (auto* param = paramFor("trn_pitch"))
        sliderAttachments.push_back(
            std::make_unique<juce::SliderParameterAttachment>(*param, *lever, nullptr));

    // ---- СТРИНГС: АТАКА/СПАД, the СПАД lamp, then 16/8/4 left + 8/4 right ----
    addSlider("str_attack", Role::fader);
    controls.back().row = 0;
    addSlider("str_decay", Role::fader);
    controls.back().row = 1;
    addButton("str_tails", Role::toggle, kLampOrange, juce::Colour(0xFF4A463F));
    const char* const strIds[] = { "str_16l", "str_8l", "str_4l", "str_8r", "str_4r" };
    for (int i = 0; i < 5; ++i)
    {
        addSlider(strIds[i], Role::fader);
        controls.back().row = i;
    }

    // ---- ОРГАН: 16/8/4/2 left + 8/4/2 right ----
    const char* const orgIds[] = { "org_16l", "org_8l", "org_4l", "org_2l", "org_8r", "org_4r", "org_2r" };
    for (int i = 0; i < 7; ++i)
    {
        addSlider(orgIds[i], Role::fader);
        controls.back().row = i;
    }

    // ---- СЕЛЕКТОР: the three coloured lamp buttons ----
    addButton("sel_strings", Role::button, kLampYellow, juce::Colour(0xFFE8C21C));
    addButton("sel_organ", Role::button, kLampOrange, juce::Colour(0xFFE8861C));
    addButton("sel_winds", Role::button, kLampRed, juce::Colour(0xFFD8322A));

    // ---- ДУХОВЫЕ (рис. 1): envelope, modulator, filter, registers, mono/poly ----
    const char* const wndIds[] = {
        "wnd_attack", "wnd_decay", "wnd_sustain", "wnd_release",
        "wnd_speed", "wnd_delay", "wnd_vibrato",
        "wnd_env", "wnd_mod", "wnd_cutoff", "wnd_accent",
        "wnd_16l", "wnd_8l", "wnd_4l", "wnd_8r", "wnd_4r"
    };
    for (int i = 0; i < 16; ++i)
    {
        addSlider(wndIds[i], Role::fader);
        controls.back().row = i;
    }
    addButton("wnd_mono", Role::toggle, kLampRed, juce::Colour(0xFF4A463F));

    keyboard = new Keyboard(processor);
    owned.emplace_back(keyboard);
    addAndMakeVisible(keyboard);

    // The СЕТЬ lamp follows the voices, so poll it a few times a second.
    startTimerHz(12);

    // Repaint lamps when the switches move.
    for (const char* id : { "sel_strings", "sel_organ", "sel_winds", "str_tails", "trn_octave" })
        if (auto* param = dynamic_cast<juce::AudioProcessorParameter*>(paramFor(id)))
        {
            param->addListener(this);
            listened.push_back(param);
        }
}

PluginEditor::~PluginEditor()
{
    stopTimer();
    for (auto* param : listened)
        param->removeListener(this);
    sliderAttachments.clear();
    buttonAttachments.clear();
    owned.clear();
    setLookAndFeel(nullptr);
}

juce::RangedAudioParameter* PluginEditor::paramFor(const juce::String& paramId) const
{
    for (auto* param : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param))
            if (ranged->getParameterID() == paramId)
                return ranged;
    return nullptr;
}

void PluginEditor::timerCallback()
{
    // Only touch the display when the state actually changes, so a settled
    // instrument costs nothing and a playing one updates its lamp.
    const bool lit = processor.isSounding();
    if (lit != lampWasLit)
    {
        lampWasLit = lit;
        repaint(sectionFrames[0]);
    }
}

void PluginEditor::parameterValueChanged(int, float)
{
    juce::MessageManager::callAsync([safe = juce::Component::SafePointer<PluginEditor>(this)]
    {
        if (safe != nullptr)
            safe->repaint();
    });
}

void PluginEditor::addSlider(const juce::String& id, Role role)
{
    auto* slider = new juce::Slider(
        role == Role::knob ? juce::Slider::RotaryHorizontalVerticalDrag : juce::Slider::LinearVertical,
        juce::Slider::NoTextBox);
    slider->setName(id);
    slider->setMouseDragSensitivity(role == Role::knob ? 130 : 170);
    owned.emplace_back(slider);
    addAndMakeVisible(slider);
    if (auto* param = paramFor(id))
        sliderAttachments.push_back(
            std::make_unique<juce::SliderParameterAttachment>(*param, *slider, nullptr));
    controls.push_back({ slider, role, id, 0, 0, {}, {} });
}

void PluginEditor::addButton(const juce::String& id, Role role, juce::Colour lamp, juce::Colour body)
{
    auto* button = new Switch(lamp, body);
    button->setName(id);
    owned.emplace_back(button);
    addAndMakeVisible(button);
    if (auto* param = paramFor(id))
        buttonAttachments.push_back(
            std::make_unique<juce::ButtonParameterAttachment>(*param, *button, nullptr));
    controls.push_back({ button, role, id, 0, 0, lamp, body });
}

juce::Font PluginEditor::legendFont(float height, bool bold) const
{
    return juce::Font(juce::FontOptions(bold ? legendBold : legendRegular).withHeight(height));
}

//==============================================================================
juce::Rectangle<int> PluginEditor::sectionRect(int index) const
{
    // Boxes are laid out as fractions of the panel strip taken straight from the
    // hardware photo, so every window sits where it is printed on the case.
    const auto& s = kSections[index];
    const float w = static_cast<float>(panelArea.getWidth());
    return { panelArea.getX() + juce::roundToInt(s.x * w), panelArea.getY(),
             juce::roundToInt(s.w * w), panelArea.getHeight() };
}

const char* PluginEditor::wndLabel(const char* id)
{
    // The silkscreen uses short words, not the internal parameter names.
    struct Entry { const char* id; const char* label; };
    static const Entry table[] = {
        { "wnd_attack",  "АТАКА" },  { "wnd_decay",  "СПАД" },
        { "wnd_sustain", "УРОВ." },  { "wnd_release","СПАД" },
        { "wnd_speed",   "СКОР." },  { "wnd_delay",  "ЗАДЕР." },
        { "wnd_vibrato", "ВИБР." },  { "wnd_env",    "ОГИБ." },
        { "wnd_mod",     "МОДУЛ." }, { "wnd_cutoff", "СРЕЗ" },
        { "wnd_accent",  "АКЦЕНТ" }, { "wnd_16l",    "16'" },
        { "wnd_8l",      "8'" },     { "wnd_4l",     "4'" },
        { "wnd_8r",      "8'" },     { "wnd_4r",     "4'" },
    };
    for (const auto& e : table)
        if (id != nullptr && juce::String(e.id) == id)
            return e.label;
    return "";
}

bool PluginEditor::paramIsOn(const char* paramId) const
{
    if (auto* p = paramFor(paramId))
        return p->getValue() > 0.5f;
    return false;
}

void PluginEditor::addCaption(juce::Rectangle<int> rect, juce::String text, bool rotated,
                              float height, juce::Justification just, bool bold)
{
    captions.push_back({ rect, std::move(text), rotated, height, bold, just });
}

void PluginEditor::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds();
    auto panel = bounds.removeFromTop(kPanelHeight);
    lookAndFeel.drawHardwarePanel(g, panel);

    // ---- section boxes -------------------------------------------------------
    for (int i = 0; i < kNumSections; ++i)
    {
        const auto box = sectionFrames[static_cast<size_t>(i)];
        if (box.isEmpty())
            continue;

        g.setColour(kFrameLine.withAlpha(0.85f));
        g.drawRect(box, 1);
        g.setColour(juce::Colours::black.withAlpha(0.30f));
        g.drawRect(box.translated(0, 1), 1);

        // title sits inside the top edge, centred, as silkscreened
        g.setColour(kLegend);
        g.setFont(legendFont(10.5f, true));
        g.drawText(ru(kSections[i].title), box.getX(), box.getY() + 3, box.getWidth(), 11,
                   juce::Justification::centred, false);
    }

    // the printed white lines that split the left and right halves of a bank —
    // positions come from resized(), so they always fall in the gap
    g.setColour(kLegendMuted.withAlpha(0.55f));
    for (const auto& d : dividers)
        g.fillRect(d);

    // ---- СЕТЬ: the mains lamp, lit while the instrument is sounding ---------
    if (const auto box = sectionFrames[0]; !box.isEmpty())
    {
        const int d = juce::jmin(18, box.getWidth() / 3);
        auto lamp = juce::Rectangle<int>(box.getCentreX() - d / 2,
                                         box.getCentreY() - d / 2 + 2, d, d);
        const bool lit = processor.isSounding();
        if (lit)
        {
            g.setColour(kLampRed.withAlpha(0.22f));
            g.fillEllipse(lamp.expanded(d * 0.55f).toFloat());
        }
        g.setColour(lit ? kLampRed : juce::Colour(0xFF3A211F));
        g.fillEllipse(lamp.toFloat());
        g.setColour(juce::Colours::black.withAlpha(0.65f));
        g.drawEllipse(lamp.toFloat(), 1.0f);
        if (lit)
        {
            g.setColour(juce::Colours::white.withAlpha(0.45f));
            g.fillEllipse(lamp.reduced(d / 3).toFloat());
        }
    }

    // ---- captions (positions computed in resized) ---------------------------
    for (const auto& c : captions)
    {
        g.setColour(c.bold ? kLegend : kLegendMuted);
        g.setFont(legendFont(c.height, c.bold));
        if (c.rotated)
        {
            juce::Graphics::ScopedSaveState save(g);
            g.addTransform(juce::AffineTransform::rotation(-juce::MathConstants<float>::halfPi,
                                                          static_cast<float>(c.rect.getCentreX()),
                                                          static_cast<float>(c.rect.getCentreY())));
            g.drawText(c.text, c.rect, juce::Justification::centred, false);
        }
        else
        {
            g.drawText(c.text, c.rect, c.just, false);
        }
    }

    // ---- brand strip --------------------------------------------------------
    auto brand = juce::Rectangle<int>(0, kPanelHeight, getWidth(), kBrandHeight);
    g.setColour(juce::Colour(0xFF2B2A28));
    g.fillRect(brand);
    g.setColour(juce::Colours::white.withAlpha(0.10f));
    g.drawHorizontalLine(brand.getY(), 0.0f, static_cast<float>(getWidth()));
    g.drawHorizontalLine(brand.getBottom() - 1, 0.0f, static_cast<float>(getWidth()));

    g.setColour(kLegend);
    g.setFont(legendFont(15.0f, true));
    g.drawText(ru("ЭЛЕКТРОНИКА ЭМ-25"), 16, brand.getY(), 400, brand.getHeight(),
               juce::Justification::centredLeft, false);
    g.setFont(legendFont(9.5f));
    g.setColour(kLegendMuted);
    g.drawText(ru("СИНТЕЗАТОР-СТРИНГС"), getWidth() - 400 - 16, brand.getY(), 400,
               brand.getHeight(), juce::Justification::centredRight, false);
}

void PluginEditor::resized()
{
    captions.clear();
    dividers.clear();

    auto bounds = getLocalBounds();
    auto panel = bounds.removeFromTop(kPanelHeight);
    panelArea = panel.reduced(kPad + 6, 6);
    panelArea = panelArea.withTrimmedTop(10);   // room for the box titles

    for (int i = 0; i < kNumSections; ++i)
        sectionFrames[static_cast<size_t>(i)] = sectionRect(i);

    // a rule drawn in the gap between two placed controls
    auto dividerBetween = [&](const char* leftId, const char* rightId, const juce::Rectangle<int>& box)
    {
        juce::Rectangle<int> a, b;
        for (const auto& c : controls)
        {
            if (c.id == leftId)  a = c.comp->getBounds();
            if (c.id == rightId) b = c.comp->getBounds();
        }
        if (a.isEmpty() || b.isEmpty())
            return;
        const int x = (a.getRight() + b.getX()) / 2;
        dividers.push_back({ x, box.getY() + 14, 1, box.getHeight() - 18 });
    };

    // ======================= СТРИНГС (box 1) =================================
    // АТАКА / СПАД faders + the СПАД lamp, then 16' 8' 4' | 8' 4'
    {
        const auto r = sectionFrames[1];
        // bands: box title (3..14), footing caption (16..27), faders below
        const int capTop = r.getY() + 16;
        const int top = r.getY() + 30;
        const int h = r.getBottom() - 6 - top;
        const int fw = 15;

        auto put = [&](const char* id, int x, int w = 0)
        {
            for (auto& c : controls)
                if (c.id == id)
                    c.comp->setBounds(x, top, w > 0 ? w : fw, h);
        };

        int x = r.getX() + 6;
        put("str_attack", x);  addCaption({ x - 1, capTop, fw + 2, 11 }, ru("АТАКА"), false, 7.0f);
        x += fw + 4;
        put("str_decay", x);   addCaption({ x - 1, capTop, fw + 2, 11 }, ru("СПАД"), false, 7.0f);

        for (auto& c : controls)
            if (c.id == "str_tails")
                c.comp->setBounds(r.getX() + 46, top + 8, 11, juce::jmin(h - 16, 30));

        // register bank: 16 8 4 | 8 4
        const int bankX = r.getX() + juce::roundToInt(r.getWidth() * 0.48f);
        const int regW = juce::jmax(11, (r.getRight() - 6 - bankX) / 5);
        const char* const ids[] = { "str_16l", "str_8l", "str_4l", "str_8r", "str_4r" };
        const char* const lbl[] = { "16'", "8'", "4'", "8'", "4'" };
        for (int i = 0; i < 5; ++i)
        {
            const int cx = bankX + i * regW;
            for (auto& c : controls)
                if (c.id == ids[i])
                    c.comp->setBounds(cx, top, regW - 2, h);
            addCaption({ cx - 2, capTop, regW, 11 }, lbl[i], false, 8.5f);
        }
        dividerBetween("str_4l", "str_8r", r);
    }

    // ======================= ОРГАН (box 2) ===================================
    {
        const auto r = sectionFrames[2];
        const int capTop = r.getY() + 16;
        const int top = r.getY() + 30;
        const int h = r.getBottom() - 6 - top;
        const char* const ids[] = { "org_16l", "org_8l", "org_4l", "org_2l", "org_8r", "org_4r", "org_2r" };
        const char* const lbl[] = { "16'", "8'", "4'", "2'", "8'", "4'", "2'" };
        const int regW = juce::jmax(10, (r.getWidth() - 12) / 7);
        for (int i = 0; i < 7; ++i)
        {
            const int cx = r.getX() + 6 + i * regW;
            for (auto& c : controls)
                if (c.id == ids[i])
                    c.comp->setBounds(cx, top, regW - 2, h);
            addCaption({ cx - 1, capTop, regW, 11 }, lbl[i], false, 8.5f);
        }
        dividerBetween("org_2l", "org_8r", r);
    }

    // ======================= СЕЛЕКТОР (box 3) ================================
    {
        const auto r = sectionFrames[3];
        const char* const ids[] = { "sel_strings", "sel_organ", "sel_winds" };
        const int bw = 13, gap = 8;
        const int total = 3 * bw + 2 * gap;
        const int x0 = r.getCentreX() - total / 2;
        const int y0 = r.getCentreY() - 12;
        for (int i = 0; i < 3; ++i)
            for (auto& c : controls)
                if (c.id == ids[i])
                    c.comp->setBounds(x0 + i * (bw + gap), y0, bw, 24);
    }

    // ======================= ДУХОВЫЕ (box 4) =================================
    // Four printed groups, each 3-4 faders: ОГИБАЮЩАЯ | МОДУЛЯТОР | СРЕЗ |
    // РЕГИСТРЫ. Captions are rotated so they fit at this density.
    {
        const auto r = sectionFrames[4];
        // four stacked bands, all inside the box: title (3..14), group name
        // (15..26), rotated fader captions (27..58), faders from 60 down
        const int groupTop = r.getY() + 15;
        const int rotTop = r.getY() + 27;
        const int rotH = 31;
        const int top = r.getY() + 60;
        const int h = r.getBottom() - 6 - top;
        const int fw = 13;

        struct Group { const char* title; std::vector<const char*> ids; };
        const std::vector<Group> groups = {
            { "ОГИБАЮЩАЯ", { "wnd_attack", "wnd_decay", "wnd_sustain", "wnd_release" } },
            { "МОДУЛЯТОР", { "wnd_speed", "wnd_delay", "wnd_vibrato" } },
            { "СРЕЗ",      { "wnd_env", "wnd_mod", "wnd_cutoff", "wnd_accent" } },
            { "РЕГИСТРЫ",  { "wnd_16l", "wnd_8l", "wnd_4l", "wnd_8r", "wnd_4r" } }
        };

        // distribute the four groups over the whole box so the faders are not
        // huddled in the left corner
        int totalCols = 0;
        for (const auto& grp : groups)
            totalCols += static_cast<int>(grp.ids.size());
        const int gapBetweenGroups = 14;
        const int available = r.getWidth() - 12 - gapBetweenGroups * (static_cast<int>(groups.size()) - 1);
        const int step = juce::jmax(fw + 3, available / juce::jmax(1, totalCols));

        int x = r.getX() + 6;
        for (size_t gi = 0; gi < groups.size(); ++gi)
        {
            const auto& grp = groups[gi];
            const int gw = static_cast<int>(grp.ids.size()) * step;
            for (size_t i = 0; i < grp.ids.size(); ++i)
            {
                const int cx = x + static_cast<int>(i) * step;
                for (auto& c : controls)
                    if (c.id == grp.ids[i])
                        c.comp->setBounds(cx, top, fw, h);
                // rotated caption above the fader
                addCaption({ cx - 4, rotTop, fw + 8, rotH }, ru(wndLabel(grp.ids[i])), true, 7.0f);
            }
            addCaption({ x - 2, groupTop, gw - 2, 11 }, ru(grp.title), false, 8.0f,
                       juce::Justification::centred, true);
            x += gw + gapBetweenGroups;
        }
        dividerBetween("wnd_4l", "wnd_8r", r);

        for (auto& c : controls)
            if (c.id == "wnd_mono")
                c.comp->setBounds(r.getRight() - 16, r.getBottom() - 20, 11, 14);
    }

    // ======================= lower: ТРАНСПОЗЕР + keys ========================
    auto lower = bounds.reduced(16, 6);
    transposerArea = lower.removeFromLeft(kTransposerWidth);
    auto keyBed = lower.withTrimmedLeft(10);
    keyboard->setBounds(keyBed);

    // ТРАНСПОЗЕР: СТРОЙ | ВРЕМЯ | ИНТЕРВАЛ on top, ГРОМКОСТЬ + ОКТАВА below,
    // lever across the bottom — matching the sub-panel in the photo.
    {
        const auto box = transposerArea;
        const int cellW = (box.getWidth() - 16) / 3;
        auto placeKnob = [&](const char* id, int col, int row)
        {
            for (auto& c : controls)
                if (c.id == id)
                    c.comp->setBounds(box.getX() + 8 + col * cellW + (cellW - kKnobSize) / 2,
                                      box.getY() + 26 + row * 58, kKnobSize, kKnobSize);
        };
        placeKnob("trn_tune", 0, 0);
        placeKnob("trn_time", 1, 0);
        placeKnob("trn_interval", 2, 0);
        placeKnob("trn_volume", 0, 1);

        addCaption({ box.getX() + 8, box.getY() + 26 + kKnobSize + 1, cellW, 10 }, ru("СТРОЙ"),
                   false, 8.5f);
        addCaption({ box.getX() + 8 + cellW, box.getY() + 26 + kKnobSize + 1, cellW, 10 }, ru("ВРЕМЯ"),
                   false, 8.5f);
        addCaption({ box.getX() + 8 + 2 * cellW, box.getY() + 26 + kKnobSize + 1, cellW, 10 }, ru("ИНТЕРВАЛ"),
                   false, 8.5f);
        addCaption({ box.getX() + 8, box.getY() + 84 + kKnobSize + 1, cellW, 10 }, ru("ГРОМКОСТЬ"),
                   false, 8.5f);

        for (auto& c : controls)
            if (c.id == "trn_octave")
                c.comp->setBounds(box.getRight() - 46, box.getY() + 92, 26, 20);
        addCaption({ box.getRight() - 56, box.getY() + 92 + 21, 46, 10 }, ru("ОКТАВА"),
                   false, 8.0f);

        if (lever != nullptr)
            lever->setBounds(box.getX() + 10, box.getBottom() - 26, box.getWidth() - 20, 16);
        addCaption({ box.getX() + 2, box.getBottom() - 40, box.getWidth() - 4, 10 },
                   ru("ТРАНСПОЗЕР"), false, 9.0f, juce::Justification::centred, true);
    }
}


//==============================================================================
PluginEditor::Keyboard::Keyboard(PluginProcessor& p)
    : state(p.getKeyboardState())
{
    setMouseClickGrabsKeyboardFocus(true);
    setWantsKeyboardFocus(true);
}

bool PluginEditor::Keyboard::isBlack(int note)
{
    const int pc = note % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

int PluginEditor::Keyboard::whiteIndex(int note)
{
    static const int withinOctave[12] = { 0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6 };
    const int base = (note / 12 - PluginProcessor::lowestNote / 12) * 7;
    const int idx = withinOctave[note % 12];
    return idx < 0 ? -1 : base + idx;
}

// 49 keys C2..C6 = 29 white keys. The bed is divided into exactly 29 equal
// white keys so the keyboard fills it edge to edge (no dead strip on the right).
int PluginEditor::Keyboard::whiteWidth() const
{
    return juce::jmax(8, getWidth() / 29);
}

int PluginEditor::Keyboard::bedOffset() const
{
    // centre the keyboard if the width does not divide evenly by 29
    return (getWidth() - 29 * whiteWidth()) / 2;
}

juce::Rectangle<int> PluginEditor::Keyboard::whiteRect(int whiteIdx) const
{
    const int w = whiteWidth();
    return { bedOffset() + whiteIdx * w, 0, w - 1, getHeight() };
}

juce::Rectangle<int> PluginEditor::Keyboard::blackRect(int whiteIdxBefore) const
{
    const int w = whiteWidth();
    const int bw = juce::roundToInt(w * 0.56f);
    // sit the black key on the boundary between the two white keys around it
    const int cx = bedOffset() + (whiteIdxBefore + 1) * w;
    return { cx - bw / 2, 0, bw, juce::roundToInt(getHeight() * 0.63f) };
}

int PluginEditor::Keyboard::hitTest(juce::Point<int> pos) const
{
    // Black keys first: they are drawn on top, so they win where they overlap a
    // white key. whiteIndex() is -1 for a black note, so the white key to look
    // at is the one immediately below it.
    for (int note = PluginProcessor::highestNote; note >= PluginProcessor::lowestNote; --note)
    {
        if (!isBlack(note))
            continue;
        int below = note - 1;
        while (below > PluginProcessor::lowestNote && isBlack(below))
            --below;
        const int w = whiteIndex(below);
        if (w >= 0 && blackRect(w).contains(pos))
            return note;
    }

    for (int note = PluginProcessor::highestNote; note >= PluginProcessor::lowestNote; --note)
    {
        if (isBlack(note))
            continue;
        const int w = whiteIndex(note);
        if (w >= 0 && whiteRect(w).contains(pos))
            return note;
    }
    return -1;
}

void PluginEditor::Keyboard::paint(juce::Graphics& g)
{
    g.setColour(juce::Colours::black);
    g.fillRect(getLocalBounds());

    for (int note = PluginProcessor::lowestNote; note <= PluginProcessor::highestNote; ++note)
    {
        if (isBlack(note))
            continue;
        const int w = whiteIndex(note);
        const auto r = whiteRect(w);
        const bool down = state.isNoteOnForChannels(0xffff, note);
        g.setColour(down ? kKeyIvoryDown : kKeyIvory);
        g.fillRect(r);
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.drawRect(r, 1);
    }

    for (int note = PluginProcessor::lowestNote; note <= PluginProcessor::highestNote; ++note)
    {
        if (!isBlack(note))
            continue;
        int below = note - 1;
        while (below > PluginProcessor::lowestNote && isBlack(below))
            --below;
        const int w = whiteIndex(below);
        const auto r = blackRect(w);
        const bool down = state.isNoteOnForChannels(0xffff, note);
        g.setColour(down ? juce::Colour(0xFF46423B) : kKeyBlack);
        g.fillRect(r);
        g.setColour(juce::Colours::black.withAlpha(0.85f));
        g.drawRect(r, 1);
    }
}

void PluginEditor::Keyboard::allOff()
{
    for (int note = 0; note < 128; ++note)
        if (state.isNoteOnForChannels(0xffff, note))
            state.noteOff(1, note, 0.0f);
}

void PluginEditor::Keyboard::mouseDown(const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    const int note = hitTest(e.getPosition());
    if (note < 0)
        return;
    mouseNote = note;
    state.noteOn(1, note, 0.8f);
    repaint();
}

void PluginEditor::Keyboard::mouseDrag(const juce::MouseEvent& e)
{
    const int note = hitTest(e.getPosition());   // -1 when dragged off the keys
    if (note == mouseNote)
        return;
    if (mouseNote >= 0)
        state.noteOff(1, mouseNote, 0.0f);
    mouseNote = note;
    if (note >= 0)
        state.noteOn(1, note, 0.8f);
    repaint();
}

void PluginEditor::Keyboard::mouseUp(const juce::MouseEvent&)
{
    if (mouseNote >= 0)
        state.noteOff(1, mouseNote, 0.0f);
    mouseNote = -1;
    repaint();
}

bool PluginEditor::Keyboard::keyPressed(const juce::KeyPress& key)
{
    // Computer keyboard plays too: a w s e d f t g y h u j k (like a tracker),
    // one octave and a bit up from the bottom key so it sits in the middle.
    static const char* const keys = "awsedftgyhujk";
    static const int semis[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    const juce::juce_wchar ch = key.getTextCharacter();
    for (int i = 0; keys[i] != '\0'; ++i)
    {
        if (ch != static_cast<juce::juce_wchar>(keys[i]))
            continue;
        const int note = PluginProcessor::lowestNote + 24 + semis[i];
        if (note <= PluginProcessor::highestNote && !typed[static_cast<size_t>(note)])
        {
            typed[static_cast<size_t>(note)] = true;
            state.noteOn(1, note, 0.8f);
            repaint();
            return true;
        }
        return false;
    }
    return false;
}

void PluginEditor::Keyboard::releaseTyped()
{
    // Called on every key-up: whatever is no longer physically down stops.
    static const char* const keys = "awsedftgyhujk";
    static const int semis[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    bool changed = false;
    for (int i = 0; keys[i] != '\0'; ++i)
    {
        const int note = PluginProcessor::lowestNote + 24 + semis[i];
        if (note > PluginProcessor::highestNote)
            continue;
        auto& down = typed[static_cast<size_t>(note)];
        const bool stillDown = juce::KeyPress::isKeyCurrentlyDown(
            static_cast<int>(static_cast<juce::juce_wchar>(keys[i])));
        if (down && !stillDown)
        {
            down = false;
            state.noteOff(1, note, 0.0f);
            changed = true;
        }
    }
    if (changed)
        repaint();
}

bool PluginEditor::Keyboard::keyStateChanged(bool)
{
    releaseTyped();
    return false;
}

void PluginEditor::Keyboard::focusLost(FocusChangeType)
{
    // Losing focus means we will never see the key-ups: never leave a note stuck.
    mouseNote = -1;
    for (int note = 0; note < 128; ++note)
        typed[static_cast<size_t>(note)] = false;
    allOff();
    repaint();
}
