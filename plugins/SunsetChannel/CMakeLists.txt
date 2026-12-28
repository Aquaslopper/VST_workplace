juce_add_binary_data(SunsetChannelAssets
    NAMESPACE SunsetChannelAssets
    HEADER_NAME SunsetChannelAssets.h
    SOURCES
        assets/tv_sprite.png
        assets/screen_0.png
        assets/screen_1.png
        assets/screen_2.png
        assets/screen_3.png
        assets/screen_4.png
        assets/screen_5.png
        assets/knob_face_128.png
)

juce_add_plugin(SunsetChannel
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE StC4
    FORMATS VST3
    PRODUCT_NAME "Sunset Channel 84"
    VST3_CATEGORIES Instrument Synth
)

target_sources(SunsetChannel PRIVATE
    source/PluginProcessor.cpp source/PluginProcessor.h
    source/SunsetChannelEditor.cpp source/SunsetChannelEditor.h
    source/SunsetEngine.h
)

target_compile_definitions(SunsetChannel PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(SunsetChannel PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()

target_link_libraries(SunsetChannel
    PRIVATE
        PluginUI
        SunsetChannelAssets
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
