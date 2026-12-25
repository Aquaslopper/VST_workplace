#include "YoinReverbEditor.h"
#include "HardwareLookAndFeel.h"
#include "YoinReverbAssets.h"
#include <cmath>

namespace
{
constexpr int kEditorW = 1200;
constexpr int kEditorH = 800;

const juce::Colour kInkDark     { 0xFF1B1E24 };
const juce::Colour kInkMid      { 0xFF363C47 };
const juce::Colour kInkMuted    { 0xFF5D626B };
const juce::Colour kIndigo      { 0xFF2B4362 };
const juce::Colour kIndigoSoft  { 0xFF4F6F94 };
const juce::Colour kPaperLight  { 0xFFF3ECDC };
const juce::Colour kWoodText    { 0xFFEAE2D0 };
const juce::Colour kRedStamp    { 0xFFA63A2E };
const juce::Colour kGlowBlue    { 0xFF6B93C4 };

struct CardMeta
{
    const char* month;
    const char* jpName;
    const char* enName;
    uint32_t accent;
};

constexpr std::array<CardMeta, PluginProcessor::kNumCards> kCardMeta = {{
    { "JAN", "MATSU",  "(PINE & CRANE)",  0xFF2D5B47 },
    { "FEB", "UME",    "(PLUM BLOSSOM)",  0xFF9E3F4B },
    { "MAR", "SAKURA", "(CHERRY)",        0xFFC9788C },
    { "APR", "FUJI",   "(WISTERIA)",      0xFF6B5B95 },
    { "MAY", "AYAME",  "(IRIS)",          0xFF3E5A8E },
    { "JUN", "BOTAN",  "(PEONY)",         0xFFB84A5A },
    { "JUL", "HAGI",   "(LESPEDEZA)",     0xFF8B5E3C },
    { "AUG", "SUSUKI", "(PAMPAS GRASS)",  0xFF4A6B82 },
    { "SEP", "KIKU",   "(CHRYSANTHEMUM)", 0xFFC28C32 },
    { "OCT", "MOMIJI", "(MAPLE)",         0xFFB5482B },
    { "NOV", "YANAGI", "(WILLOW IN RAIN)",0xFF2F4F6F },
    { "DEC", "KIRI",   "(PAULOWNIA)",     0xFF4B4259 }
}};
} // namespace

// ============================================================================
// Custom sumi-ink rotary knob bound directly to a JUCE AudioProcessorParameter
// ============================================================================
class YoinReverbEditor::YoinKnob final : public juce::Slider,
                                         private juce::AudioProcessorParameter::Listener
{
public:
    YoinKnob(YoinReverbEditor& ed, juce::AudioProcessorParameter& p, bool hasTicks = true)
        : juce::Slider(juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox),
          editor(ed), param(p), drawTicks(hasTicks)
    {
        setRange(0.0, 1.0, 0.0);
        setMouseDragSensitivity(140);
        setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        setScrollWheelEnabled(true);

        onDragStart = [this] { isDragging = true; param.beginChangeGesture(); };
        onDragEnd   = [this] { isDragging = false; param.endChangeGesture(); };
        onValueChange = [this]
        {
            const float v = static_cast<float>(getValue());
            if (!juce::approximatelyEqual(param.getValue(), v))
            {
                if (!isDragging) param.beginChangeGesture();
                param.setValueNotifyingHost(v);
                if (!isDragging) param.endChangeGesture();
            }
            editor.repaint();
        };

        param.addListener(this);
        setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
    }

    ~YoinKnob() override { param.removeListener(this); }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        setMouseDragSensitivity(e.mods.isShiftDown() ? 420 : 140);
        juce::Slider::mouseDown(e);
    }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float cx = b.getCentreX();
        const float cy = b.getCentreY();
        const float r = juce::jmin(b.getWidth(), b.getHeight()) * 0.44f;
        const float startA = -2.356f;
        const float endA   =  2.356f;
        const float pos = static_cast<float>(getValue());
        const float angle = startA + pos * (endA - startA);

        if (drawTicks)
        {
            constexpr int numTicks = 13;
            for (int i = 0; i < numTicks; ++i)
            {
                const float t = static_cast<float>(i) / static_cast<float>(numTicks - 1);
                const float a = startA + t * (endA - startA);
                const float r0 = r * 1.06f;
                const float r1 = r * ((i == 0 || i == numTicks - 1 || i == numTicks / 2) ? 1.20f : 1.14f);
                g.setColour(t <= pos + 0.01f ? kInkDark.withAlpha(0.75f) : kInkMuted.withAlpha(0.45f));
                g.drawLine(cx + r0 * std::sin(a), cy - r0 * std::cos(a),
                           cx + r1 * std::sin(a), cy - r1 * std::cos(a), 1.1f);
            }
        }

        // Soft drop shadow
        g.setColour(juce::Colours::black.withAlpha(0.28f));
        g.fillEllipse(cx - r * 0.96f, cy - r * 0.90f + 3.0f, r * 1.92f, r * 1.92f);

        // Outer metallic/bakelite rim
        juce::ColourGradient outer(juce::Colour(0xFF3A3E45), cx - r * 0.5f, cy - r * 0.8f,
                                   juce::Colour(0xFF14161A), cx + r * 0.5f, cy + r * 0.8f, false);
        g.setGradientFill(outer);
        g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);

        // Inner recessed cap
        const float capR = r * 0.80f;
        juce::ColourGradient cap(juce::Colour(0xFF2B2F36), cx - capR * 0.4f, cy - capR * 0.6f,
                                 juce::Colour(0xFF111317), cx + capR * 0.4f, cy + capR * 0.6f, false);
        g.setGradientFill(cap);
        g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

        g.setColour(isMouseOverOrDragging() ? kGlowBlue.withAlpha(0.85f) : juce::Colour(0xFF6B707A).withAlpha(0.45f));
        g.drawEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f, 1.1f);

        // Crisp ivory pointer line
        const float p0 = capR * 0.18f;
        const float p1 = r * 0.88f;
        g.setColour(kPaperLight);
        g.drawLine(cx + p0 * std::sin(angle), cy - p0 * std::cos(angle),
                   cx + p1 * std::sin(angle), cy - p1 * std::cos(angle),
                   juce::jmax(1.8f, r * 0.09f));
    }

