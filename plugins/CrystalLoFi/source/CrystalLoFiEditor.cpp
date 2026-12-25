#include "CrystalLoFiEditor.h"

#include <array>
#include <cmath>

namespace
{

// ---- NES palette -----------------------------------------------------------
const juce::Colour kBlack { 0xFF000000 };
const juce::Colour kWhite { 0xFFFCFCFC };
const juce::Colour kGray { 0xFFA4A4A4 };
const juce::Colour kDarkGray { 0xFF585858 };
const juce::Colour kYellow { 0xFFF8B800 };
const juce::Colour kRed { 0xFFD82800 };
const juce::Colour kBlue { 0xFF0058F8 };
const juce::Colour kGreen { 0xFF00A800 };

// ---- 5x7 pixel font --------------------------------------------------------
// One glyph per character we ever draw. Bit 4 (0x10) is the leftmost pixel.
struct PixelGlyph
{
    char character;
    std::array<juce::uint8, 7> rows;
};

constexpr std::array<PixelGlyph, 56> kFontGlyphs
{ {
    { 'A', { 0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001 } },
    { 'B', { 0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110 } },
    { 'C', { 0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110 } },
    { 'D', { 0b11100, 0b10010, 0b10001, 0b10001, 0b10001, 0b10010, 0b11100 } },
    { 'E', { 0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111 } },
    { 'F', { 0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000 } },
    { 'G', { 0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111 } },
    { 'H', { 0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001 } },
    { 'I', { 0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110 } },
    { 'J', { 0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100 } },
    { 'K', { 0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001 } },
    { 'L', { 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111 } },
    { 'M', { 0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001 } },
    { 'N', { 0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001 } },
    { 'O', { 0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110 } },
    { 'P', { 0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000 } },
    { 'Q', { 0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101 } },
    { 'R', { 0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001 } },
    { 'S', { 0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110 } },
    { 'T', { 0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100 } },
    { 'U', { 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110 } },
    { 'V', { 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100 } },
    { 'W', { 0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010 } },
    { 'X', { 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b01010, 0b10001 } },
    { 'Y', { 0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100 } },
    { 'Z', { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111 } },
    { '0', { 0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110 } },
    { '1', { 0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110 } },
    { '2', { 0b01110, 0b10001, 0b00001, 0b00110, 0b01000, 0b10000, 0b11111 } },
    { '3', { 0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110 } },
    { '4', { 0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010 } },
    { '5', { 0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110 } },
    { '6', { 0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110 } },
    { '7', { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000 } },
    { '8', { 0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110 } },
    { '9', { 0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100 } },
    { ' ', { 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000 } },
    { '.', { 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100 } },
    { ',', { 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b00100, 0b01000 } },
    { ':', { 0b00000, 0b01100, 0b01100, 0b00000, 0b01100, 0b01100, 0b00000 } },
    { '-', { 0b00000, 0b00000, 0b00000, 0b01111, 0b00000, 0b00000, 0b00000 } },
    { '+', { 0b00000, 0b00100, 0b00100, 0b01111, 0b00100, 0b00100, 0b00000 } },
    { '/', { 0b00001, 0b00010, 0b00010, 0b00100, 0b01000, 0b01000, 0b10000 } },
    { '%', { 0b11001, 0b11010, 0b00010, 0b00100, 0b01000, 0b01011, 0b10011 } },
    { '<', { 0b00010, 0b00100, 0b01000, 0b10000, 0b01000, 0b00100, 0b00010 } },
    { '>', { 0b01000, 0b00100, 0b00010, 0b00001, 0b00010, 0b00100, 0b01000 } },
    { '(', { 0b00010, 0b00100, 0b01000, 0b01000, 0b01000, 0b00100, 0b00010 } },
    { ')', { 0b01000, 0b00100, 0b00010, 0b00010, 0b00010, 0b00100, 0b01000 } },
    { '*', { 0b00100, 0b10101, 0b01110, 0b11111, 0b01110, 0b10101, 0b00100 } },
    { '\'', { 0b00100, 0b00100, 0b01000, 0b00000, 0b00000, 0b00000, 0b00000 } },
    { '!', { 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000, 0b00100 } },
    { '?', { 0b01110, 0b10001, 0b00001, 0b00110, 0b00100, 0b00000, 0b00100 } },
    { '=', { 0b00000, 0b00000, 0b11111, 0b00000, 0b11111, 0b00000, 0b00000 } },
    { '#', { 0b01010, 0b01010, 0b11111, 0b01010, 0b11111, 0b01010, 0b01010 } },
    { '_', { 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b11111 } },
    { ';', { 0b00000, 0b01100, 0b01100, 0b00000, 0b01100, 0b00100, 0b01000 } },
} };

const PixelGlyph& glyphFor(char character)
{
    for (const auto& glyph : kFontGlyphs)
        if (glyph.character == character)
            return glyph;
    return kFontGlyphs[36]; // space
}

int pixelTextWidth(const juce::String& text, int scale)
{
    if (text.isEmpty())
        return 0;
    return text.length() * 6 * scale - scale;
}

void drawPixelText(juce::Graphics& g, const juce::String& textToDraw, int x, int y, int scale,
                   juce::Colour colour)
{
    const auto text = textToDraw.toUpperCase();
    g.setColour(colour);
    for (int i = 0; i < text.length(); ++i)
    {
        const auto& glyph = glyphFor(text[i]);
        for (int row = 0; row < 7; ++row)
        {
            const auto bits = glyph.rows[static_cast<size_t>(row)];
            for (int col = 0; col < 5; ++col)
            {
                if ((bits & (0x10 >> col)) != 0)
                    g.fillRect(x + i * 6 * scale + col * scale, y + row * scale, scale, scale);
            }
        }
    }
}

void drawPixelTextRight(juce::Graphics& g, const juce::String& text, int rightX, int y, int scale,
                        juce::Colour colour)
{
    drawPixelText(g, text, rightX - pixelTextWidth(text.toUpperCase(), scale), y, scale, colour);
}

void drawPixelTextCentred(juce::Graphics& g, const juce::String& text, int centreX, int y, int scale,
                          juce::Colour colour)
{
    drawPixelText(g, text, centreX - pixelTextWidth(text.toUpperCase(), scale) / 2, y, scale, colour);
}

// The NES window frame: thick outer border, thin inner border, and a square
// block at each inner corner -- the shape every FF1/II menu window shares.
void drawFFWindow(juce::Graphics& g, juce::Rectangle<int> rect)
{
    g.setColour(kBlack);
    g.fillRect(rect);

    g.setColour(kWhite);
    const int w = rect.getWidth();
    const int h = rect.getHeight();
    const int x = rect.getX();
    const int y = rect.getY();

    // Outer border (6 px).
    g.fillRect(x, y, w, 6);
    g.fillRect(x, y + h - 6, w, 6);
    g.fillRect(x, y, 6, h);
    g.fillRect(x + w - 6, y, 6, h);

    // Inner border inset by 12 px (3 px line).
    const int ix = x + 12;
    const int iy = y + 12;
    const int iw = w - 24;
    const int ih = h - 24;
    g.fillRect(ix, iy, iw, 3);
    g.fillRect(ix, iy + ih - 3, iw, 3);
    g.fillRect(ix, iy, 3, ih);
    g.fillRect(ix + iw - 3, iy, 3, ih);

    // Corner blocks between the two borders.
    constexpr int block = 9;
    g.fillRect(x + 9, y + 9, block, block);
    g.fillRect(x + w - 18, y + 9, block, block);
    g.fillRect(x + 9, y + h - 18, block, block);
    g.fillRect(x + w - 18, y + h - 18, block, block);
}

void drawWindowHeading(juce::Graphics& g, juce::Rectangle<int> rect, const juce::String& title)
{
    g.setColour(kWhite);
    g.fillRect(rect.getX() + 24, rect.getY() + 25, 6, 6);
    drawPixelText(g, title, rect.getX() + 39, rect.getY() + 18, 3, kWhite);
}

// White glove cursor, pointing right, drawn as a pixel map (15 x 10).
void drawGloveCursor(juce::Graphics& g, int x, int y)
{
    static constexpr char const* const hand[] = {
        ".....XXXXXX....",
        "....XXXXXXXX...",
        "...XXXXXXXXXX..",
        "..XXXXXXXXXXXX.",
        ".XXXXXX.XXXXX..",
        "XXXXXX...XXXX..",
        "XXXXXX...XXX...",
        ".XXXXX....XX...",
        "..XXXX.........",
        "...XX..........",
    };
    g.setColour(kWhite);
    constexpr int scale = 2;
    for (int row = 0; row < 10; ++row)
        for (int col = 0; col < 15; ++col)
            if (hand[row][col] == 'X')
                g.fillRect(x + col * scale, y + row * scale, scale, scale);
}

// Pixel gem: W = white edge, L = lit facet, X = body, D = shaded facet.
void drawCrystal(juce::Graphics& g, int x, int y, juce::Colour bodyColour)
{
    static constexpr char const* const gem[] = {
        "....W....",
        "...WLW...",
        "..WLXXDW.",
        ".WLXXXDDW",
        "WLXXXXDDW",
        "WLXXXXDDW",
        ".WLXXXDDW",
        "..WLXXDW.",
        "...WLW...",
        "....W....",
    };
    const auto lit = bodyColour.interpolatedWith(kWhite, 0.55f);
    const auto shaded = bodyColour.darker(0.65f);
    constexpr int scale = 3;
    for (int row = 0; row < 10; ++row)
    {
        for (int col = 0; col < 9; ++col)
        {
            const char pixel = gem[row][col];
            if (pixel == '.')
                continue;
            g.setColour(pixel == 'W' ? kWhite : pixel == 'L' ? lit : pixel == 'D' ? shaded : bodyColour);
            g.fillRect(x + col * scale, y + row * scale, scale, scale);
        }
    }
}

juce::String formatNoteName(int noteNumber)
{
    if (noteNumber < 0 || noteNumber > 127)
        return "--";
    static constexpr char const* const names[] = { "C", "C#", "D", "D#", "E", "F", "F#",
                                                   "G", "G#", "A", "A#", "B" };
    return juce::String(names[noteNumber % 12]) + juce::String(noteNumber / 12 - 1);
}

// White notes for the two-octave keybed, C3..B4.
constexpr std::array<int, 14> kWhiteNotes { 48, 50, 52, 53, 55, 57, 59, 60, 62, 64, 65, 67, 69, 71 };

} // namespace

