cmake_minimum_required(VERSION 3.19)
project(ReverbPlugin1 VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG v3.7.12_build_20
    GIT_SHALLOW TRUE
    GIT_SUBMODULES base cmake pluginterfaces public.sdk
)
FetchContent_MakeAvailable(vst3sdk)
# Exact case matters: the SDK's smtg_target_add_library_main() only adds the platform
# module entry point (dllmain.cpp / linuxmain.cpp / macmain.cpp) when this variable is set.
set(public_sdk_SOURCE_DIR "${vst3sdk_SOURCE_DIR}/public.sdk")

smtg_add_vst3plugin(ReverbPlugin1
    source/factory.cpp source/processor.cpp source/controller.cpp source/reverb.cpp
    source/version.h source/plugids.h source/processor.h source/controller.h source/params.h source/reverb.h
)
target_link_libraries(ReverbPlugin1 PRIVATE sdk)
target_include_directories(ReverbPlugin1 PRIVATE ${vst3sdk_SOURCE_DIR})
if(SMTG_MAC)
    smtg_target_set_bundle(ReverbPlugin1 BUNDLE_IDENTIFIER com.aquaslopper.reverbplugin1 COMPANY_NAME "Audio Plugin Project")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(ReverbDspTests tests/reverb_tests.cpp source/reverb.cpp)
    target_include_directories(ReverbDspTests PRIVATE source)
    add_test(NAME ReverbDspTests COMMAND ReverbDspTests)
endif()
