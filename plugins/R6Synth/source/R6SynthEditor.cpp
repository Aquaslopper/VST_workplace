#include "R6SynthEditor.h"
#include "R6SynthArtwork.h"
#include "R6Parameters.h"

namespace
{
constexpr int width = 1170;
constexpr int height = 659;
constexpr int rowTop = 132;
constexpr int rowHeight = 56;
const juce::Colour panelColour { 0xff132849 };
const juce::Colour borderColour { 0xff637ca5 };

void panel(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title)
{
    g.setColour(panelColour);
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(borderColour);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, 1.0f);
    auto tab = bounds.removeFromTop(18.0f).withWidth(104.0f);
    juce::Path ribbon;
    ribbon.startNewSubPath(tab.getX() + 4.0f, tab.getY() + 1.0f);
    ribbon.lineTo(tab.getRight(), tab.getY() + 1.0f);
    ribbon.lineTo(tab.getRight() - 12.0f, tab.getBottom());
    ribbon.lineTo(tab.getX() + 1.0f, tab.getBottom());
    ribbon.closeSubPath();
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xffed1b54), tab.getX(), tab.getY(),
                                           juce::Colour(0xff8e082d), tab.getX(), tab.getBottom(), false));
    g.fillPath(ribbon);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold | juce::Font::italic));
    g.drawFittedText(title, tab.reduced(6.0f, 0.0f).toNearestInt(), juce::Justification::centredLeft, 1);
}
}