private:
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    bool drawTicks = true;
    bool isDragging = false;
    std::atomic<bool> dirty { false };
};

// ============================================================================
// Custom sumi-ink horizontal slider bound to a JUCE AudioProcessorParameter
// ============================================================================
class YoinReverbEditor::YoinSlider final : public juce::Slider,
                                           private juce::AudioProcessorParameter::Listener
{
public:
    YoinSlider(YoinReverbEditor& ed, juce::AudioProcessorParameter& p)
        : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox),
          editor(ed), param(p)
    {
        setRange(0.0, 1.0, 0.0);
        setDoubleClickReturnValue(true, static_cast<double>(param.getDefaultValue()));
        setScrollWheelEnabled(true);

        onDragStart = [this] { isDragging = true; param.beginChangeGesture(); };
        onDragEnd   = [this] { isDragging = false; param.endChangeGesture(); };
        onValueChange = [this]
        {
            const float v = static_cast<float>(getValue());
            if (!juce::approximatelyEqual(param.getValue(), v))
            {
                if (!isDragging) param.beginChangeGesture();
                param.setValueNotifyingHost(v);
                if (!isDragging) param.endChangeGesture();
            }
            editor.repaint();
        };

        param.addListener(this);
        setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
    }

    ~YoinSlider() override { param.removeListener(this); }

    void syncIfDirty()
    {
        if (dirty.exchange(false, std::memory_order_acquire) && !isDragging)
            setValue(static_cast<double>(param.getValue()), juce::dontSendNotification);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(param, *this);
            return;
        }
        juce::Slider::mouseDown(e);
    }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float cy = b.getCentreY();
        const float pad = 10.0f;
        const float left = b.getX() + pad;
        const float right = b.getRight() - pad;
        const float w = juce::jmax(1.0f, right - left);
        const float pos = static_cast<float>(getValue());
        const float thumbX = left + pos * w;

        // Track groove
        g.setColour(kInkMuted.withAlpha(0.35f));
        g.fillRoundedRectangle(left, cy - 2.5f, w, 5.0f, 2.5f);

        // Filled indigo-ink portion
        g.setColour(kIndigo.withAlpha(0.85f));
        g.fillRoundedRectangle(left, cy - 2.5f, juce::jmax(0.0f, thumbX - left), 5.0f, 2.5f);

        // Metallic fader cap
        const juce::Rectangle<float> cap(thumbX - 8.0f, cy - 8.5f, 16.0f, 17.0f);
        g.setColour(juce::Colours::black.withAlpha(0.28f));
        g.fillRoundedRectangle(cap.translated(0.0f, 1.5f), 2.5f);
        juce::ColourGradient grad(juce::Colour(0xFFD5D0C3), thumbX, cap.getY(),
                                  juce::Colour(0xFF7D7B74), thumbX, cap.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(cap, 2.5f);
        g.setColour(isMouseOverOrDragging() ? kIndigo : kInkDark.withAlpha(0.8f));
        g.drawRoundedRectangle(cap, 2.5f, 1.1f);
        g.setColour(kInkDark);
        g.drawVerticalLine(juce::roundToInt(thumbX), cap.getY() + 3.0f, cap.getBottom() - 3.0f);
    }

private:
    void parameterValueChanged(int, float) override { dirty.store(true, std::memory_order_release); }
    void parameterGestureChanged(int, bool) override {}

    YoinReverbEditor& editor;
    juce::AudioProcessorParameter& param;
    bool isDragging = false;
    std::atomic<bool> dirty { false };
};

