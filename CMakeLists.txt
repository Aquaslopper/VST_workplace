cmake_minimum_required(VERSION 3.22)
project(VST_workplace LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.18-security
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

file(GLOB PLUGIN_DIRS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/plugins" "${CMAKE_CURRENT_SOURCE_DIR}/plugins/*")
foreach(PLUGIN_DIR ${PLUGIN_DIRS})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/plugins/${PLUGIN_DIR}"
       AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/plugins/${PLUGIN_DIR}/CMakeLists.txt")
        add_subdirectory("plugins/${PLUGIN_DIR}")
    endif()
endforeach()
