juce_add_binary_data(YoinAssets
    NAMESPACE YoinAssets
    HEADER_NAME YoinAssets.h
    SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/background.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card01.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card02.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card03.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card04.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card05.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card06.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card07.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card08.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card09.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card10.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card11.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/cards/card12.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/fdn16.png"
)

set_target_properties(YoinAssets PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

juce_add_plugin(YoinReverb
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE Yoin
    FORMATS VST3
    PRODUCT_NAME "YoinReverb"
    VST3_CATEGORIES Fx Reverb
)

file(GLOB_RECURSE SourceFiles CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.h"
)
target_sources(YoinReverb PRIVATE ${SourceFiles})

target_compile_definitions(YoinReverb
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(YoinReverb PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()

target_link_libraries(YoinReverb
    PRIVATE
        YoinAssets
        PluginUI
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
