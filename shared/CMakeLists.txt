juce_add_binary_data(PluginUIAssets
    NAMESPACE PluginUIAssets
    HEADER_NAME PluginUIAssets.h
    SOURCES
        assets/SatoshiRegular.ttf
        assets/SatoshiMedium.ttf
        assets/SatoshiBold.ttf
        assets/AquaSlopperLogo.png
)

add_library(PluginUI STATIC
    source/HardwareLookAndFeel.cpp
    source/HardwareLookAndFeel.h
    source/PianoLookAndFeel.cpp
    source/PianoLookAndFeel.h
    source/BasePluginEditor.cpp
    source/BasePluginEditor.h
)

set_target_properties(PluginUI PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_include_directories(PluginUI
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/source"
)

target_compile_definitions(PluginUI
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_DISPLAY_SPLASH_SCREEN=0
)

if(MSVC)
    target_compile_options(PluginUI PRIVATE $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Release>>:/fp:fast>)
endif()

target_link_libraries(PluginUI
    PRIVATE
        PluginUIAssets
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
    PUBLIC
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_gui_basics
)