//==============================================================================
CrystalLoFiEditor::ParamRow::ParamRow(CrystalLoFiEditor& editorToUse, const juce::String& parameterIdToUse,
                                      const juce::String& labelToUse, const juce::String& descriptionToUse)
    : editor(editorToUse),
      processor(editorToUse.processor),
      parameterId(parameterIdToUse),
      label(labelToUse),
      description(descriptionToUse)
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);

    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setRange(0.0, 1.0, 0.0);
    slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slider.setSliderSnapsToMousePosition(false);
    slider.setAlpha(0.0f); // the row paints the FF bar; the slider only takes the drag

    if (auto* parameter = processor.parameters.getParameter(parameterIdToUse))
        slider.setDoubleClickReturnValue(true, parameter->getDefaultValue());

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        processor.parameters, parameterIdToUse, slider);

    slider.onDragStart = [this]
    {
        dragging = true;
        editor.selectRow(this, label, description, getValueText());
        repaint();
    };
    slider.onDragEnd = [this]
    {
        dragging = false;
        editor.selectRow(this, label, description, getValueText());
        repaint();
    };

    addAndMakeVisible(slider);
    slider.addMouseListener(this, false); // hovering the bar itself highlights the row too
    lastSyncedValue = static_cast<float>(slider.getValue());
}

