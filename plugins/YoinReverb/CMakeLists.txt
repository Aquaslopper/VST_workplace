juce_add_binary_data(YoinReverbAssets
    NAMESPACE YoinReverbAssets
    HEADER_NAME YoinReverbAssets.h
    SOURCES
        assets/yoin_bg.png
)

juce_add_plugin(YoinReverb
    COMPANY_NAME "Aquaslopper"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aqsl
    PLUGIN_CODE Yoin
    FORMATS VST3 Standalone
    PRODUCT_NAME "YoinReverb"
)

target_sources(YoinReverb
    PRIVATE
        source/PluginProcessor.cpp
        source/PluginProcessor.h
        source/YoinReverbEditor.cpp
        source/YoinReverbEditor.h
)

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
        YoinReverbAssets
        PluginUI
        juce::juce_dsp
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
