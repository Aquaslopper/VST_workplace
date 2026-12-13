juce_add_plugin(ElectronicaEM25
    VERSION 1.0.0
    COMPANY_NAME "Audio Plugin Project"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Aplp
    PLUGIN_CODE Em25
    FORMATS VST3
    PRODUCT_NAME "Electronica EM-25"
    VST3_CATEGORIES Instrument Synth
)

file(GLOB_RECURSE SourceFiles CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/source/*.h"
)
target_sources(ElectronicaEM25 PRIVATE ${SourceFiles})

juce_add_binary_data(ElectronicaEM25Assets SOURCES
    assets/PTSansNarrow-Regular.ttf
    assets/PTSansNarrow-Bold.ttf
)

target_compile_definitions(ElectronicaEM25
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(ElectronicaEM25 PRIVATE $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Release>>:/fp:fast>)
endif()

target_link_libraries(ElectronicaEM25
    PRIVATE
        ElectronicaEM25Assets
        PluginUI
        juce::juce_audio_processors
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
