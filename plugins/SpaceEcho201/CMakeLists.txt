juce_add_plugin(SpaceEcho201
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE SpE2
    FORMATS VST3
    PRODUCT_NAME "Space Echo 201"
    VST3_CATEGORIES Fx Delay Reverb
)

file(GLOB_RECURSE SourceFiles CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.h"
)

target_sources(SpaceEcho201 PRIVATE ${SourceFiles})

target_compile_definitions(SpaceEcho201
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(SpaceEcho201 PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()

target_link_libraries(SpaceEcho201
    PRIVATE
        PluginUI
        juce::juce_audio_processors
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
