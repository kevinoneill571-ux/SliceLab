cmake_minimum_required(VERSION 3.22)

project(SliceLab VERSION 0.1.0)

# Which build this is, shown in the status line when the plugin opens, so it's easy to tell
# whether Live has loaded the newest install. Read at configure time (the build script
# reconfigures every run); "+" means there were uncommitted changes.
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE SLICELAB_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE SLICELAB_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT SLICELAB_COMMIT)
    set(SLICELAB_COMMIT "unknown")
endif()
if(SLICELAB_DIRTY)
    string(APPEND SLICELAB_COMMIT "+")
endif()
string(TIMESTAMP SLICELAB_BUILT "%b %d %H:%M")
set(SLICELAB_BUILD "${SLICELAB_COMMIT}, built ${SLICELAB_BUILT}")
# It goes in one small generated file (not a compiler flag, which would change every file's command
# line, so each configure rebuilt everything, JUCE included). configure_file only rewrites it when
# the text changes, and then only that file recompiles.
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/Source/BuildInfo.cpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/BuildInfo.cpp @ONLY)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

# What to build. Another project that includes SliceLab (SliceBox adds it as a submodule) gets
# only the two libraries unless it asks for more.
option(SLICELAB_WITH_DIG "Build the Dig page (Crate-Digger in a web view). Needs WebKit on Linux." ON)
option(SLICELAB_BUILD_PLUGIN "Build the plugin (VST3, AU on a Mac) and the standalone app" ${PROJECT_IS_TOP_LEVEL})
option(SLICELAB_BUILD_TESTS "Build SliceLabTests and SliceLabCalibrate" ${PROJECT_IS_TOP_LEVEL})

if(NOT COMMAND juce_add_plugin)   # unless the including project brought its own JUCE
    add_subdirectory(external/JUCE)
endif()

# JUCE's module targets carry the modules' .cpp files as INTERFACE sources, so linking one to a
# library compiles JUCE into that library. SliceLab's libraries take only JUCE's headers and
# settings from the modules named here and from everything they depend on. Whatever links the
# libraries (the plugin, the tests, SliceBox) links the same JUCE modules, and JUCE is compiled
# once, there.
function(slicelab_use_juce_headers target)
    set(pending ${ARGN})
    set(seen)
    while(pending)
        list(POP_FRONT pending dep)
        if(NOT TARGET "${dep}")
            continue()
        endif()
        get_target_property(aliased "${dep}" ALIASED_TARGET)
        if(aliased)
            set(dep "${aliased}")
        endif()
        if(dep IN_LIST seen)
            continue()
        endif()
        list(APPEND seen "${dep}")
        target_include_directories(${target} PRIVATE "$<TARGET_PROPERTY:${dep},INTERFACE_INCLUDE_DIRECTORIES>")
        target_compile_definitions(${target} PRIVATE "$<TARGET_PROPERTY:${dep},INTERFACE_COMPILE_DEFINITIONS>")
        target_compile_options(${target} PRIVATE "$<TARGET_PROPERTY:${dep},INTERFACE_COMPILE_OPTIONS>")
        get_target_property(deps "${dep}" INTERFACE_LINK_LIBRARIES)
        if(deps)
            list(APPEND pending ${deps})
        endif()
    endwhile()
endfunction()

set(SLICELAB_JUCE_MODULES juce::juce_audio_utils juce::juce_dsp)

# Dig: Crate-Digger's web page (external/crate-digger, a pinned git submodule) and
# SliceLab's own additions to it, built into the plugin. See Source/DigPage.h.
if(SLICELAB_WITH_DIG)
    set(CRATE_DIGGER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/crate-digger)
    if(NOT EXISTS ${CRATE_DIGGER_DIR}/index.html)
        message(FATAL_ERROR "Crate-Digger is missing. Run: git submodule update --init --recursive")
    endif()
    juce_add_binary_data(SliceLabDigAssets
        HEADER_NAME DigAssets.h
        NAMESPACE DigAssets
        SOURCES
            ${CRATE_DIGGER_DIR}/index.html
            ${CRATE_DIGGER_DIR}/style.css
            ${CRATE_DIGGER_DIR}/img/logo.svg
            ${CRATE_DIGGER_DIR}/js/citizen-dj-index.js
            ${CRATE_DIGGER_DIR}/js/packs-index.js
            ${CRATE_DIGGER_DIR}/js/sources.js
            ${CRATE_DIGGER_DIR}/js/zip.js
            ${CRATE_DIGGER_DIR}/js/waveform.js
            ${CRATE_DIGGER_DIR}/js/analysis.js
            ${CRATE_DIGGER_DIR}/js/export.js
            ${CRATE_DIGGER_DIR}/js/stems.js
            ${CRATE_DIGGER_DIR}/js/local.js
            ${CRATE_DIGGER_DIR}/js/folders.js
            ${CRATE_DIGGER_DIR}/js/community.js
            ${CRATE_DIGGER_DIR}/js/app.js
            Source/Dig/slicelab-pre.js
            Source/Dig/slicelab-post.js)
endif()

# The engine: the processor, chopping, sample edits, analysis, the sequencer and the synths.
# No UI code. The processor's createEditor() is defined with the editor, in SliceLabUI.
add_library(SliceLabEngine STATIC
    Source/SampleModel.cpp
    Source/Chopper.cpp
    Source/SampleOps.cpp
    Source/Analysis.cpp
    Source/BassSynth.cpp
    Source/BassPresets.cpp
    Source/DrumSynth.cpp
    Source/HybridDrums.cpp
    Source/Sequencer.cpp
    Source/StemExport.cpp
    Source/PluginProcessor.cpp
    Source/ProcessorPatterns.cpp
    Source/ProcessorLibrary.cpp)