R6SynthEditor::R6SynthEditor(R6SynthProcessor& p)
    : AudioProcessorEditor(p), processor(p),
      header(juce::ImageCache::getFromMemory(R6SynthArtwork::R6_png, R6SynthArtwork::R6_pngSize))
{
    setLookAndFeel(&lookAndFeel);
    for (auto* button : { &browseButton, &previousButton, &nextButton, &favoriteButton, &saveButton, &saveAsButton,
                          &initButton, &undoButton, &redoButton, &compareButton, &slotA, &slotB })
        addAndMakeVisible(*button);
    presetName.setColour(juce::Label::textColourId, juce::Colours::white);
    presetName.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(presetName);
    juce::PropertiesFile::Options favoriteOptions;
    favoriteOptions.applicationName = "R6-Synth";
    favoriteOptions.filenameSuffix = "favorites";
    favoriteOptions.folderName = "R6-Synth";
    favoriteOptions.osxLibrarySubFolder = "Application Support";
    favorites = std::make_unique<juce::PropertiesFile>(favoriteOptions);
    browseButton.onClick = [this] { showPresetBrowser(); };
    previousButton.onClick = [this] { stepPreset(-1); };
    nextButton.onClick = [this] { stepPreset(1); };
    favoriteButton.setClickingTogglesState(true);
    favoriteButton.onClick = [this]
    {
        const auto marked = favoriteButton.getToggleState();
        processor.parameters.state.setProperty("favorite", marked, nullptr);
        if (currentPresetFile != juce::File()) favorites->setValue(currentPresetFile.getFullPathName(), marked);
    };
    saveButton.onClick = [this] { savePreset(false); };
    saveAsButton.onClick = [this] { savePreset(true); };
    initButton.onClick = [this] { initialisePreset(); };
    undoButton.onClick = [this] { processor.parameters.copyState(); processor.undoManager.undo(); updatePresetDisplay(); };
    redoButton.onClick = [this] { processor.parameters.copyState(); processor.undoManager.redo(); updatePresetDisplay(); };
    compareButton.onClick = [this] { switchSlot(1 - processor.getComparisonSlot()); };
    slotA.onClick = [this] { switchSlot(0); };
    slotB.onClick = [this] { switchSlot(1); };
    processor.initialiseComparison();
    updatePresetDisplay();
    static constexpr const char* ids[] = { "octave", "semitone", "fine", "level", "pan", "cutoff", "resonance", "drive", "keytrack" };
    static constexpr const char* names[] = { "Octave", "Semitone", "Fine", "Level", "Pan", "Cutoff", "Resonance", "Drive", "Key Trk" };
    for (int i = 0; i < r6::oscillatorCount; ++i)
        for (int n = 0; n < 9; ++n)
            addControl(oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n)],
                       "osc" + juce::String(i + 1) + "_" + ids[n], names[n]);
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        auto& box = waveforms[static_cast<size_t>(i)];
        box.addItemList(juce::StringArray { "Sine", "Saw", "Pulse", "Square", "Triangle", "Noise" }, 1);
        addAndMakeVisible(box);
        const auto prefix = "osc" + juce::String(i + 1) + "_";
        waveformAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor.parameters, prefix + "waveform", box);
        auto& mode = filterModes[static_cast<size_t>(i)];
        mode.addItemList(juce::StringArray { "12 dB/oct", "24 dB/oct" }, 1);
        addAndMakeVisible(mode);
        filterModeAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "filtermode", mode);
        addControl(mixerControls[static_cast<size_t>(i)], prefix + "mixer", "Level");
        auto& mute = muteButtons[static_cast<size_t>(i)];
        auto& solo = soloButtons[static_cast<size_t>(i)];
        mute.setButtonText("M"); solo.setButtonText("S");
        mute.setClickingTogglesState(true); solo.setClickingTogglesState(true);
        addAndMakeVisible(mute); addAndMakeVisible(solo);
        muteAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "mute", mute);
        soloAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "solo", solo);
    }
    modulationTabs.setTabBarDepth(24);
    modulationTabs.addTab("ENVELOPES", panelColour, &envelopePage, false);
    modulationTabs.addTab("LFOs", panelColour, &lfoPage, false);
    modulationTabs.addTab("MACROS", panelColour, &macroPage, false);
    modulationTabs.addTab("MOD MATRIX", panelColour, &matrixPage, false);
    addAndMakeVisible(modulationTabs);
    static constexpr const char* envIds[] = { "attack", "hold", "decay", "sustain", "release" };
    static constexpr const char* envNames[] = { "Attack", "Hold", "Decay", "Sustain", "Release" };
    envelopePage.addAndMakeVisible(envelopeGraph);
    for (int e = 0; e < 4; ++e)
    {
        auto& tab = envelopeTabs[static_cast<size_t>(e)];
        tab.setButtonText("Env " + juce::String(e + 1));
        tab.setClickingTogglesState(true);
        tab.setRadioGroupId(9301);
        tab.onClick = [this, e] { selectedEnvelope = e; updateEnvelopeSelection(); };
        envelopePage.addAndMakeVisible(tab);
        const auto prefix = e == 0 ? juce::String() : "env" + juce::String(e + 1) + "_";
        for (int i = 0; i < 5; ++i)
            addControl(envelopeControls[static_cast<size_t>(e)][static_cast<size_t>(i)], prefix + envIds[i], envNames[i], &envelopePage);
        auto& mode = envelopeModes[static_cast<size_t>(e)];
        mode.addItemList(juce::StringArray { "ADSR", "AD", "AHDSR" }, 1);
        envelopePage.addAndMakeVisible(mode);
        envelopeModeAttachments[static_cast<size_t>(e)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor.parameters, e == 0 ? "envmode" : prefix + "mode", mode);
    }
    envelopeTabs[0].setToggleState(true, juce::dontSendNotification);
    updateEnvelopeSelection();
    for (int l = 0; l < r6::lfoCount; ++l)
    {
        const auto prefix = "lfo" + juce::String(l + 1) + "_";
        addControl(lfoControls[static_cast<size_t>(l)][0], prefix + "rate", "Rate", &lfoPage);
        addControl(lfoControls[static_cast<size_t>(l)][1], prefix + "delay", "Delay", &lfoPage);
        auto& shape = lfoShapes[static_cast<size_t>(l)];
        shape.addItemList(juce::StringArray { "Sine", "Triangle", "Saw", "Square" }, 1);
        lfoPage.addAndMakeVisible(shape);
        lfoShapeAttachments[static_cast<size_t>(l)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "shape", shape);
        auto& sync = lfoSyncs[static_cast<size_t>(l)];
        sync.setButtonText("Sync"); sync.setClickingTogglesState(true);
        lfoPage.addAndMakeVisible(sync);
        lfoSyncAttachments[static_cast<size_t>(l)] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor.parameters, prefix + "sync", sync);
    }
    for (int i = 0; i < r6::macroCount; ++i)
        addControl(macroControls[static_cast<size_t>(i)], "macro" + juce::String(i + 1), "Macro " + juce::String(i + 1), &macroPage);
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto prefix = "mod" + juce::String(i + 1) + "_";
        auto& source = routeSources[static_cast<size_t>(i)];
        auto& destination = routeDestinations[static_cast<size_t>(i)];
        source.addItemList(r6::modulationSources(), 1);
        destination.addItemList(r6::modulationDestinations(), 1);
        matrixPage.addAndMakeVisible(source); matrixPage.addAndMakeVisible(destination);
        routeSourceAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "source", source);
        routeDestinationAttachments[static_cast<size_t>(i)] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, prefix + "destination", destination);
        auto& amount = routeAmounts[static_cast<size_t>(i)];
        addControl(amount, prefix + "amount", "", &matrixPage);
        amount.slider.setSliderStyle(juce::Slider::LinearHorizontal);
        amount.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 45, 20);
        auto& remove = routeRemove[static_cast<size_t>(i)];
        remove.setButtonText("x");
        remove.onClick = [this, i] { removeRoute(i); };
        matrixPage.addAndMakeVisible(remove);
    }
    addRoute.onClick = [this]
    {
        const auto count = static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load());
        setParameter("modrows", static_cast<float>(juce::jmin(r6::routeCount, count + 1)));
        refreshRoutes();
    };
    matrixPage.addAndMakeVisible(addRoute);
    refreshRoutes();
    addControl(master, "master", "Master");
    addControl(transposeControl, "transpose", "Transpose");
    addControl(bendControl, "bendrange", "Bend");
    addControl(glideControl, "glide", "Glide");
    addControl(unisonControl, "unison", "Unison");
    addControl(detuneControl, "detune", "Detune");
    addControl(spreadControl, "spread", "Spread");
    voiceMode.addItemList(juce::StringArray { "Poly", "Mono", "Unison" }, 1);
    glideMode.addItemList(juce::StringArray { "Portamento", "Always" }, 1);
    addAndMakeVisible(voiceMode); addAndMakeVisible(glideMode);
    voiceModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "voicemode", voiceMode);
    glideModeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "glidemode", glideMode);
    polyphonyLabel.setText("Polyphony", juce::dontSendNotification);
    polyphonyLabel.setColour(juce::Label::textColourId, juce::Colours::white);
    polyphonyLabel.setJustificationType(juce::Justification::centredLeft);
    polyphonyLabel.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(polyphonyLabel);
    for (int voices = 1; voices <= 16; ++voices) polyphony.addItem(juce::String(voices), voices);
    addAndMakeVisible(polyphony);
    polyphonyAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor.parameters, "polyphony", polyphony);
    setSize(width, height);
    startTimerHz(30);
}

