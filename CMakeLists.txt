cmake_minimum_required(VERSION 3.22)

if(WIN32)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE INTERNAL "")
endif()

if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT Embedded CACHE STRING "" FORCE)
endif()

project(VST_workplace LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.18-security
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

include(tools/output_limiter_guard.cmake)

add_subdirectory(shared)

file(GLOB PLUGIN_DIRS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/plugins" "${CMAKE_CURRENT_SOURCE_DIR}/plugins/*")
foreach(PLUGIN_DIR ${PLUGIN_DIRS})
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/plugins/${PLUGIN_DIR}"
       AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/plugins/${PLUGIN_DIR}/CMakeLists.txt")
        add_subdirectory("plugins/${PLUGIN_DIR}")
        get_property(PLUGIN_TARGETS DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/plugins/${PLUGIN_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(PLUGIN_TARGET IN LISTS PLUGIN_TARGETS)
            get_target_property(PLUGIN_TARGET_TYPE ${PLUGIN_TARGET} TYPE)
            if(NOT PLUGIN_TARGET_TYPE STREQUAL "INTERFACE_LIBRARY")
                add_dependencies(${PLUGIN_TARGET} check_output_limiters)
            endif()
        endforeach()
    endif()
endforeach()