CrystalLoFiEditor::ParamRow::~ParamRow()
{
    slider.removeMouseListener(this);
}

juce::Rectangle<int> CrystalLoFiEditor::ParamRow::barBounds() const noexcept
{
    return { 36, getHeight() - 15, juce::jmax(30, getWidth() - 42), 12 };
}

void CrystalLoFiEditor::ParamRow::paint(juce::Graphics& g)
{
    const bool active = isHoveredOrDragging();
    const auto valueColour = active ? kYellow : kWhite;

    if (active)
    {
        const int bob = ((editor.timerTick / 10) % 2) * 2;
        drawGloveCursor(g, 2, (getHeight() - 20) / 2 + bob);
    }

    drawPixelText(g, label, 36, 1, 2, active ? kWhite : kGray);

    juce::String valueText;
    if (auto* parameter = processor.parameters.getParameter(parameterId))
        valueText = parameter->getCurrentValueAsText().toUpperCase();
    drawPixelTextRight(g, valueText, getWidth() - 6, 0, 3, valueColour);

    const auto bar = barBounds();
    g.setColour(kBlack);
    g.fillRect(bar);
    g.setColour(kWhite);
    g.fillRect(bar.getX(), bar.getY(), bar.getWidth(), 3);
    g.fillRect(bar.getX(), bar.getBottom() - 3, bar.getWidth(), 3);
    g.fillRect(bar.getX(), bar.getY(), 3, bar.getHeight());
    g.fillRect(bar.getRight() - 3, bar.getY(), 3, bar.getHeight());

    const int innerX = bar.getX() + 3;
    const int innerWidth = bar.getWidth() - 6;
    const int blockCount = juce::jmax(1, innerWidth / 9);
    const int litCount = juce::roundToInt(blockCount * static_cast<float>(slider.getValue()));
    for (int i = 0; i < blockCount; ++i)
    {
        g.setColour(i < litCount ? kWhite : kDarkGray);
        g.fillRect(innerX + i * 9, bar.getY() + 3, 6, 6);
    }
}