R6SynthEditor::~R6SynthEditor() { setLookAndFeel(nullptr); }

void R6SynthEditor::addControl(Control& control, const juce::String& id, const juce::String& label, juce::Component* parent)
{
    control.label.setText(label, juce::dontSendNotification);
    control.label.setColour(juce::Label::textColourId, juce::Colours::white);
    control.label.setJustificationType(juce::Justification::centred);
    control.label.setFont(juce::FontOptions(10.0f));
    auto& owner = parent != nullptr ? *parent : static_cast<juce::Component&>(*this);
    owner.addAndMakeVisible(control.label);
    control.slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    control.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 58, 13);
    owner.addAndMakeVisible(control.slider);
    control.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor.parameters, id, control.slider);
}

void R6SynthEditor::placeControl(Control& control, juce::Rectangle<int> area)
{
    control.label.setBounds(area.removeFromTop(12));
    control.slider.setBounds(area);
}

void R6SynthEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff080f25));
    if (header.isValid())
        g.drawImage(header, 0, 0, width, 91, 0, 0, header.getWidth(), juce::jmin(91, header.getHeight()));
    g.setColour(juce::Colour(0xffa8b9d2));
    g.setFont(juce::FontOptions(12.0f));
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const auto y = static_cast<float>(rowTop + i * rowHeight);
        panel(g, { 8.0f, y, 490.0f, 51.0f }, "OSC " + juce::String(i + 1));
        panel(g, { 505.0f, y, 435.0f, 51.0f }, "FILTER " + juce::String(i + 1));
        g.setColour(juce::Colour(0xffc9d6e9));
        g.setFont(juce::FontOptions(10.0f));
    }
    panel(g, { 952.0f, static_cast<float>(rowTop), 210.0f, 331.0f }, "MIXER");
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        g.setColour(juce::Colours::white);
        g.drawText("OSC " + juce::String(i + 1), 962, rowTop + 30 + i * 47, 65, 25, juce::Justification::centredLeft);
    }
    panel(g, { 8.0f, 482.0f, 800.0f, 165.0f }, "MODULATION");
    panel(g, { 814.0f, 482.0f, 348.0f, 165.0f }, "GLOBAL");
    // Meter reads an atomic peak on the message thread; it never touches DSP.
    const auto db = juce::Decibels::gainToDecibels(displayedPeak, -60.0f);
    const auto lit = juce::jlimit(0, 12, juce::roundToInt((db + 60.0f) * 12.0f / 60.0f));
    for (int i = 0; i < 12; ++i)
    {
        g.setColour(i < lit ? (i >= 11 ? juce::Colours::red : (i >= 9 ? juce::Colours::yellow : juce::Colours::limegreen))
                            : juce::Colour(0xff273143));
        g.fillRect(1130, 621 - i * 7, 15, 5);
    }
}

