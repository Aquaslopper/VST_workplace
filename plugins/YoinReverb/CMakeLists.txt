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
    VST3_CATEGORIES Fx
)

# Supplied Hanafuda artwork, embedded byte-identical (assets/). Generated
# header YoinReverbAssets.h declares YoinReverbAssets::background_png /
# cards_png (+ *Size) for YoinReverbEditor.cpp.
juce_add_binary_data(YoinReverbAssets
    NAMESPACE YoinReverbAssets
    HEADER_NAME YoinReverbAssets.h
    SOURCES
        assets/background.png
        assets/cards.png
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
    target_compile_options(YoinReverb PRIVATE $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Release>>:/fp:fast>)
endif()

target_link_libraries(YoinReverb
    PRIVATE
        PluginUI
        YoinReverbAssets
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
