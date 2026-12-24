// Definitions for the headless EchoEchoEditor stub. Never called by the
// tests (createEditor() is not exercised); the AudioProcessorEditor base
// constructor/destructor symbols are left for the link-time GUI stubs.

#include "EchoEchoEditor.h"
#include "PluginProcessor.h"

EchoEchoEditor::EchoEchoEditor (PluginProcessor& processor)
    : juce::AudioProcessorEditor (processor)
{
}

EchoEchoEditor::~EchoEchoEditor() = default;