add_library(SliceLab::Engine ALIAS SliceLabEngine)
target_include_directories(SliceLabEngine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Source)
slicelab_use_juce_headers(SliceLabEngine ${SLICELAB_JUCE_MODULES})
# These settings reach everything that links the engine, so JUCE is compiled with the same ones.
target_compile_definitions(SliceLabEngine PUBLIC
    JUCE_WEB_BROWSER=$<BOOL:${SLICELAB_WITH_DIG}>
    SLICELAB_WITH_DIG=$<BOOL:${SLICELAB_WITH_DIG}>
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    SLICELAB_VERSION="${PROJECT_VERSION}")
# GCC fuses multiplies and adds across statements by default (on arm64, which the Pi is), so two
# code paths that should give the same samples can differ in the last bit. Clang, on a Mac, only
# fuses within one expression. Off for SliceLab's own code keeps the results the same everywhere.
target_compile_options(SliceLabEngine PUBLIC $<$<CXX_COMPILER_ID:GNU>:-ffp-contract=off>)
target_link_libraries(SliceLabEngine PRIVATE
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# The editor and its pages (and the Dig page when SLICELAB_WITH_DIG is on).
add_library(SliceLabUI STATIC
    ${CMAKE_CURRENT_BINARY_DIR}/generated/BuildInfo.cpp
    Source/PluginEditor.cpp
    Source/WaveformView.cpp
    Source/PadGrid.cpp
    Source/Widgets.cpp
    Source/Skins.cpp
    Source/Panels.cpp
    Source/TrackView.cpp
    Source/TuneStrip.cpp
    Source/LibraryPanel.cpp
    Source/SamplerView.cpp
    Source/BassView.cpp
    Source/DrumView.cpp
    Source/ExportPanel.cpp
    Source/GridView.cpp
    Source/PatternSlots.cpp)
add_library(SliceLab::UI ALIAS SliceLabUI)
slicelab_use_juce_headers(SliceLabUI ${SLICELAB_JUCE_MODULES})
target_link_libraries(SliceLabUI
    PUBLIC SliceLabEngine
    PRIVATE juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
# The processor's createEditor() is in SliceLabUI, so anything that links the engine needs the UI
# too. CMake repeats the pair on the link line, which GNU ld (single pass) needs; Apple's linker
# finds the symbols anyway and only warns about the repeat.
if(NOT APPLE)
    target_link_libraries(SliceLabEngine INTERFACE SliceLabUI)
endif()
if(SLICELAB_WITH_DIG)
    target_sources(SliceLabUI PRIVATE Source/DigPage.cpp)
    target_link_libraries(SliceLabUI PUBLIC SliceLabDigAssets)
endif()

if(SLICELAB_BUILD_PLUGIN)
    set(SLICELAB_FORMATS VST3 Standalone)
    if(APPLE)
        list(PREPEND SLICELAB_FORMATS AU)
    endif()

    juce_add_plugin(SliceLab
        COMPANY_NAME "SliceLab"
        BUNDLE_ID "com.slicelab.slicelab"
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        NEEDS_WEB_BROWSER ${SLICELAB_WITH_DIG}
        COPY_PLUGIN_AFTER_BUILD FALSE
        PLUGIN_MANUFACTURER_CODE Slcl
        PLUGIN_CODE Slc1
        FORMATS ${SLICELAB_FORMATS}
        # the standalone app records from the audio interface's inputs, which macOS asks permission for
        MICROPHONE_PERMISSION_ENABLED TRUE
        MICROPHONE_PERMISSION_TEXT "SliceLab records from your audio interface's inputs on the Sampler page."
        PRODUCT_NAME "SliceLab")

    target_sources(SliceLab PRIVATE Source/PluginMain.cpp)
    target_link_libraries(SliceLab
        PRIVATE
            SliceLabUI
            ${SLICELAB_JUCE_MODULES}
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)
endif()

if(SLICELAB_BUILD_TESTS)
    # Headless tests for the chop / process engine, the processor and the editor
    juce_add_console_app(SliceLabTests PRODUCT_NAME "SliceLabTests")
    target_sources(SliceLabTests PRIVATE Source/Calibration.cpp Tests/CoreTests.cpp
        Tests/TestsEngine.cpp Tests/TestsProcessor.cpp Tests/TestsSampling.cpp Tests/TestsBass.cpp
        Tests/TestsDrums.cpp Tests/TestsStems.cpp Tests/TestsEditor.cpp Tests/TestsTransport.cpp
        Tests/TestsMailbox.cpp)
    target_compile_definitions(SliceLabTests PRIVATE JucePlugin_Name="SliceLab")
    target_link_libraries(SliceLabTests
        PRIVATE SliceLabUI ${SLICELAB_JUCE_MODULES}
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

    # Checks the Analog drums against recordings of real hardware (see Source/Calibration.h)
    juce_add_console_app(SliceLabCalibrate PRODUCT_NAME "SliceLabCalibrate")
    target_sources(SliceLabCalibrate PRIVATE Source/Calibration.cpp Tools/CalibrateMain.cpp)
    target_compile_definitions(SliceLabCalibrate PRIVATE JucePlugin_Name="SliceLab")
    target_link_libraries(SliceLabCalibrate
        PRIVATE SliceLabUI ${SLICELAB_JUCE_MODULES}
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endif()
