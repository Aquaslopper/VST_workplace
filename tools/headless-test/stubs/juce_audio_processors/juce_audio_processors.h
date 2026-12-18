#pragma once

// Headless shim for <juce_audio_processors/juce_audio_processors.h>.
// The full JUCE module needs juce_gui_extra / X11 / freetype to compile in this
// sandbox; this shim pulls in the identical headless processor classes plus the
// AudioProcessorEditor declaration, which is all the plugin source requires.
// The include order mirrors the real juce_audio_processors_headless.h umbrella.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>

#include <juce_audio_processors_headless/format/juce_PluginFormatDefs.h>
#include <juce_audio_processors_headless/processors/juce_AudioProcessorListener.h>
#include <juce_audio_processors_headless/utilities/juce_AAXClientExtensions.h>
#include <juce_audio_processors_headless/utilities/juce_VST2ClientExtensions.h>
#include <juce_audio_processors_headless/utilities/juce_VST3Interface.h>
#include <juce_audio_processors_headless/utilities/juce_VST3ClientExtensions.h>
#include <juce_audio_processors_headless/format_types/juce_ARACommon.h>
#include <juce_audio_processors_headless/utilities/juce_AudioPluginExtensions.h>
#include <juce_audio_processors_headless/processors/juce_AudioProcessorParameter.h>
#include <juce_audio_processors_headless/processors/juce_HostedAudioProcessorParameter.h>
#include <juce_audio_processors_headless/processors/juce_AudioProcessorParameterGroup.h>
#include <juce_audio_processors_headless/processors/juce_AudioProcessor.h>
#include <juce_audio_processors_headless/utilities/juce_AudioProcessorParameterWithID.h>
#include <juce_audio_processors_headless/utilities/juce_RangedAudioParameter.h>
#include <juce_audio_processors_headless/utilities/juce_AudioParameterFloat.h>
#include <juce_audio_processors_headless/utilities/juce_AudioParameterInt.h>
#include <juce_audio_processors_headless/utilities/juce_AudioParameterBool.h>
#include <juce_audio_processors_headless/utilities/juce_AudioParameterChoice.h>

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_processors/processors/juce_AudioProcessorEditorHostContext.h>
#include <juce_audio_processors/processors/juce_AudioProcessorEditor.h>
#include <juce_audio_processors/utilities/juce_ParameterAttachments.h>
#include <juce_audio_processors/utilities/juce_AudioProcessorValueTreeState.h>
