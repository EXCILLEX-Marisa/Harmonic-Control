cmake_minimum_required(VERSION 3.22)
project(HarmonicControl VERSION 0.2.0 LANGUAGES C CXX)

include(FetchContent)
set(JUCE_PATH "" CACHE PATH "Local JUCE 8.0.12 checkout")
if(JUCE_PATH)
    file(READ "${JUCE_PATH}/modules/juce_core/system/juce_StandardHeader.h" juce_version_header)
    foreach(component MAJOR_VERSION MINOR_VERSION BUILDNUMBER)
        string(REGEX MATCH "#define[ \t]+JUCE_${component}[ \t]+([0-9]+)" match "${juce_version_header}")
        set(juce_${component} "${CMAKE_MATCH_1}")
    endforeach()
    if(NOT "${juce_MAJOR_VERSION}.${juce_MINOR_VERSION}.${juce_BUILDNUMBER}" STREQUAL "8.0.12")
        message(FATAL_ERROR "Harmonic Control requires JUCE 8.0.12")
    endif()
    add_subdirectory("${JUCE_PATH}" "${CMAKE_BINARY_DIR}/JUCE")
else()
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 29396c22c93392d6738e021b83196283d6e4d850)
    FetchContent_MakeAvailable(JUCE)
endif()

add_library(HarmonicControlDSP STATIC
    Source/dsp/HarmonicControl.cpp
    Source/dsp/RmsColor.cpp)
target_include_directories(HarmonicControlDSP PUBLIC Source)
target_compile_features(HarmonicControlDSP PUBLIC cxx_std_17)

juce_add_binary_data(LimiterFonts HEADER_NAME LimiterFonts.h NAMESPACE LimiterFonts
    SOURCES Source/limiter_product/assets/fonts/InterRegular.otf
            Source/limiter_product/assets/fonts/InterSemiBold.otf)

juce_add_plugin(HarmonicControl
    VERSION 0.2.0
    COMPANY_NAME "Miawy Research"
    BUNDLE_ID com.miawyresearch.harmoniccontrol
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Miaw
    PLUGIN_CODE HaCo
    FORMATS VST3 Standalone
    PRODUCT_NAME "Harmonic Control")
juce_generate_juce_header(HarmonicControl)
target_sources(HarmonicControl PRIVATE
    Source/harmonic_product/HarmonicControlProcessor.cpp
    Source/harmonic_product/HarmonicControlEditor.cpp
    Source/harmonic_product/ui/HarmonicKnobCell.cpp
    Source/harmonic_product/ui/HarmonicTransferDisplay.cpp
    Source/harmonic_product/ui/HarmonicSpectrumDisplay.cpp
    Source/harmonic_product/ui/HarmonicMeterRail.cpp
    Source/limiter_product/ui/Typography.cpp
    Source/limiter_product/ui/LimiterLookAndFeel.cpp)
target_include_directories(HarmonicControl PRIVATE Source)
target_compile_features(HarmonicControl PRIVATE cxx_std_17)
target_compile_definitions(HarmonicControl PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(HarmonicControl PRIVATE HarmonicControlDSP LimiterFonts
    juce::juce_audio_utils juce::juce_dsp juce::juce_gui_extra juce::juce_opengl
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
if(MSVC)
    target_compile_options(HarmonicControl PRIVATE /utf-8 /permissive-)
    target_compile_options(HarmonicControlDSP PRIVATE /utf-8 /permissive-)
endif()

option(HC_ENABLE_VISAGE "Build the Windows Direct3D 11 editor" ${WIN32})
set(HC_VISAGE_SOURCE_DIR "" CACHE PATH "Local checkout of the pinned Visage revision")
if(WIN32 AND HC_ENABLE_VISAGE)
    include(cmake/HarmonicControlVisage.cmake)
endif()

include(CTest)
if(BUILD_TESTING)
    function(hc_add_test name)
        add_executable(HarmonicControl${name}Tests ${ARGN})
        target_include_directories(HarmonicControl${name}Tests PRIVATE Source
            "${CMAKE_CURRENT_BINARY_DIR}/HarmonicControl_artefacts/JuceLibraryCode")
        target_link_libraries(HarmonicControl${name}Tests PRIVATE HarmonicControl HarmonicControlDSP
            juce::juce_audio_utils juce::juce_dsp)
        if(MSVC)
            target_compile_options(HarmonicControl${name}Tests PRIVATE /utf-8 /permissive-)
        endif()
        if(name STREQUAL "Orders")
            add_test(NAME HarmonicControl${name} COMMAND HarmonicControl${name}Tests "${CMAKE_CURRENT_SOURCE_DIR}/presets")
        else()
            add_test(NAME HarmonicControl${name} COMMAND HarmonicControl${name}Tests)
        endif()
    endfunction()
    hc_add_test(Product Tests/test_round151_hc_product.cpp)
    hc_add_test(RmsMode Tests/test_hc_rms_mode.cpp)
    hc_add_test(UI Tests/test_harmonic_control_editor_ui.cpp)
    hc_add_test(Probe Tests/test_hc_probe.cpp)
    hc_add_test(Orders Tests/test_hc_orders.cpp Tests/round188_allocation_probe.cpp)
    if(WIN32 AND HC_ENABLE_VISAGE)
        hc_add_test(VisageHardware Tests/test_hc_visage.cpp)
    endif()
endif()