// ============================================================================
// Clickable illustrated Hanafuda card button
// ============================================================================
class YoinReverbEditor::HanafudaCardButton final : public juce::Component
{
public:
    HanafudaCardButton(YoinReverbEditor& ed, int idx)
        : editor(ed), cardIndex(idx)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            editor.showContextMenuForParameter(*editor.processorRef.paramCard, *this);
            return;
        }
        editor.applyCardPreset(cardIndex);
    }

    void paint(juce::Graphics& g) override
    {
        const bool active = (editor.processorRef.paramCard->getIndex() == cardIndex);
        const auto& meta = kCardMeta[static_cast<size_t>(cardIndex)];
        auto area = getLocalBounds().toFloat();

        auto cardRect = area.withHeight(area.getHeight() - 30.0f).reduced(3.0f, 2.0f);
        if (active)
            cardRect = cardRect.translated(0.0f, -4.0f);

        if (active)
        {
            g.setColour(kGlowBlue.withAlpha(0.45f));
            g.fillRoundedRectangle(cardRect.expanded(3.5f), 4.0f);
        }

        // Card frame
        g.setColour(juce::Colours::black.withAlpha(0.22f));
        g.fillRoundedRectangle(cardRect.translated(1.0f, 2.0f), 3.0f);
        g.setColour(kPaperLight);
        g.fillRoundedRectangle(cardRect, 2.5f);
        g.setColour(active ? kIndigo : kInkDark);
        g.drawRoundedRectangle(cardRect, 2.5f, active ? 2.0f : 1.2f);

        // Minimalist ukiyo-e botanical motif inside each card
        const auto art = cardRect.reduced(4.0f);
        const auto accent = juce::Colour(meta.accent);
        g.setColour(accent.withAlpha(0.14f));
        g.fillRect(art);

        // Sun / Moon disc or seasonal stem
        const float cx = art.getCentreX();
        const float cy = art.getCentreY();
        if (cardIndex == 0 || cardIndex == 7 || cardIndex == 11) // Pine, Pampas Moon, Paulownia
        {
            g.setColour(cardIndex == 7 ? juce::Colour(0xFFEBD9A8) : kRedStamp.withAlpha(0.75f));
            g.fillEllipse(cx - 8.0f, art.getY() + 6.0f, 16.0f, 16.0f);
        }
        // Stylized ink branches/petals
        g.setColour(kInkDark.withAlpha(0.85f));
        g.drawLine(cx - 6.0f, art.getBottom() - 4.0f, cx + 4.0f, art.getY() + 12.0f, 1.4f);
        g.drawLine(cx + 2.0f, cy + 6.0f, cx - 8.0f, cy - 8.0f, 1.1f);
        g.setColour(accent.withAlpha(0.88f));
        for (int b = 0; b < 4; ++b)
        {
            const float bx = cx + static_cast<float>((b % 2 == 0 ? -1 : 1) * (4 + b * 2));
            const float by = art.getY() + 14.0f + static_cast<float>(b) * 10.0f;
            g.fillEllipse(bx - 3.5f, by - 3.5f, 7.0f, 7.0f);
        }
        // Small red seal stamp on active card
        if (active)
        {
            g.setColour(kRedStamp);
            g.fillRect(art.getX() + 2.0f, art.getBottom() - 12.0f, 5.0f, 9.0f);
        }

        // Labels below card
        auto labelArea = area.removeFromBottom(30.0f);
        g.setColour(active ? kIndigo : kInkDark);
        g.setFont(editor.lookAndFeel->makeBoldFont(9.0f));
        g.drawText(juce::String("— ") + meta.month + " —",
                   labelArea.removeFromTop(11.0f).toNearestInt(), juce::Justification::centred, false);
        g.setFont(editor.lookAndFeel->makeBoldFont(8.5f));
        g.drawText(meta.jpName, labelArea.removeFromTop(10.0f).toNearestInt(), juce::Justification::centred, false);
        g.setColour(kInkMuted);
        g.setFont(editor.lookAndFeel->makeRegularFont(7.2f));
        g.drawText(meta.enName, labelArea.toNearestInt(), juce::Justification::centred, true);
    }

private:
    YoinReverbEditor& editor;
    int cardIndex = 0;
};

// ============================================================================
// YoinReverbEditor
// ============================================================================
YoinReverbEditor::YoinReverbEditor(PluginProcessor& p)
    : AudioProcessorEditor(p), processorRef(p),
      lookAndFeel(std::make_unique<HardwareLookAndFeel>())
{
    setLookAndFeel(lookAndFeel.get());
    bgImage = juce::ImageFileFormat::loadFrom(
        YoinReverbAssets::yoin_bg_png,
        static_cast<size_t>(YoinReverbAssets::yoin_bg_pngSize));

    preDelayKnob   = std::make_unique<YoinKnob>(*this, *processorRef.paramPreDelay);
    earlyLevelKnob = std::make_unique<YoinKnob>(*this, *processorRef.paramEarlyLevel);
    washKnob       = std::make_unique<YoinKnob>(*this, *processorRef.paramWash);
    decayKnob      = std::make_unique<YoinKnob>(*this, *processorRef.paramDecay);
    sizeKnob       = std::make_unique<YoinKnob>(*this, *processorRef.paramSize);
    pigmentKnob    = std::make_unique<YoinKnob>(*this, *processorRef.paramPigment);
    modDepthKnob   = std::make_unique<YoinKnob>(*this, *processorRef.paramModDepth, false);
    modRateKnob    = std::make_unique<YoinKnob>(*this, *processorRef.paramModRate, false);

    edgeSlider     = std::make_unique<YoinSlider>(*this, *processorRef.paramEdge);
    dampHighSlider = std::make_unique<YoinSlider>(*this, *processorRef.paramDampHigh);
    dampMidSlider  = std::make_unique<YoinSlider>(*this, *processorRef.paramDampMid);
    dampLowSlider  = std::make_unique<YoinSlider>(*this, *processorRef.paramDampLow);
    mixSlider      = std::make_unique<YoinSlider>(*this, *processorRef.paramMix);

    for (auto* c : std::initializer_list<juce::Component*>{
             preDelayKnob.get(), earlyLevelKnob.get(), washKnob.get(), decayKnob.get(),
             sizeKnob.get(), pigmentKnob.get(), modDepthKnob.get(), modRateKnob.get(),
             edgeSlider.get(), dampHighSlider.get(), dampMidSlider.get(), dampLowSlider.get(),
             mixSlider.get() })
    {
        addAndMakeVisible(*c);
    }

    for (int i = 0; i < PluginProcessor::kNumCards; ++i)
    {
        cardButtons[static_cast<size_t>(i)] = std::make_unique<HanafudaCardButton>(*this, i);
        addAndMakeVisible(*cardButtons[static_cast<size_t>(i)]);
    }

    processorRef.getStateInformation(stateA);
    processorRef.getStateInformation(stateB);

    setOpaque(true);
    setSize(kEditorW, kEditorH);
    startTimerHz(30);
}