void R6SynthEditor::resized()
{
    browseButton.setBounds(8, 98, 80, 25);
    previousButton.setBounds(92, 98, 25, 25);
    nextButton.setBounds(120, 98, 25, 25);
    presetName.setBounds(150, 98, 155, 25);
    favoriteButton.setBounds(308, 98, 28, 25);
    saveButton.setBounds(340, 98, 50, 25);
    saveAsButton.setBounds(394, 98, 70, 25);
    initButton.setBounds(800, 98, 50, 25);
    undoButton.setBounds(854, 98, 58, 25);
    redoButton.setBounds(916, 98, 58, 25);
    compareButton.setBounds(978, 98, 50, 25);
    slotA.setBounds(1032, 98, 28, 25);
    slotB.setBounds(1064, 98, 28, 25);
    for (int i = 0; i < r6::oscillatorCount; ++i)
    {
        const int y = rowTop + i * rowHeight;
        waveforms[static_cast<size_t>(i)].setBounds(14, y + 25, 82, 22);
        for (int n = 0; n < 5; ++n)
            placeControl(oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n)],
                         { 103 + n * 76, y + 1, 64, 49 });
        filterModes[static_cast<size_t>(i)].setBounds(511, y + 25, 87, 22);
        for (int n = 0; n < 4; ++n)
            placeControl(oscillatorControls[static_cast<size_t>(i)][static_cast<size_t>(n + 5)],
                         { 606 + n * 82, y + 1, 68, 49 });
        const int mixY = rowTop + 21 + i * 47;
        placeControl(mixerControls[static_cast<size_t>(i)], { 1022, mixY, 52, 43 });
        soloButtons[static_cast<size_t>(i)].setBounds(1081, mixY + 12, 30, 24);
        muteButtons[static_cast<size_t>(i)].setBounds(1120, mixY + 12, 30, 24);
    }
    polyphonyLabel.setBounds(822, 505, 70, 22);
    polyphony.setBounds(887, 505, 48, 22);
    voiceMode.setBounds(940, 505, 75, 22);
    glideMode.setBounds(1020, 505, 95, 22);
    placeControl(transposeControl, { 820, 545, 42, 80 });
    placeControl(bendControl, { 862, 545, 42, 80 });
    placeControl(glideControl, { 904, 545, 42, 80 });
    placeControl(unisonControl, { 946, 545, 42, 80 });
    placeControl(detuneControl, { 988, 545, 42, 80 });
    placeControl(spreadControl, { 1030, 545, 42, 80 });
    placeControl(master, { 1072, 545, 42, 80 });
    modulationTabs.setBounds(12, 486, 792, 156);
    envelopeGraph.setBounds(10, 36, 175, 74);
    for (int e = 0; e < 4; ++e)
    {
        envelopeTabs[static_cast<size_t>(e)].setBounds(8 + e * 55, 5, 52, 23);
        envelopeModes[static_cast<size_t>(e)].setBounds(195, 50, 85, 24);
        for (int i = 0; i < 5; ++i)
            placeControl(envelopeControls[static_cast<size_t>(e)][static_cast<size_t>(i)], { 305 + i * 92, 10, 78, 100 });
    }
    for (int l = 0; l < r6::lfoCount; ++l)
    {
        const int x = 20 + l * 360;
        placeControl(lfoControls[static_cast<size_t>(l)][0], { x, 10, 72, 100 });
        placeControl(lfoControls[static_cast<size_t>(l)][1], { x + 80, 10, 72, 100 });
        lfoShapes[static_cast<size_t>(l)].setBounds(x + 165, 36, 110, 25);
        lfoSyncs[static_cast<size_t>(l)].setBounds(x + 280, 36, 60, 25);
    }
    for (int i = 0; i < r6::macroCount; ++i)
        placeControl(macroControls[static_cast<size_t>(i)], { 90 + i * 150, 10, 90, 100 });
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const int x = 5 + (i / 4) * 385, y = 3 + (i % 4) * 27;
        routeSources[static_cast<size_t>(i)].setBounds(x, y, 100, 24);
        routeAmounts[static_cast<size_t>(i)].label.setBounds(0, 0, 0, 0);
        routeAmounts[static_cast<size_t>(i)].slider.setBounds(x + 102, y, 105, 24);
        routeDestinations[static_cast<size_t>(i)].setBounds(x + 209, y, 140, 24);
        routeRemove[static_cast<size_t>(i)].setBounds(x + 351, y, 25, 24);
    }
    addRoute.setBounds(735, 111, 45, 22);
}

