cmake_minimum_required(VERSION 3.22)
project(Privileged VERSION 3.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
                          GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(Privileged
    PRODUCT_NAME "PRIVILEGED"
    COMPANY_NAME "Cheena"
    PLUGIN_MANUFACTURER_CODE Chna
    PLUGIN_CODE F076
    FORMATS VST3
    VST3_CATEGORIES Fx Dynamics)

juce_add_binary_data(PrivilegedAssets SOURCES
    Assets/bg.png Assets/cap.png Assets/lit.png Assets/dark.png
    Assets/tlit.png Assets/tdark.png Assets/limlit.png)
set_target_properties(PrivilegedAssets PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_sources(Privileged PRIVATE Source/Plugin.cpp)
target_compile_definitions(Privileged PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(Privileged
    PRIVATE PrivilegedAssets juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