YoinReverbEditor::~YoinReverbEditor()
{
    juce::PopupMenu::dismissAllActiveMenus();
    stopTimer();
    setLookAndFeel(nullptr);
}

void YoinReverbEditor::resized()
{
    // Top bar interactive zones
    presetBoxBounds    = { 820, 14, 186, 28 };
    abButtonBounds     = { 1014, 14, 42, 28 };
    folderButtonBounds = { 1064, 14, 34, 28 };
    powerButtonBounds  = { 1106, 14, 68, 28 };

    // Panel I: Registration Notch (approx x: 108..426, y: 104..596)
    preDelayKnob->setBounds(142, 182, 82, 82);
    earlyLevelKnob->setBounds(142, 282, 82, 82);
    edgeSlider->setBounds(186, 540, 178, 24);

    // Panel II: Bokashi in Code (approx x: 440..760, y: 104..596)
    washKnob->setBounds(474, 198, 96, 96);
    decayKnob->setBounds(486, 336, 72, 72);
    sizeKnob->setBounds(486, 444, 72, 72);

    // Panel III: Absorbency of Paper (approx x: 772..1092, y: 104..596)
    dampHighSlider->setBounds(870, 196, 176, 22);
    dampMidSlider->setBounds(870, 244, 176, 22);
    dampLowSlider->setBounds(870, 292, 176, 22);
    pigmentKnob->setBounds(804, 340, 68, 68);
    modDepthKnob->setBounds(894, 422, 42, 42);
    modRateKnob->setBounds(990, 422, 42, 42);
    mixSlider->setBounds(836, 496, 206, 24);

    // Bottom Panel V: Twelve Cards (approx x: 96..1104, y: 608..736)
    const int cardsStartX = 290;
    const int cardW = 66;
    const int cardH = 108;
    const int cardY = 622;
    for (int i = 0; i < PluginProcessor::kNumCards; ++i)
        cardButtons[static_cast<size_t>(i)]->setBounds(cardsStartX + i * cardW, cardY, cardW - 2, cardH);
}

void YoinReverbEditor::timerCallback()
{
    preDelayKnob->syncIfDirty();
    earlyLevelKnob->syncIfDirty();
    washKnob->syncIfDirty();
    decayKnob->syncIfDirty();
    sizeKnob->syncIfDirty();
    pigmentKnob->syncIfDirty();
    modDepthKnob->syncIfDirty();
    modRateKnob->syncIfDirty();
    edgeSlider->syncIfDirty();
    dampHighSlider->syncIfDirty();
    dampMidSlider->syncIfDirty();
    dampLowSlider->syncIfDirty();
    mixSlider->syncIfDirty();

    // Repaint live stereo tail display region
    repaint(796, 528, 276, 58);
}