void CrystalLoFiEditor::ParamRow::resized()
{
    slider.setBounds(barBounds());
}

void CrystalLoFiEditor::ParamRow::mouseEnter(const juce::MouseEvent&)
{
    hovered = true;
    editor.selectRow(this, label, description, getValueText());
    repaint();
}

void CrystalLoFiEditor::ParamRow::mouseExit(const juce::MouseEvent&)
{
    hovered = false;
    editor.clearSelectionIf(this);
    repaint();
}

juce::String CrystalLoFiEditor::ParamRow::getValueText() const
{
    if (auto* parameter = processor.parameters.getParameter(parameterId))
        return parameter->getCurrentValueAsText().toUpperCase();
    return {};
}

void CrystalLoFiEditor::ParamRow::syncIfChanged()
{
    const float value = static_cast<float>(slider.getValue());
    if (std::abs(value - lastSyncedValue) > 1.0e-6f)
    {
        lastSyncedValue = value;
        repaint();
        if (isHoveredOrDragging())
            editor.selectRow(this, label, description, getValueText());
    }
}

//==============================================================================
CrystalLoFiEditor::ChoiceRow::ChoiceRow(CrystalLoFiEditor& editorToUse, const juce::String& labelToUse,
                                        const juce::String& descriptionToUse)
    : editor(editorToUse),
      processor(editorToUse.processor),
      label(labelToUse),
      description(descriptionToUse)
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

CrystalLoFiEditor::ChoiceRow::~ChoiceRow() = default;

void CrystalLoFiEditor::ChoiceRow::paint(juce::Graphics& g)
{
    if (hovered)
        drawGloveCursor(g, 2, (getHeight() - 20) / 2);

    drawPixelText(g, label, 36, 11, 2, hovered ? kWhite : kGray);

    const int boxWidth = 222;
    const juce::Rectangle<int> box { getWidth() - boxWidth - 6, 3, boxWidth, 30 };

    g.setColour(kBlack);
    g.fillRect(box);
    g.setColour(kWhite);
    g.fillRect(box.getX(), box.getY(), box.getWidth(), 3);
    g.fillRect(box.getX(), box.getBottom() - 3, box.getWidth(), 3);
    g.fillRect(box.getX(), box.getY(), 3, box.getHeight());
    g.fillRect(box.getRight() - 3, box.getY(), 3, box.getHeight());
    // Corner blocks, the same furniture as the big windows at half scale.
    g.fillRect(box.getX() + 6, box.getY() + 6, 6, 6);
    g.fillRect(box.getRight() - 12, box.getY() + 6, 6, 6);
    g.fillRect(box.getX() + 6, box.getBottom() - 12, 6, 6);
    g.fillRect(box.getRight() - 12, box.getBottom() - 12, 6, 6);

    const auto arrowColour = hovered ? kYellow : kWhite;
    drawPixelText(g, "<", box.getX() + 15, box.getY() + 5, 3, arrowColour);
    drawPixelTextRight(g, ">", box.getRight() - 15, box.getY() + 5, 3, arrowColour);

    juce::String valueText;
    if (auto* parameter = processor.parameters.getParameter("wave"))
        valueText = parameter->getCurrentValueAsText().toUpperCase();
    drawPixelTextCentred(g, valueText, box.getCentreX(), box.getY() + 5, 3, kWhite);
}

void CrystalLoFiEditor::ChoiceRow::mouseDown(const juce::MouseEvent& event)
{
    if (event.mods.isLeftButtonDown())
    {
        if (event.x < getWidth() / 3)
            step(-1);
        else if (event.x > (getWidth() * 2) / 3)
            step(1);
    }
}

