cmake_minimum_required(VERSION 3.22)
project(CALIBURN VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)

add_subdirectory(${JUCE_DIR} JUCE)

juce_add_plugin(CALIBURN
    PRODUCT_NAME "CALIBURN"
    PLUGIN_MANUFACTURER_CODE Clbr
    PLUGIN_CODE Cal1
    FORMATS VST3)

target_sources(CALIBURN PRIVATE Plugin.cpp)
target_compile_definitions(CALIBURN PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(CALIBURN
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags)