void YoinReverbEditor::paint(juce::Graphics& g)
{
    if (bgImage.isValid())
        g.drawImage(bgImage, getLocalBounds().toFloat(), juce::RectanglePlacement::stretchToFit);
    else
        g.fillAll(juce::Colour(0xFF1E2D40));

    // --- Top Bar: Cartouche, Cherry Sprig, Title, Preset, A|B, Folder, ON ---
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(26.0f));
    g.drawText("YOIN", 22, 6, 120, 28, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeMediumFont(12.0f));
    g.drawText(juce::String::fromUTF8("— 余韻 —"), 22, 32, 120, 16, juce::Justification::centred, false);

    drawCherrySprig(g, { 164.0f, 10.0f, 64.0f, 36.0f });

    g.setColour(kWoodText.withAlpha(0.85f));
    g.setFont(lookAndFeel->makeMediumFont(20.0f));
    g.drawText("Y O I N  —  R E V E R B", 380, 10, 420, 34, juce::Justification::centred, false);

    // Preset selector box
    g.setColour(juce::Colour(0xFF5A4E43).withAlpha(0.88f));
    g.fillRoundedRectangle(presetBoxBounds.toFloat(), 4.0f);
    g.setColour(juce::Colour(0xFF8C7E6D));
    g.drawRoundedRectangle(presetBoxBounds.toFloat(), 4.0f, 1.0f);
    g.setColour(kWoodText);
    g.setFont(lookAndFeel->makeMediumFont(11.5f));
    g.drawText("Preset: " + currentPresetName, presetBoxBounds.reduced(8, 0).withTrimmedRight(16),
               juce::Justification::centredLeft, true);
    g.drawText(juce::String::fromUTF8("▼"), presetBoxBounds.reduced(6, 0), juce::Justification::centredRight, false);

    // A|B button
    g.setColour(juce::Colour(0xFF2B2825));
    g.fillRoundedRectangle(abButtonBounds.toFloat(), 4.0f);
    g.setColour(juce::Colour(0xFF70685D));
    g.drawRoundedRectangle(abButtonBounds.toFloat(), 4.0f, 1.0f);
    g.setColour(kWoodText);
    g.setFont(lookAndFeel->makeBoldFont(11.0f));
    g.drawText(isSlotB ? "A|B*" : "A|B", abButtonBounds, juce::Justification::centred, false);

    // Folder button
    g.setColour(juce::Colour(0xFF2B2825));
    g.fillRoundedRectangle(folderButtonBounds.toFloat(), 4.0f);
    g.setColour(juce::Colour(0xFF70685D));
    g.drawRoundedRectangle(folderButtonBounds.toFloat(), 4.0f, 1.0f);
    g.setColour(kWoodText);
    g.drawRoundedRectangle(folderButtonBounds.toFloat().reduced(9.0f, 8.0f), 1.5f, 1.2f);

    // ON / OFF power pill
    const bool isOn = processorRef.paramActive->get();
    g.setColour(isOn ? juce::Colour(0xFF2B3554) : juce::Colour(0xFF282624));
    g.fillRoundedRectangle(powerButtonBounds.toFloat(), 14.0f);
    g.setColour(isOn ? kGlowBlue : juce::Colour(0xFF6B655D));
    g.drawRoundedRectangle(powerButtonBounds.toFloat(), 14.0f, 1.2f);
    g.setColour(isOn ? juce::Colour(0xFFA8BFFF) : juce::Colour(0xFF5A5650));
    g.fillEllipse(static_cast<float>(powerButtonBounds.getX() + 7),
                  static_cast<float>(powerButtonBounds.getCentreY() - 6), 12.0f, 12.0f);
    g.setColour(kWoodText);
    g.setFont(lookAndFeel->makeBoldFont(11.0f));
    g.drawText(isOn ? "ON" : "OFF", powerButtonBounds.withTrimmedLeft(20), juce::Justification::centred, false);

    // Status strip
    const int srKhz = juce::roundToInt(processorRef.getPreparedSampleRate() * 0.001);
    g.setColour(kPaperLight.withAlpha(0.85f));
    g.setFont(lookAndFeel->makeMediumFont(10.5f));
    g.drawText("VST3 | " + juce::String(srKhz) + "kHz | v1.0", 1010, 66, 160, 18, juce::Justification::centredRight, false);

    // --- Panel I: I. THE REGISTRATION NOTCH ---
    drawWoodblockStamp(g, { 122.0f, 118.0f, 34.0f, 44.0f });
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(16.0f));
    g.drawText("I. THE REGISTRATION NOTCH", 162, 118, 250, 22, juce::Justification::centredLeft, true);
    g.setColour(kIndigo);
    g.setFont(lookAndFeel->makeMediumFont(11.5f));
    g.drawText(juce::String::fromUTF8("• PRE-DELAY & EARLY REFLECTIONS"), 162, 140, 250, 16, juce::Justification::centredLeft, true);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(13.0f));
    g.drawText("PRE-DELAY", 236, 198, 130, 18, juce::Justification::centredLeft, false);
    g.setFont(lookAndFeel->makeMediumFont(13.0f));
    g.drawText(juce::String(processorRef.paramPreDelay->get(), 0) + " ms", 236, 218, 130, 18, juce::Justification::centredLeft, false);

    g.setFont(lookAndFeel->makeBoldFont(13.0f));
    g.drawText("EARLY LEVEL", 236, 298, 130, 18, juce::Justification::centredLeft, false);
    g.setFont(lookAndFeel->makeMediumFont(13.0f));
    g.drawText(juce::String(processorRef.paramEarlyLevel->get(), 1) + " dB", 236, 318, 130, 18, juce::Justification::centredLeft, false);

    g.setFont(lookAndFeel->makeBoldFont(12.0f));
    g.drawText("24-TAP EARLY REFLECTIONS", 122, 384, 290, 18, juce::Justification::centred, false);
    drawEarlyReflectionsPlot(g, { 126.0f, 408.0f, 282.0f, 78.0f });

    g.setColour(kIndigo);
    g.setFont(lookAndFeel->makeMediumFont(10.5f));
    g.drawText(juce::String::fromUTF8("cedar • shoji • stone lantern • ITD spread"), 122, 500, 290, 16, juce::Justification::centred, false);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(10.5f));
    g.drawText("EDGE:", 126, 542, 52, 20, juce::Justification::centredRight, false);
    const float edgeVal = processorRef.paramEdge->get();
    g.drawText(edgeVal > 60.0f ? "SOFT" : (edgeVal < 35.0f ? "CRISP" : "WARM"),
               368, 542, 48, 20, juce::Justification::centredLeft, false);

    // --- Panel II: II. BOKASHI IN CODE ---
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(16.0f));
    g.drawText(juce::String::fromUTF8("II. BOKASHI IN CODE •"), 454, 118, 290, 22, juce::Justification::centred, true);
    g.setColour(kIndigo);
    g.setFont(lookAndFeel->makeMediumFont(11.5f));
    g.drawText("DIFFUSER & SIXTEEN-BLOCK FDN", 454, 140, 290, 16, juce::Justification::centred, true);

    drawInkHalo(g, washKnob->getBounds().getCentre().toFloat(), 58.0f);
    drawInkHalo(g, sizeKnob->getBounds().getCentre().toFloat(), 44.0f);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(13.0f));
    g.drawText("WASH", 474, 178, 96, 18, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeMediumFont(12.5f));
    g.drawText(juce::String(processorRef.paramWash->get(), 0) + "%", 474, 296, 96, 18, juce::Justification::centred, false);

    g.setFont(lookAndFeel->makeBoldFont(12.0f));
    g.drawText("DECAY", 474, 318, 96, 16, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeMediumFont(12.0f));
    g.drawText(juce::String(processorRef.paramDecay->get(), 1) + " s", 474, 410, 96, 16, juce::Justification::centred, false);

    g.setFont(lookAndFeel->makeBoldFont(12.0f));
    g.drawText("SIZE", 474, 428, 96, 16, juce::Justification::centred, false);
    const float sz = processorRef.paramSize->get();
    const juce::String szLabel = sz < 35.0f ? "SMALL ROOM" : (sz < 72.0f ? "MEDIUM HALL" : "VAST TEMPLE");
    g.setFont(lookAndFeel->makeMediumFont(11.5f));
    g.drawText(juce::String(sz, 0) + "%", 474, 518, 96, 15, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeBoldFont(10.0f));
    g.drawText(szLabel, 456, 533, 132, 15, juce::Justification::centred, false);

    drawHadamardDiagram(g, { 596.0f, 326.0f, 148.0f, 176.0f });

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(10.0f));
    g.drawText(juce::String::fromUTF8("16-CHANNEL FDN • PRIME DELAYS • HADAMARD MATRIX"),
               448, 560, 304, 16, juce::Justification::centred, false);

    // --- Panel III: III. ABSORBENCY OF PAPER ---
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(16.0f));
    g.drawText(juce::String::fromUTF8("III. ABSORBENCY OF PAPER •"), 784, 118, 296, 22, juce::Justification::centred, true);
    g.setColour(kIndigo);
    g.setFont(lookAndFeel->makeMediumFont(11.5f));
    g.drawText("DAMPING & TEXTURE", 784, 140, 296, 16, juce::Justification::centred, true);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(11.0f));
    g.drawText("DAMPING", 788, 198, 76, 18, juce::Justification::centredLeft, false);
    g.drawText("MID",     788, 246, 76, 18, juce::Justification::centredLeft, false);
    g.drawText("LOW",     788, 294, 76, 18, juce::Justification::centredLeft, false);

    g.setFont(lookAndFeel->makeBoldFont(10.5f));
    g.drawText("HIGH", 870, 180, 176, 14, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeMediumFont(11.0f));
    g.drawText(juce::String(processorRef.paramDampHigh->get(), 1) + " dB @ 8k",   870, 218, 176, 16, juce::Justification::centred, false);
    g.drawText(juce::String(processorRef.paramDampMid->get(), 1)  + " dB @ 1k",   870, 266, 176, 16, juce::Justification::centred, false);
    g.drawText(juce::String(processorRef.paramDampLow->get(), 1)  + " dB @ 120Hz",870, 314, 176, 16, juce::Justification::centred, false);

    drawInkDrop(g, 1062.0f, 207.0f, 8.0f);
    drawInkDrop(g, 1062.0f, 255.0f, 7.0f);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(12.5f));
    g.drawText("MINERAL PIGMENT", 880, 344, 180, 18, juce::Justification::centredLeft, false);
    g.setFont(lookAndFeel->makeMediumFont(12.5f));
    g.drawText(juce::String(processorRef.paramPigment->get(), 0) + "%", 880, 362, 180, 18, juce::Justification::centredLeft, false);
    g.setColour(kInkMuted);
    g.setFont(lookAndFeel->makeRegularFont(10.0f));
    g.drawText("soft-clip / even harmonics", 880, 380, 180, 14, juce::Justification::centredLeft, false);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(11.0f));
    g.drawText("MODULATION", 870, 404, 184, 16, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeMediumFont(10.0f));
    g.drawText("DEPTH  " + juce::String(processorRef.paramModDepth->get(), 0) + "%", 864, 464, 100, 14, juce::Justification::centred, false);
    g.drawText("RATE  " + juce::String(processorRef.paramModRate->get(), 2) + " Hz", 964, 464, 104, 14, juce::Justification::centred, false);
    g.setColour(kInkMuted);
    g.setFont(lookAndFeel->makeRegularFont(9.5f));
    g.drawText(juce::String::fromUTF8("asynchronous • willow drift • cubic interpolation"), 796, 478, 276, 14, juce::Justification::centred, false);

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(11.0f));
    g.drawText("MIX", 836, 490, 206, 12, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeBoldFont(10.0f));
    g.drawText("DRY", 796, 498, 36, 18, juce::Justification::centredRight, false);
    g.drawText("WET", 1044, 498, 36, 18, juce::Justification::centredLeft, false);
    g.setFont(lookAndFeel->makeMediumFont(11.0f));
    g.drawText(juce::String(processorRef.paramMix->get(), 0) + "%", 836, 514, 206, 14, juce::Justification::centred, false);

    drawTailWaveDisplay(g, { 798.0f, 532.0f, 272.0f, 50.0f });

    // --- Bottom Panel V: The Twelve Cards ---
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(16.0f));
    g.drawText("V. THE TWELVE CARDS", 108, 634, 174, 22, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeMediumFont(12.5f));
    g.drawText("MACRO-TOPOLOGY", 108, 658, 174, 18, juce::Justification::centred, false);
    g.drawText("MORPHING", 108, 676, 174, 18, juce::Justification::centred, false);

    // --- Footer Strip ---
    g.setColour(kInkDark.withAlpha(0.85f));
    g.setFont(lookAndFeel->makeBoldFont(9.5f));
    g.drawText(juce::String::fromUTF8("INPUT → DIFFUSER → FDN16 → DAMPING → MOD → OUTPUT"),
               24, 764, 380, 18, juce::Justification::centredLeft, false);
    g.setFont(lookAndFeel->makeMediumFont(11.5f));
    g.drawText(juce::String::fromUTF8("— when the bell stops, the paper drinks the sound —"),
               400, 763, 400, 18, juce::Justification::centred, false);
    g.setFont(lookAndFeel->makeBoldFont(9.5f));
    g.drawText(juce::String::fromUTF8("TAP THE CARD TO MORPH • HOLD SHIFT FOR FINE"),
               816, 764, 360, 18, juce::Justification::centredRight, false);
}