void CrystalLoFiEditor::ChoiceRow::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (wheel.deltaY > 0.0f)
        step(1);
    else if (wheel.deltaY < 0.0f)
        step(-1);
}

void CrystalLoFiEditor::ChoiceRow::mouseEnter(const juce::MouseEvent&)
{
    hovered = true;
    juce::String valueText;
    if (auto* parameter = processor.parameters.getParameter("wave"))
        valueText = parameter->getCurrentValueAsText().toUpperCase();
    editor.selectRow(this, label, description, valueText);
    repaint();
}

void CrystalLoFiEditor::ChoiceRow::mouseExit(const juce::MouseEvent&)
{
    hovered = false;
    editor.clearSelectionIf(this);
    repaint();
}

void CrystalLoFiEditor::ChoiceRow::syncIfChanged()
{
    int index = 0;
    if (auto* parameter = processor.parameters.getParameter("wave"))
        index = juce::roundToInt(parameter->getValue() * static_cast<float>(crystal_lofi::numWaves - 1));
    if (index != lastIndex)
    {
        lastIndex = index;
        repaint();
    }
}

void CrystalLoFiEditor::ChoiceRow::step(int delta)
{
    auto* parameter = processor.parameters.getParameter("wave");
    if (parameter == nullptr || delta == 0)
        return;

    const int count = crystal_lofi::numWaves;
    const int current = juce::roundToInt(parameter->getValue() * static_cast<float>(count - 1));
    const int next = ((current + delta) % count + count) % count;

    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(static_cast<float>(next) / static_cast<float>(count - 1));
    parameter->endChangeGesture();

    juce::String valueText;
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(parameter))
        valueText = choice->getCurrentChoiceName().toUpperCase();
    editor.selectRow(this, label, description, valueText);
    repaint();
}

