cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)
project(Nyzyna VERSION 1.4.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # no redistributable needed

set(JUCE_DIR "${CMAKE_SOURCE_DIR}/third_party/JUCE" CACHE PATH "JUCE 9.0.7, patched by scripts/patch_juce.py")
add_subdirectory("${JUCE_DIR}" JUCE EXCLUDE_FROM_ALL)

# --- Player for .nam files: NeuralAmpModelerCore 0.6.2 and Eigen, patched by scripts/patch_nam.py ---------------------
set(NAM_DIR "${CMAKE_SOURCE_DIR}/third_party/nam")
set(NAM_INCLUDES "${NAM_DIR}" "${NAM_DIR}/NAM" "${NAM_DIR}/Dependencies/nlohmann" "${CMAKE_SOURCE_DIR}/third_party/eigen")
list(TRANSFORM NAM_INCLUDES PREPEND "/external:I" OUTPUT_VARIABLE NAM_FLAGS)
list(PREPEND NAM_FLAGS "/external:W0" "/I${CMAKE_SOURCE_DIR}/src/dsp/nam" "/FI${CMAKE_SOURCE_DIR}/src/dsp/nam/guard.h") # its checks throw
set(NAM_PARTS activations conv1d dsp get_dsp lstm nam_file ring_buffer util wav wavenet/model wavenet/slimmable)
list(TRANSFORM NAM_PARTS REPLACE "(.+)" "${NAM_DIR}/NAM/\\1.cpp")
add_library(nyznam STATIC ${NAM_PARTS})
target_compile_options(nyznam PRIVATE /utf-8 /W0 /fp:precise /bigobj ${NAM_FLAGS})
target_compile_definitions(nyznam PRIVATE NOMINMAX _USE_MATH_DEFINES)

# --- Sound: no JUCE in here ------------------------------------------------------------------------------------------
file(GLOB NYZ_DSP CONFIGURE_DEPENDS src/dsp/*.cpp src/engine/*.cpp)
add_library(nyzdsp STATIC ${NYZ_DSP})
set_source_files_properties(src/dsp/AmpCapture.cpp PROPERTIES COMPILE_OPTIONS "/bigobj;${NAM_FLAGS}")
target_link_libraries(nyzdsp PRIVATE nyznam)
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
target_compile_definitions(nyz_engine_tests PRIVATE NYZ_NAM_DIR="${NAM_DIR}" NYZ_NAM_RENDER="$<TARGET_FILE:nam_render>")

# The library's own command line tool, the yardstick for our player
file(GLOB NAM_ALL "${NAM_DIR}/NAM/*.cpp" "${NAM_DIR}/NAM/wavenet/*.cpp")
add_executable(nam_render "${NAM_DIR}/tools/render.cpp" "${CMAKE_SOURCE_DIR}/third_party/audiodsptools/dsp/wav.cpp" ${NAM_ALL})
target_include_directories(nam_render PRIVATE "${CMAKE_SOURCE_DIR}/third_party/audiodsptools/dsp" ${NAM_INCLUDES})
target_compile_options(nam_render PRIVATE /utf-8 /W0 /bigobj)
target_compile_definitions(nam_render PRIVATE NOMINMAX _USE_MATH_DEFINES)
add_dependencies(nyz_engine_tests nam_render)

file(GLOB NYZ_APP_TESTS CONFIGURE_DEPENDS tests/app/*.cpp)
add_executable(nyz_app_tests ${NYZ_APP_TESTS})
target_compile_definitions(nyz_app_tests PRIVATE NYZ_NAM_DIR="${NAM_DIR}")
target_link_libraries(nyz_app_tests PRIVATE Nyzyna nyzdsp NyzynaAssets juce::juce_audio_utils)
target_compile_definitions(nyz_app_tests PRIVATE $<TARGET_PROPERTY:Nyzyna,COMPILE_DEFINITIONS>)
target_include_directories(nyz_app_tests PRIVATE $<TARGET_PROPERTY:Nyzyna,INCLUDE_DIRECTORIES>)