void YoinReverbEditor::mouseDown(const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    if (presetBoxBounds.contains(pos))
    {
        showPresetMenu();
        return;
    }
    if (abButtonBounds.contains(pos))
    {
        toggleAB();
        return;
    }
    if (folderButtonBounds.contains(pos))
    {
        showPresetMenu();
        return;
    }
    if (powerButtonBounds.contains(pos))
    {
        if (e.mods.isPopupMenu())
        {
            showContextMenuForParameter(*processorRef.paramActive, *this);
            return;
        }
        auto* p = processorRef.paramActive;
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->get() ? 0.0f : 1.0f);
        p->endChangeGesture();
        repaint();
        return;
    }
}

void YoinReverbEditor::showContextMenuForParameter(juce::AudioProcessorParameter& param, juce::Component& target)
{
    if (auto* hostContext = getHostContext())
    {
        if (auto menu = hostContext->getContextMenuForParameter(&param))
        {
            auto hostPopup = menu->getEquivalentPopupMenu();
            if (hostPopup.getNumItems() > 0)
            {
                hostPopup.addSeparator();
                hostPopup.addItem("Reset to Default", [&param]
                {
                    param.beginChangeGesture();
                    param.setValueNotifyingHost(param.getDefaultValue());
                    param.endChangeGesture();
                });
                hostPopup.setLookAndFeel(lookAndFeel.get());
                hostPopup.showMenuAsync(
                    juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition());
                return;
            }
        }
    }

    juce::PopupMenu fallback;
    fallback.setLookAndFeel(lookAndFeel.get());
    fallback.addItem(1, "Reset to Default");
    fallback.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&target).withMousePosition(),
        [&param](int result)
        {
            if (result == 1)
            {
                param.beginChangeGesture();
                param.setValueNotifyingHost(param.getDefaultValue());
                param.endChangeGesture();
            }
        });
}