void R6SynthEditor::timerCallback()
{
    displayedPeak = juce::jmax(processor.takePeak(), displayedPeak * 0.88f);
    const auto count = static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load());
    if (count != lastRouteCount) refreshRoutes();
    envelopeGraph.repaint();
    updatePresetDisplay();
    repaint(1128, 535, 20, 90);
}

void R6SynthEditor::updateEnvelopeSelection()
{
    for (int e = 0; e < 4; ++e)
    {
        for (auto& control : envelopeControls[static_cast<size_t>(e)])
        {
            control.label.setVisible(e == selectedEnvelope);
            control.slider.setVisible(e == selectedEnvelope);
        }
        envelopeModes[static_cast<size_t>(e)].setVisible(e == selectedEnvelope);
    }
    envelopeGraph.repaint();
}
void R6SynthEditor::setParameter(const juce::String& id, float value)
{
    if (auto* parameter = processor.parameters.getParameter(id))
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        parameter->endChangeGesture();
    }
}
void R6SynthEditor::refreshRoutes()
{
    lastRouteCount = juce::jlimit(1, r6::routeCount, static_cast<int>(processor.parameters.getRawParameterValue("modrows")->load()));
    for (int i = 0; i < r6::routeCount; ++i)
    {
        const auto visible = i < lastRouteCount;
        routeSources[static_cast<size_t>(i)].setVisible(visible);
        routeDestinations[static_cast<size_t>(i)].setVisible(visible);
        routeAmounts[static_cast<size_t>(i)].slider.setVisible(visible);
        routeAmounts[static_cast<size_t>(i)].label.setVisible(false);
        routeRemove[static_cast<size_t>(i)].setVisible(visible);
    }
    addRoute.setEnabled(lastRouteCount < r6::routeCount);
}
void R6SynthEditor::removeRoute(int index)
{
    if (index < 0 || index >= lastRouteCount) return;
    static constexpr const char* fields[] { "source", "destination", "amount" };
    for (int i = index; i < lastRouteCount; ++i)
        for (const auto* field : fields)
        {
            const auto dst = "mod" + juce::String(i + 1) + "_" + field;
            const auto src = "mod" + juce::String(i + 2) + "_" + field;
            const auto value = i + 1 < lastRouteCount ? processor.parameters.getRawParameterValue(src)->load() : 0.0f;
            setParameter(dst, value);
        }
    if (lastRouteCount > 1) setParameter("modrows", static_cast<float>(lastRouteCount - 1));
    refreshRoutes();
}

