cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)
project(Nyzyna VERSION 1.2.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # no redistributable needed

set(JUCE_DIR "${CMAKE_SOURCE_DIR}/third_party/JUCE" CACHE PATH "JUCE 9.0.7, patched by scripts/patch_juce.py")
add_subdirectory("${JUCE_DIR}" JUCE EXCLUDE_FROM_ALL)

# --- Sound: no JUCE in here ------------------------------------------------------------------------------------------
file(GLOB NYZ_DSP CONFIGURE_DEPENDS src/dsp/*.cpp src/engine/*.cpp)
add_library(nyzdsp STATIC ${NYZ_DSP})
target_include_directories(nyzdsp PUBLIC src)
target_compile_options(nyzdsp PUBLIC /utf-8 PRIVATE /W4 /permissive- /fp:precise)
target_compile_definitions(nyzdsp PUBLIC NOMINMAX _USE_MATH_DEFINES)

# --- Pictures, fonts, test bass --------------------------------------------------------------------------------------
file(GLOB NYZ_ASSETS CONFIGURE_DEPENDS assets/img/*.webp assets/fonts/ui/*.ttf assets/audio/*.flac assets/presets/*.nyzyna)
juce_add_binary_data(NyzynaAssets HEADER_NAME Assets.h NAMESPACE assets SOURCES assets/layout.json assets/release/CLAUDE.md ${NYZ_ASSETS})
set_target_properties(NyzynaAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- Program and plugin ----------------------------------------------------------------------------------------------
juce_add_plugin(Nyzyna
    PRODUCT_NAME "Nyzyna"
    COMPANY_NAME "Nyzyna"
    BUNDLE_ID "app.nyzyna.bass"
    PLUGIN_MANUFACTURER_CODE Nyzy # fixed for ever: projects find the plugin by these codes
    PLUGIN_CODE Nyz1
    FORMATS Standalone VST3
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    VST3_CATEGORIES Fx Distortion
    ICON_BIG "${CMAKE_SOURCE_DIR}/assets/icon/nyzyna.png" # both drawn by scripts/make_icon.py
    ICON_SMALL "${CMAKE_SOURCE_DIR}/assets/icon/nyzyna_small.png"
    COPY_PLUGIN_AFTER_BUILD FALSE)

file(GLOB_RECURSE NYZ_APP CONFIGURE_DEPENDS src/app/*.cpp src/ui/*.cpp)
target_sources(Nyzyna PRIVATE ${NYZ_APP})
target_compile_definitions(Nyzyna PUBLIC
    JUCE_ASIO=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1)
target_link_libraries(Nyzyna
    PRIVATE nyzdsp NyzynaAssets juce::juce_audio_utils juce::juce_cryptography
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# --- Tests ------------------------------------------------------------------------------------------------------------
file(GLOB NYZ_TESTS CONFIGURE_DEPENDS tests/engine/*.cpp)
add_executable(nyz_engine_tests tests/harness/main.cpp ${NYZ_TESTS})
target_link_libraries(nyz_engine_tests PRIVATE nyzdsp)

file(GLOB NYZ_APP_TESTS CONFIGURE_DEPENDS tests/app/*.cpp)
add_executable(nyz_app_tests ${NYZ_APP_TESTS})
target_link_libraries(nyz_app_tests PRIVATE Nyzyna nyzdsp NyzynaAssets juce::juce_audio_utils)
target_compile_definitions(nyz_app_tests PRIVATE $<TARGET_PROPERTY:Nyzyna,COMPILE_DEFINITIONS>)
target_include_directories(nyz_app_tests PRIVATE $<TARGET_PROPERTY:Nyzyna,INCLUDE_DIRECTORIES>)
