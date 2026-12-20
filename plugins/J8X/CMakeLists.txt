juce_add_binary_data(J8XAssets
    NAMESPACE J8XAssets
    HEADER_NAME J8XAssets.h
    SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/../../shared/assets/AquaSlopperLogo.png"
)

set_target_properties(J8XAssets PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

juce_add_plugin(J8X
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE Jp8J
    FORMATS VST3
    PRODUCT_NAME "J8X"
    VST3_CATEGORIES Instrument Synth
)

file(GLOB_RECURSE SourceFiles CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.h"
)
target_sources(J8X PRIVATE ${SourceFiles})

target_compile_definitions(J8X
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(J8X PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()

target_link_libraries(J8X
    PRIVATE
        J8XAssets
        PluginUI
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