void R6SynthEditor::updatePresetDisplay()
{
    const auto name = processor.parameters.state.getProperty("presetName", "Init").toString();
    if (presetName.getText() != name) presetName.setText(name, juce::dontSendNotification);
    favoriteButton.setToggleState(static_cast<bool>(processor.parameters.state.getProperty("favorite", false)), juce::dontSendNotification);
    slotA.setToggleState(processor.getComparisonSlot() == 0, juce::dontSendNotification);
    slotB.setToggleState(processor.getComparisonSlot() == 1, juce::dontSendNotification);
    undoButton.setEnabled(processor.undoManager.canUndo());
    redoButton.setEnabled(processor.undoManager.canRedo());
}
void R6SynthEditor::showPresetBrowser()
{
    juce::PopupMenu menu;
    menu.addItem(1, "Browse files...");
    juce::PopupMenu favoriteMenu;
    juce::Array<juce::File> files;
    const auto& properties = favorites->getAllProperties();
    const auto keys = properties.getAllKeys();
    for (const auto& key : keys)
    {
        if (!favorites->getBoolValue(key)) continue;
        const juce::File file(key);
        if (!file.existsAsFile()) continue;
        files.add(file);
        favoriteMenu.addItem(100 + files.size() - 1, file.getFileNameWithoutExtension());
    }
    if (!files.isEmpty()) menu.addSubMenu("Favorites", favoriteMenu);
    juce::Component::SafePointer<R6SynthEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&browseButton), [safe, files](int result)
    {
        if (safe == nullptr) return;
        if (result == 1) safe->browsePreset();
        else if (result >= 100 && result - 100 < files.size()) safe->loadPreset(files[result - 100]);
    });
}
void R6SynthEditor::browsePreset()
{
    auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("R6-Synth/Presets");
    directory.createDirectory();
    presetChooser = std::make_unique<juce::FileChooser>("Load R6 preset", directory, "*.r6preset");
    juce::Component::SafePointer<R6SynthEditor> safe(this);
    presetChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            const auto file = chooser.getResult();
            safe->presetChooser.reset();
            if (file != juce::File()) safe->loadPreset(file);
        });
}
void R6SynthEditor::loadPreset(const juce::File& file)
{
    if (!file.existsAsFile() || file.getSize() <= 0 || file.getSize() > 4 * 1024 * 1024) return;
    juce::MemoryBlock data;
    if (!file.loadFileAsData(data) || !processor.restoreState(data.getData(), static_cast<int>(data.getSize()))) return;
    currentPresetFile = file;
    processor.parameters.state.setProperty("presetName", file.getFileNameWithoutExtension(), nullptr);
    processor.parameters.state.setProperty("favorite", favorites->getBoolValue(file.getFullPathName(),
                                           static_cast<bool>(processor.parameters.state.getProperty("favorite", false))), nullptr);
    updatePresetDisplay();
}
void R6SynthEditor::savePreset(bool saveAs)
{
    if (!saveAs && currentPresetFile != juce::File())
    {
        juce::MemoryBlock data;
        processor.getStateInformation(data);
        if (!currentPresetFile.replaceWithData(data.getData(), data.getSize()))
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "R6-Synth", "Could not save the preset.");
        return;
    }
    auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("R6-Synth/Presets");
    directory.createDirectory();
    presetChooser = std::make_unique<juce::FileChooser>("Save R6 preset", directory.getChildFile("New Preset.r6preset"), "*.r6preset");
    juce::Component::SafePointer<R6SynthEditor> safe(this);
    presetChooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            auto file = chooser.getResult();
            safe->presetChooser.reset();
            if (file == juce::File()) return;
            if (!file.hasFileExtension("r6preset")) file = juce::File(file.getFullPathName() + ".r6preset");
            const auto oldName = safe->processor.parameters.state.getProperty("presetName", "Init");
            safe->processor.parameters.state.setProperty("presetName", file.getFileNameWithoutExtension(), nullptr);
            juce::MemoryBlock data;
            safe->processor.getStateInformation(data);
            if (file.replaceWithData(data.getData(), data.getSize()))
            {
                safe->currentPresetFile = file;
                safe->favorites->setValue(file.getFullPathName(), safe->favoriteButton.getToggleState());
            }
            else
            {
                safe->processor.parameters.state.setProperty("presetName", oldName, nullptr);
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "R6-Synth", "Could not save the preset.");
            }
            safe->updatePresetDisplay();
        });
}
void R6SynthEditor::stepPreset(int direction)
{
    auto directory = currentPresetFile == juce::File()
        ? juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("R6-Synth/Presets")
        : currentPresetFile.getParentDirectory();
    auto files = directory.findChildFiles(juce::File::findFiles, false, "*.r6preset");
    files.sort();
    if (files.isEmpty()) return;
    const int current = files.indexOf(currentPresetFile);
    const int next = current < 0 ? (direction > 0 ? 0 : files.size() - 1)
                                 : (current + direction + files.size()) % files.size();
    loadPreset(files[next]);
}
void R6SynthEditor::initialisePreset()
{
    processor.undoManager.beginNewTransaction("Init");
    for (auto* parameter : processor.getParameters())
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->getDefaultValue());
        parameter->endChangeGesture();
    }
    processor.parameters.state.setProperty("presetName", "Init", nullptr);
    processor.parameters.state.setProperty("favorite", false, nullptr);
    currentPresetFile = juce::File();
    updatePresetDisplay();
}
void R6SynthEditor::switchSlot(int next)
{
    if (processor.switchComparison(next))
    {
        currentPresetFile = juce::File();
        updatePresetDisplay();
    }
}


