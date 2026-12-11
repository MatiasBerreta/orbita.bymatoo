#==============================================================================
# SATELITE.BYMATOO - mezcla por canal y por bus (Etapa 2)
# Se incluye desde el CMakeLists.txt raíz (necesita JUCE ya cargado).

set(SATELITE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Satelite/PluginProcessor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Satelite/PluginEditor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Satelite/Ui/Components.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Satelite/Ui/Pages.cpp)

juce_add_plugin(SateliteByMatoo
    COMPANY_NAME "Matoo"
    COMPANY_WEBSITE "https://github.com/MatiasBerreta"
    PLUGIN_MANUFACTURER_CODE Mato
    PLUGIN_CODE Satl
    PRODUCT_NAME "SATELITE_BYMATOO"
    PLUGIN_NAME "SATELITE.BYMATOO"
    BUNDLE_ID "com.matoo.satelitebymatoo"
    FORMATS VST3
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    VST3_CATEGORIES Fx Dynamics EQ
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(SateliteByMatoo PRIVATE ${SATELITE_SOURCES})

target_compile_definitions(SateliteByMatoo PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(SateliteByMatoo
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(ORB_BUILD_TESTS)
    # DSP, Red entre instancias, gain staging, balance, deshacer + capturas de la interfaz
    juce_add_console_app(SateliteTest PRODUCT_NAME "SateliteTest")
    target_sources(SateliteTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Tests/SateliteTest.cpp ${SATELITE_SOURCES})
    target_compile_definitions(SateliteTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="SATELITE.BYMATOO" JucePlugin_VersionString="0.1.0")
    target_link_libraries(SateliteTest PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_recommended_config_flags)
endif()
