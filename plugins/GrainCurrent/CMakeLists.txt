juce_add_plugin(GrainCurrent
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE Grcu
    FORMATS VST3 Standalone
    PRODUCT_NAME "Grain Current"
    VST3_CATEGORIES Instrument Synth
)
target_sources(GrainCurrent PRIVATE source/PluginProcessor.cpp GrainCurrentEditor/GrainCurrentEditor.cpp)
target_compile_definitions(GrainCurrent PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(GrainCurrent PRIVATE PluginUI juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
if(MSVC)
    target_compile_options(GrainCurrent PRIVATE $<$<CONFIG:Release>:/fp:fast>)
endif()