void R6SynthEditor::EnvelopeGraph::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(2.0f);
    g.setColour(juce::Colour(0xff09152c));
    g.fillRoundedRectangle(area, 3.0f);
    const auto& controls = owner.envelopeControls[static_cast<size_t>(owner.selectedEnvelope)];
    const auto attack = controls[0].slider.getValue() * 0.001;
    const auto hold = controls[1].slider.getValue() * 0.001;
    const auto decay = controls[2].slider.getValue() * 0.001;
    const auto sustain = controls[3].slider.getValue() * 0.01;
    const auto release = controls[4].slider.getValue() * 0.001;
    const auto mode = owner.envelopeModes[static_cast<size_t>(owner.selectedEnvelope)].getSelectedItemIndex();
    const auto holdTime = mode == 2 ? hold : 0.0;
    const auto sustainTime = mode == 1 ? 0.0 : 0.5;
    const auto total = juce::jmax(0.001, attack + holdTime + decay + sustainTime + release);
    const auto x = [&](double time) { return area.getX() + 3.0f + static_cast<float>(time / total) * (area.getWidth() - 6.0f); };
    const auto bottom = area.getBottom() - 3.0f, top = area.getY() + 3.0f;
    const auto sustainY = bottom - static_cast<float>(mode == 1 ? 0.0 : sustain) * (bottom - top);
    juce::Path line;
    line.startNewSubPath(x(0), bottom);
    line.lineTo(x(attack), top);
    line.lineTo(x(attack + holdTime), top);
    line.lineTo(x(attack + holdTime + decay), sustainY);
    line.lineTo(x(attack + holdTime + decay + sustainTime), sustainY);
    line.lineTo(x(total), bottom);
    g.setColour(juce::Colours::yellow);
    g.strokePath(line, juce::PathStrokeType(1.5f));
}
