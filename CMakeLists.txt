cmake_minimum_required(VERSION 3.22)
project(CALIBURN VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)

add_subdirectory(${JUCE_DIR} JUCE)

juce_add_plugin(CALIBURN
    PRODUCT_NAME "CALIBURN"
    COMPANY_NAME "XY Calibur"
    PLUGIN_MANUFACTURER_CODE Clbr
    PLUGIN_CODE Cal1
    FORMATS VST3
    NEEDS_WEBVIEW2 TRUE
    NEEDS_WEB_BROWSER TRUE)

juce_add_binary_data(CaliburnUI SOURCES ui.html)

target_sources(CALIBURN PRIVATE Plugin.cpp)
target_compile_definitions(CALIBURN PUBLIC
    JUCE_WEB_BROWSER=1 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(CALIBURN
    PRIVATE CaliburnUI juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

