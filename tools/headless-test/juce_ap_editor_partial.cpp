// Compiles the GUI-side AudioProcessorEditor implementation on its own (the full
// juce_audio_processors umbrella pulls in X11 and plugin hosting code that this
// sandbox cannot build). Component/graphics symbols it references are left
// unresolved at link time; editors are never instantiated by the tests.

#include <juce_audio_processors/juce_audio_processors.h>

#include <juce_audio_processors/processors/juce_AudioProcessorEditor.cpp>
