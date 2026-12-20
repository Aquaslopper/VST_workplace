juce_add_plugin(Prophet5
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE Prp5
    FORMATS VST3
    PRODUCT_NAME "Prophet-5"
    VST3_CATEGORIES Instrument Synth
)

file(GLOB_RECURSE SourceFiles CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.h"
)

target_sources(Prophet5 PRIVATE ${SourceFiles})

target_compile_definitions(Prophet5 PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(Prophet5 PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()

target_link_libraries(Prophet5
    PRIVATE
        PluginUI
        juce::juce_audio_processors
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
