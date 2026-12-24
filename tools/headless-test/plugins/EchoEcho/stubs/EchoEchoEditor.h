#pragma once

// Headless test stub for plugins/EchoEcho/source/EchoEchoEditor.h.
//
// The real editor needs the GUI stack (juce_graphics / juce_gui_extra and
// CMake-generated binary assets), which this sandbox cannot build. The
// processor source only requires the class to exist so that
// PluginProcessor::createEditor() can return one. Editors are never
// instantiated by the tests, so this stub is only ever linked, never run.

#include <juce_audio_processors/juce_audio_processors.h>

class PluginProcessor;

class EchoEchoEditor final : public juce::AudioProcessorEditor
{
public:
    explicit EchoEchoEditor (PluginProcessor&);
    ~EchoEchoEditor() override;
};
