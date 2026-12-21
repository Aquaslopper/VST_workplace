juce_add_binary_data(R6SynthArtwork
    NAMESPACE R6SynthArtwork
    HEADER_NAME R6SynthArtwork.h
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/../../design/R6.png"
            "${CMAKE_CURRENT_LIST_DIR}/../../design/background.png"
)

juce_add_plugin(R6Synth
    VERSION 0.1.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE RgSx
    FORMATS VST3
    PRODUCT_NAME "R6-Synth"
    VST3_CATEGORIES Instrument Synth
)

target_sources(R6Synth PRIVATE
    source/PluginProcessor.cpp source/PluginProcessor.h
    source/R6SynthEditor.cpp source/R6SynthEditor.h
    source/R6SynthEngine.h source/BandlimitedWaveforms.h source/R6Parameters.h source/R6Presets.h
)
target_compile_definitions(R6Synth PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)
if(MSVC)
    target_compile_options(R6Synth PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()
target_link_libraries(R6Synth PRIVATE PluginUI R6SynthArtwork juce::juce_audio_processors
    juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags
           juce::juce_recommended_warning_flags)