//==============================================================================
CrystalLoFiEditor::Keybed::Keybed(CrystalLoFiEditor& editorToUse)
    : editor(editorToUse), processor(editorToUse.processor)
{
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

CrystalLoFiEditor::Keybed::~Keybed() = default;

void CrystalLoFiEditor::Keybed::paint(juce::Graphics& g)
{
    const int w = getWidth();
    const int h = getHeight();
    if (w <= 0 || h <= 0)
        return;

    const float whiteWidth = static_cast<float>(w) / static_cast<float>(kWhiteNotes.size());
    const int blackHeight = juce::roundToInt(static_cast<float>(h) * 0.62f);

    // White keys.
    for (int i = 0; i < static_cast<int>(kWhiteNotes.size()); ++i)
    {
        const int x0 = juce::roundToInt(static_cast<float>(i) * whiteWidth);
        const int x1 = juce::roundToInt(static_cast<float>(i + 1) * whiteWidth);
        const int note = kWhiteNotes[static_cast<size_t>(i)];
        const bool pressed = note == mouseNote;

        g.setColour(pressed ? kGray : kWhite);
        g.fillRect(x0, 0, x1 - x0, h);
        g.setColour(kBlack);
        g.fillRect(x0, 0, 3, h);          // left edge (shared seam)
        g.fillRect(x0, h - 3, x1 - x0, 3); // bottom edge

        if (note == 48 || note == 60)
            drawPixelText(g, note == 48 ? "C3" : "C4", x0 + 4, h - 11, 1, kBlack);
    }
    g.setColour(kBlack);
    g.fillRect(w - 3, 0, 3, h);

    // Black keys (none after E or B).
    const float blackWidth = whiteWidth * 0.6f;
    for (int i = 0; i < static_cast<int>(kWhiteNotes.size()) - 1; ++i)
    {
        const int octavePosition = i % 7;
        if (octavePosition == 2 || octavePosition == 6)
            continue;

        const float centreX = static_cast<float>(i + 1) * whiteWidth;
        const int x0 = juce::roundToInt(centreX - blackWidth * 0.5f);
        const int keyWidth = juce::roundToInt(blackWidth);
        const int note = kWhiteNotes[static_cast<size_t>(i)] + 1;
        const bool pressed = note == mouseNote;

        g.setColour(pressed ? kBlue : kBlack);
        g.fillRect(x0, 0, keyWidth, blackHeight);
        g.setColour(kWhite);
        g.fillRect(x0, 0, keyWidth, 3);
        g.fillRect(x0, 0, 3, blackHeight);
        g.fillRect(x0 + keyWidth - 3, 0, 3, blackHeight);
        g.fillRect(x0, blackHeight - 3, keyWidth, 3);
    }

    // Outer frame.
    g.setColour(kWhite);
    g.fillRect(0, 0, w, 3);
    g.fillRect(0, h - 3, w, 3);
    g.fillRect(0, 0, 3, h);
    g.fillRect(w - 3, 0, 3, h);
}

int CrystalLoFiEditor::Keybed::noteAt(juce::Point<int> position) const noexcept
{
    const int w = getWidth();
    const int h = getHeight();
    if (w <= 0 || h <= 0 || !getLocalBounds().contains(position))
        return -1;

    const float whiteWidth = static_cast<float>(w) / static_cast<float>(kWhiteNotes.size());
    const int blackHeight = juce::roundToInt(static_cast<float>(h) * 0.62f);

    if (position.y < blackHeight)
    {
        const float blackWidth = whiteWidth * 0.6f;
        for (int i = 0; i < static_cast<int>(kWhiteNotes.size()) - 1; ++i)
        {
            const int octavePosition = i % 7;
            if (octavePosition == 2 || octavePosition == 6)
                continue;
            const float centreX = static_cast<float>(i + 1) * whiteWidth;
            const int x0 = juce::roundToInt(centreX - blackWidth * 0.5f);
            const int keyWidth = juce::roundToInt(blackWidth);
            if (position.x >= x0 && position.x < x0 + keyWidth)
                return kWhiteNotes[static_cast<size_t>(i)] + 1;
        }
    }

    const int whiteIndex = juce::jlimit(0, static_cast<int>(kWhiteNotes.size()) - 1,
                                        static_cast<int>(position.x / whiteWidth));
    return kWhiteNotes[static_cast<size_t>(whiteIndex)];
}

void CrystalLoFiEditor::Keybed::setMouseNote(int newNote)
{
    if (newNote == mouseNote)
        return;
    if (mouseNote >= 0)
        processor.pushUiNote(mouseNote, false, 0.0f);
    mouseNote = newNote;
    if (mouseNote >= 0)
        processor.pushUiNote(mouseNote, true, 0.85f);
    repaint();
}

void CrystalLoFiEditor::Keybed::mouseDown(const juce::MouseEvent& event)
{
    setMouseNote(noteAt(event.getPosition()));
}

void CrystalLoFiEditor::Keybed::mouseDrag(const juce::MouseEvent& event)
{
    setMouseNote(noteAt(event.getPosition()));
}

void CrystalLoFiEditor::Keybed::mouseUp(const juce::MouseEvent&)
{
    setMouseNote(-1);
}

//==============================================================================
CrystalLoFiEditor::CrystalLoFiEditor(CrystalLoFiProcessor& processorToUse)
    : AudioProcessorEditor(processorToUse), processor(processorToUse)
{
    setLookAndFeel(&lookAndFeel);
    setOpaque(true);

    const auto addRow = [this](const char* id, const char* rowLabel, const char* rowDescription)
    {
        auto row = std::make_unique<ParamRow>(*this, id, rowLabel, rowDescription);
        addAndMakeVisible(*row);
        rows.push_back(std::move(row));
    };

    addRow("cutoff", "CUTOFF", "LOWPASS FILTER CUTOFF");
    addRow("reso", "RESO", "FILTER RESONANCE");
    addRow("attack", "ATTACK", "ENVELOPE ATTACK TIME");
    addRow("decay", "DECAY", "ENVELOPE DECAY TIME");
    addRow("sustain", "SUSTAIN", "ENVELOPE SUSTAIN LEVEL");
    addRow("release", "RELEASE", "ENVELOPE RELEASE TIME");
    addRow("wow", "WOW", "TAPE PITCH WOBBLE");
    addRow("crush", "CRUSH", "BITCRUSH AND SAMPLE HOLD");
    addRow("noise", "NOISE", "TAPE HISS");
    addRow("volume", "VOLUME", "OUTPUT LEVEL");

    waveRow = std::make_unique<ChoiceRow>(*this, "WAVE", "OSCILLATOR WAVEFORM");
    addAndMakeVisible(*waveRow);

    keybed = std::make_unique<Keybed>(*this);
    addAndMakeVisible(*keybed);

    setSize(768, 693);
    startTimerHz(30);
}

CrystalLoFiEditor::~CrystalLoFiEditor()
{
    stopTimer();
    keybed.reset();
    waveRow.reset();
    rows.clear();
    setLookAndFeel(nullptr);
}

void CrystalLoFiEditor::selectRow(const void* source, const juce::String& rowLabel,
                                  const juce::String& rowDescription, const juce::String& valueText)
{
    if (selectedRow == source && selectedValueText == valueText)
        return;
    selectedRow = source;
    selectedLabel = rowLabel;
    selectedDescription = rowDescription;
    selectedValueText = valueText;
    repaint(messageWindow);
}

void CrystalLoFiEditor::clearSelectionIf(const void* source)
{
    if (selectedRow == source)
    {
        selectedRow = nullptr;
        repaint(messageWindow);
    }
}

void CrystalLoFiEditor::timerCallback()
{
    ++timerTick;

    for (auto& row : rows)
    {
        row->syncIfChanged();
        if (row->isHoveredOrDragging())
            row->repaint(); // keeps the glove cursor bobbing
    }
    if (waveRow != nullptr)
        waveRow->syncIfChanged();

    float leftPeak = 0.0f;
    float rightPeak = 0.0f;
    processor.takePeaks(leftPeak, rightPeak);
    displayedPeak = juce::jmax(juce::jmax(leftPeak, rightPeak), displayedPeak * 0.90f);
    if (std::abs(displayedPeak - lastDisplayedPeak) > 0.002f)
    {
        lastDisplayedPeak = displayedPeak;
        repaint(statusArea);
    }

    const int note = processor.getLastNote();
    const int voices = processor.getActiveVoices();
    if (note != lastShownNote)
    {
        lastShownNote = note;
        if (note >= 0)
            noteMessageTicks = 90; // about three seconds at 30 Hz
        repaint(statusArea);
        if (selectedRow == nullptr)
            repaint(messageWindow);
    }
    else if (noteMessageTicks > 0)
    {
        if (--noteMessageTicks == 0 && selectedRow == nullptr)
            repaint(messageWindow);
    }

    if (voices != lastShownVoices)
    {
        lastShownVoices = voices;
        repaint(statusArea);
    }
}

void CrystalLoFiEditor::paint(juce::Graphics& g)
{
    g.setColour(kBlack);
    g.fillRect(getLocalBounds());

    drawFFWindow(g, titleWindow);
    drawFFWindow(g, oscillatorWindow);
    drawFFWindow(g, envelopeWindow);
    drawFFWindow(g, tapeWindow);
    drawFFWindow(g, messageWindow);
    drawFFWindow(g, keyboardWindow);

    // Title window: wordmark, subtitle, and the four crystals.
    drawPixelText(g, "CRYSTAL LOFI", titleWindow.getX() + 36, titleWindow.getY() + 10, 4, kWhite);
    drawPixelText(g, "8-BIT TAPE SYNTH", titleWindow.getX() + 36, titleWindow.getY() + 46, 2, kGray);

    const juce::Colour crystalColours[4] = { kBlue, kGreen, kRed, kYellow };
    const int crystalWidth = 27;
    const int crystalSpacing = 42;
    const int crystalsTotalWidth = 4 * crystalWidth + 3 * (crystalSpacing - crystalWidth);
    const int crystalsX = titleWindow.getRight() - 24 - crystalsTotalWidth;
    for (int i = 0; i < 4; ++i)
        drawCrystal(g, crystalsX + i * crystalSpacing, titleWindow.getY() + 24, crystalColours[i]);

    drawWindowHeading(g, oscillatorWindow, "OSCILLATOR");
    drawWindowHeading(g, envelopeWindow, "ENVELOPE");
    drawWindowHeading(g, tapeWindow, "TAPE");
    drawWindowHeading(g, keyboardWindow, "KEYBOARD");

    // Status line inside the oscillator window: last note, voices, level.
    if (statusArea.getWidth() > 0)
    {
        const int sx = statusArea.getX();
        const int sy = statusArea.getY();

        drawPixelText(g, "NOTE", sx, sy + 3, 2, kGray);
        drawPixelText(g, formatNoteName(lastShownNote), sx + 54, sy + 3, 2, kWhite);

        const int voicesX = sx + 96;
        drawPixelText(g, "VOICE", voicesX, sy + 3, 2, kGray);
        drawPixelText(g, juce::String(juce::jmax(0, lastShownVoices)) + "/8", voicesX + 64, sy + 3, 2, kWhite);

        const int levelX = statusArea.getRight() - 12 * 9;
        drawPixelTextRight(g, "LEVEL", levelX - 12, sy + 3, 2, kGray);

        const float levelDb = juce::Decibels::gainToDecibels(displayedPeak, -60.0f);
        const int litBlocks = juce::jlimit(0, 12, juce::roundToInt((levelDb + 36.0f) / 36.0f * 12.0f));
        for (int i = 0; i < 12; ++i)
        {
            juce::Colour blockColour = kDarkGray;
            if (i < litBlocks)
                blockColour = i < 9 ? kWhite : i < 11 ? kYellow : kRed;
            g.setColour(blockColour);
            g.fillRect(levelX + i * 9, sy + 2, 6, 12);
        }
    }

    // Message window (the FF1 text window at the bottom of the screen).
    {
        const int mx = messageWindow.getX() + 24;
        const int my = messageWindow.getY();

        juce::String line;
        juce::String descriptionLine;
        if (selectedRow != nullptr)
        {
            line = "*" + selectedLabel;
            descriptionLine = selectedDescription;
            drawPixelText(g, line, mx, my + 16, 3, kWhite);
            drawPixelTextRight(g, selectedValueText, messageWindow.getRight() - 24, my + 16, 3, kYellow);
            drawPixelText(g, descriptionLine, mx, my + 44, 2, kGray);
        }
        else if (noteMessageTicks > 0 && lastShownNote >= 0)
        {
            drawPixelText(g, "*NOTE " + formatNoteName(lastShownNote), mx, my + 16, 3, kWhite);
            drawPixelText(g, "NOW SOUNDING", mx, my + 44, 2, kGray);
        }
        else
        {
            drawPixelText(g, "SELECT A COMMAND", mx, my + 16, 3, kWhite);
            drawPixelText(g, "DRAG TO CHANGE - DOUBLE-CLICK RESETS", mx, my + 44, 2, kGray);
        }
    }
}

void CrystalLoFiEditor::resized()
{
    titleWindow = { 12, 12, 744, 78 };
    oscillatorWindow = { 12, 102, 456, 222 };
    envelopeWindow = { 480, 102, 276, 222 };
    tapeWindow = { 12, 336, 744, 141 };
    messageWindow = { 12, 489, 744, 72 };
    keyboardWindow = { 12, 573, 744, 108 };

    const auto rowAt = [](int x, int y, int w) { return juce::Rectangle<int> { x, y, w, 36 }; };

    if (waveRow != nullptr)
        waveRow->setBounds(rowAt(oscillatorWindow.getX() + 24, oscillatorWindow.getY() + 48, 408));

    // rows[] order: cutoff, reso, attack, decay, sustain, release, wow, crush, noise, volume.
    const auto setRow = [this](size_t index, juce::Rectangle<int> bounds)
    {
        if (index < rows.size())
            rows[index]->setBounds(bounds);
    };

    setRow(0, rowAt(oscillatorWindow.getX() + 24, oscillatorWindow.getY() + 88, 408));  // cutoff
    setRow(1, rowAt(oscillatorWindow.getX() + 24, oscillatorWindow.getY() + 128, 408)); // reso

    const int envX = envelopeWindow.getX() + 24;
    const int envTop = envelopeWindow.getY() + 48;
    setRow(2, rowAt(envX, envTop, 228));       // attack
    setRow(3, rowAt(envX, envTop + 40, 228));  // decay
    setRow(4, rowAt(envX, envTop + 80, 228));  // sustain
    setRow(5, rowAt(envX, envTop + 120, 228)); // release

    const int tapeTop = tapeWindow.getY() + 44;
    setRow(6, rowAt(tapeWindow.getX() + 24, tapeTop, 342));       // wow
    setRow(7, rowAt(tapeWindow.getX() + 24, tapeTop + 40, 342));  // crush
    setRow(8, rowAt(tapeWindow.getX() + 378, tapeTop, 342));      // noise
    setRow(9, rowAt(tapeWindow.getX() + 378, tapeTop + 40, 342)); // volume

    statusArea = { oscillatorWindow.getX() + 24, oscillatorWindow.getY() + 176, 408, 20 };

    if (keybed != nullptr)
        keybed->setBounds({ keyboardWindow.getX() + 24, keyboardWindow.getY() + 40,
                            keyboardWindow.getWidth() - 48, 56 });
}