void YoinReverbEditor::showPresetMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel(lookAndFeel.get());
    menu.addItem(1, "Default (Willow in Rain)");
    menu.addSeparator();
    for (int i = 0; i < PluginProcessor::kNumCards; ++i)
    {
        const auto& m = kCardMeta[static_cast<size_t>(i)];
        menu.addItem(100 + i, juce::String(m.month) + " — " + m.jpName + " " + m.enName,
                     true, processorRef.paramCard->getIndex() == i);
    }

    juce::Component::SafePointer<YoinReverbEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(presetBoxBounds)),
                       [safe](int res)
                       {
                           if (safe == nullptr || res == 0) return;
                           if (res == 1)
                           {
                               for (auto* p : safe->processorRef.getParameters())
                               {
                                   p->beginChangeGesture();
                                   p->setValueNotifyingHost(p->getDefaultValue());
                                   p->endChangeGesture();
                               }
                               safe->currentPresetName = "Willow in Rain";
                               safe->repaint();
                           }
                           else if (res >= 100 && res < 100 + PluginProcessor::kNumCards)
                           {
                               safe->applyCardPreset(res - 100);
                           }
                       });
}

void YoinReverbEditor::toggleAB()
{
    if (!isSlotB)
    {
        processorRef.getStateInformation(stateA);
        processorRef.setStateInformation(stateB.getData(), static_cast<int>(stateB.getSize()));
        isSlotB = true;
    }
    else
    {
        processorRef.getStateInformation(stateB);
        processorRef.setStateInformation(stateA.getData(), static_cast<int>(stateA.getSize()));
        isSlotB = false;
    }
    repaint();
}

void YoinReverbEditor::applyCardPreset(int cardIndex)
{
    auto* cardParam = processorRef.paramCard;
    cardParam->beginChangeGesture();
    cardParam->setValueNotifyingHost(cardParam->convertTo0to1(static_cast<float>(cardIndex)));
    cardParam->endChangeGesture();
    currentPresetName = kCardMeta[static_cast<size_t>(cardIndex)].jpName;
    repaint();
}

void YoinReverbEditor::drawWoodblockStamp(juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour(juce::Colour(0xFF5D402C));
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(kInkDark);
    g.drawRoundedRectangle(r, 3.0f, 1.3f);
    g.setColour(juce::Colour(0xFF3A2518));
    for (int i = 1; i <= 4; ++i)
    {
        const float y = r.getY() + r.getHeight() * (static_cast<float>(i) / 5.0f);
        g.drawLine(r.getX() + 4.0f, y, r.getRight() - 4.0f, y, 1.0f);
    }
}

void YoinReverbEditor::drawEarlyReflectionsPlot(juce::Graphics& g, juce::Rectangle<float> r) const
{
    const float midY = r.getCentreY() - 6.0f;
    g.setColour(kInkDark.withAlpha(0.55f));
    g.drawHorizontalLine(juce::roundToInt(midY), r.getX(), r.getRight());

    const float edgeNorm = processorRef.paramEdge->get() * 0.01f;
    constexpr int numStems = 36;
    for (int i = 0; i < numStems; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(numStems - 1);
        const float x = r.getX() + 6.0f + t * (r.getWidth() - 12.0f);
        const float env = std::exp(-1.4f * std::abs(t - 0.38f));
        const float wave = 0.35f + 0.65f * std::abs(std::sin(static_cast<float>(i) * 1.93f + 0.5f));
        const float h = (10.0f + 22.0f * env * wave) * (1.0f - 0.25f * edgeNorm);
        g.setColour((i % 2 == 0) ? kInkDark.withAlpha(0.85f) : kIndigo.withAlpha(0.80f));
        g.drawLine(x, midY - h, x, midY + h, 1.4f);
    }

    // L • • • R spread indicator
    const float dotY = r.getBottom() - 6.0f;
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(11.0f));
    g.drawText("L", static_cast<int>(r.getX()), static_cast<int>(dotY - 7), 16, 14, juce::Justification::centred, false);
    g.drawText("R", static_cast<int>(r.getRight() - 16), static_cast<int>(dotY - 7), 16, 14, juce::Justification::centred, false);
    for (int d = 0; d < 17; ++d)
    {
        const float dx = r.getX() + 24.0f + static_cast<float>(d) * ((r.getWidth() - 48.0f) / 16.0f);
        g.fillEllipse(dx - 1.5f, dotY - 1.5f, 3.0f, 3.0f);
    }
}

