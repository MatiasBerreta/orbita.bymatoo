cmake_minimum_required(VERSION 3.22)

project(ORBITA_BYMATOO VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static MSVC runtime: the plugins work on any Windows PC without installing VC++ redistributables.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(ORB_BUILD_TESTS "Build the meter test and UI snapshot tools" OFF)

# JUCE: use a local checkout if given (-DJUCE_DIR=...), otherwise download it.
set(JUCE_DIR "" CACHE PATH "Path to a local JUCE checkout")
if(JUCE_DIR AND EXISTS "${JUCE_DIR}/CMakeLists.txt")
    add_subdirectory("${JUCE_DIR}" JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

if(MSVC)
    add_compile_options(/utf-8 /bigobj)
endif()

#==============================================================================
# APOGEO.BYMATOO - mastering (Etapa 1)
juce_add_plugin(ApogeoByMatoo
    VERSION 1.0.1
    COMPANY_NAME "Matoo"
    COMPANY_WEBSITE "https://github.com/MatiasBerreta"
    PLUGIN_MANUFACTURER_CODE Mato
    PLUGIN_CODE Apgo
    PRODUCT_NAME "APOGEO_BYMATOO"
    PLUGIN_NAME "APOGEO.BYMATOO"
    BUNDLE_ID "com.matoo.apogeobymatoo"
    FORMATS VST3
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    VST3_CATEGORIES Fx Mastering Analyzer
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(ApogeoByMatoo PRIVATE
    Source/Apogeo/PluginProcessor.cpp
    Source/Apogeo/PluginEditor.cpp)

target_compile_definitions(ApogeoByMatoo PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_MP3AUDIOFORMAT=1)

target_link_libraries(ApogeoByMatoo
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

#==============================================================================
if(ORB_BUILD_TESTS)
    # Medición contra EBU Tech 3341/3342 (sin JUCE)
    add_executable(MeterTest Tests/MeterTest.cpp)

    juce_add_console_app(UISnapshot PRODUCT_NAME "UISnapshot")
    target_sources(UISnapshot PRIVATE Tests/UISnapshot.cpp
                   Source/Apogeo/PluginProcessor.cpp Source/Apogeo/PluginEditor.cpp)
    target_compile_definitions(UISnapshot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="APOGEO.BYMATOO" JucePlugin_VersionString="1.0.0")
    target_link_libraries(UISnapshot PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)

    # APOGEO: 5 temas sintéticos; arranque neutro, primer ANALIZAR y primer pedido a COPILOTO limpios
    juce_add_console_app(MasterTest PRODUCT_NAME "MasterTest")
    target_sources(MasterTest PRIVATE Tests/MasterTest.cpp
                   Source/Apogeo/PluginProcessor.cpp Source/Apogeo/PluginEditor.cpp)
    target_compile_definitions(MasterTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="APOGEO.BYMATOO" JucePlugin_VersionString="1.0.1")
    target_link_libraries(MasterTest PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)

    # COPILOTO (Etapa 3): límites, pedido, respuestas y charla con API simulada (sin red ni API key)
    juce_add_console_app(CopilotoTest PRODUCT_NAME "CopilotoTest")
    target_sources(CopilotoTest PRIVATE Tests/CopilotoTest.cpp)
    target_compile_definitions(CopilotoTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
    target_link_libraries(CopilotoTest PRIVATE juce::juce_gui_basics juce::juce_recommended_config_flags)
endif()

#==============================================================================
# SATELITE.BYMATOO - mezcla (Etapa 2): ver cmake/Satelite.cmake
include(cmake/Satelite.cmake)