void YoinReverbEditor::drawHadamardDiagram(juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeRegularFont(9.5f));
    g.drawText(juce::String::fromUTF8("cross-feed → orthogonal scattering"),
               r.withHeight(14.0f).translated(0.0f, -14.0f).toNearestInt(), juce::Justification::centred, false);

    const float cellW = r.getWidth() / 4.0f;
    const float cellH = (r.getHeight() - 28.0f) / 4.0f;
    for (int row = 0; row < 4; ++row)
    {
        for (int col = 0; col < 4; ++col)
        {
            const float cx = r.getX() + (static_cast<float>(col) + 0.5f) * cellW;
            const float cy = r.getY() + 8.0f + (static_cast<float>(row) + 0.5f) * cellH;
            juce::Path hex;
            const float rad = juce::jmin(cellW, cellH) * 0.44f;
            for (int k = 0; k < 6; ++k)
            {
                const float a = static_cast<float>(k) * 1.0471975f + 0.5235987f;
                const float px = cx + rad * std::cos(a);
                const float py = cy + rad * std::sin(a);
                if (k == 0) hex.startNewSubPath(px, py);
                else hex.lineTo(px, py);
            }
            hex.closeSubPath();
            g.setColour(kInkDark.withAlpha(0.75f));
            g.strokePath(hex, juce::PathStrokeType(1.0f));
            g.setColour(kIndigo);
            g.fillEllipse(cx - 2.0f, cy - 2.0f, 4.0f, 4.0f);
        }
    }

    g.setColour(kInkDark);
    g.setFont(lookAndFeel->makeBoldFont(11.5f));
    g.drawText(juce::String::fromUTF8("FDN ×16"),
               r.withY(r.getBottom() - 18.0f).withHeight(18.0f).toNearestInt(),
               juce::Justification::centred, false);
}

void YoinReverbEditor::drawTailWaveDisplay(juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour(kIndigo.withAlpha(0.92f));
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(kInkDark);
    g.drawRoundedRectangle(r, 3.0f, 1.0f);

    juce::Path wave;
    const float bottom = r.getBottom() - 3.0f;
    wave.startNewSubPath(r.getX() + 2.0f, bottom);
    for (int i = 0; i < PluginProcessor::kScopeSize; ++i)
    {
        const float x = r.getX() + 2.0f + (r.getWidth() - 4.0f)
                      * static_cast<float>(i) / static_cast<float>(PluginProcessor::kScopeSize - 1);
        const float val = processorRef.getTailScopeSample(i);
        const float idle = 0.14f + 0.10f * std::sin(static_cast<float>(i) * 0.19f);
        const float y = bottom - juce::jmax(val, idle) * (r.getHeight() - 8.0f);
        wave.lineTo(x, y);
    }
    wave.lineTo(r.getRight() - 2.0f, bottom);
    wave.closeSubPath();

    g.setColour(kPaperLight.withAlpha(0.55f));
    g.fillPath(wave);
    g.setColour(kPaperLight.withAlpha(0.90f));
    g.strokePath(wave, juce::PathStrokeType(1.1f));

    g.setColour(kPaperLight);
    g.setFont(lookAndFeel->makeBoldFont(10.0f));
    g.drawText("L", static_cast<int>(r.getX() + 4), static_cast<int>(r.getBottom() - 16), 14, 14, juce::Justification::centredLeft, false);
    g.drawText("R", static_cast<int>(r.getRight() - 18), static_cast<int>(r.getBottom() - 16), 14, 14, juce::Justification::centredRight, false);
}

void YoinReverbEditor::drawInkHalo(juce::Graphics& g, juce::Point<float> centre, float radius) const
{
    juce::ColourGradient halo(kIndigoSoft.withAlpha(0.32f), centre.x, centre.y,
                              kIndigoSoft.withAlpha(0.0f), centre.x + radius, centre.y + radius, true);
    g.setGradientFill(halo);
    g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);
}

void YoinReverbEditor::drawInkDrop(juce::Graphics& g, float cx, float cy, float size) const
{
    juce::Path drop;
    drop.startNewSubPath(cx, cy - size);
    drop.quadraticTo(cx + size * 0.85f, cy + size * 0.2f, cx, cy + size * 0.9f);
    drop.quadraticTo(cx - size * 0.85f, cy + size * 0.2f, cx, cy - size);
    drop.closeSubPath();
    g.setColour(kIndigoSoft.withAlpha(0.75f));
    g.fillPath(drop);
    g.setColour(kInkDark.withAlpha(0.75f));
    g.strokePath(drop, juce::PathStrokeType(0.9f));
}

void YoinReverbEditor::drawCherrySprig(juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour(juce::Colour(0xFFB5A795));
    g.drawLine(r.getX(), r.getBottom() - 4.0f, r.getRight() - 8.0f, r.getY() + 10.0f, 1.4f);
    g.setColour(kPaperLight.withAlpha(0.88f));
    g.fillEllipse(r.getCentreX() - 4.0f, r.getCentreY() - 6.0f, 9.0f, 9.0f);
    g.fillEllipse(r.getRight() - 16.0f, r.getY() + 4.0f, 8.0f, 8.0f);
}
