cmake_minimum_required(VERSION 3.22)

project(SliceLab VERSION 0.1.0)

# Which build this is, shown in the status line when the plugin opens, so it's easy to tell
# whether Live has loaded the newest install. Read at configure time (the build script
# reconfigures every run); "+" means there were uncommitted changes.
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                OUTPUT_VARIABLE SLICELAB_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                OUTPUT_VARIABLE SLICELAB_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT SLICELAB_COMMIT)
    set(SLICELAB_COMMIT "unknown")
endif()
if(SLICELAB_DIRTY)
    string(APPEND SLICELAB_COMMIT "+")
endif()
string(TIMESTAMP SLICELAB_BUILT "%b %d %H:%M")
set(SLICELAB_BUILD "${SLICELAB_COMMIT}, built ${SLICELAB_BUILT}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

add_subdirectory(external/JUCE)

juce_add_plugin(SliceLab
    COMPANY_NAME "SliceLab"
    BUNDLE_ID "com.slicelab.slicelab"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    NEEDS_WEB_BROWSER TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Slcl
    PLUGIN_CODE Slc1
    FORMATS AU VST3 Standalone
    # the standalone app records from the audio interface's inputs, which macOS asks permission for
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "SliceLab records from your audio interface's inputs on the Sampler page."
    PRODUCT_NAME "SliceLab")

# Dig: Crate-Digger's web page (external/crate-digger, a pinned git submodule) and
# SliceLab's own additions to it, built into the plugin. See Source/DigPage.h.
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

set(SLICELAB_CORE_SOURCES
    Source/SampleModel.cpp
    Source/Chopper.cpp
    Source/SampleOps.cpp
    Source/Analysis.cpp)

set(SLICELAB_ALL_SOURCES
    ${SLICELAB_CORE_SOURCES}
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/DigPage.cpp
    Source/WaveformView.cpp
    Source/PadGrid.cpp
    Source/Widgets.cpp
    Source/Skins.cpp
    Source/Panels.cpp
    Source/TrackView.cpp
    Source/TuneStrip.cpp
    Source/LibraryPanel.cpp
    Source/SamplerView.cpp
    Source/BassSynth.cpp
    Source/BassPresets.cpp
    Source/BassView.cpp
    Source/DrumSynth.cpp
    Source/HybridDrums.cpp
    Source/Sequencer.cpp
    Source/DrumView.cpp
    Source/StemExport.cpp
    Source/ExportPanel.cpp
    Source/GridView.cpp
    Source/PatternsView.cpp)

target_sources(SliceLab PRIVATE ${SLICELAB_ALL_SOURCES})

target_compile_definitions(SliceLab PUBLIC
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    SLICELAB_VERSION="${PROJECT_VERSION}" SLICELAB_BUILD="${SLICELAB_BUILD}")

target_link_libraries(SliceLab
    PRIVATE
        SliceLabDigAssets
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Headless tests for the chop / process engine and the processor
juce_add_console_app(SliceLabTests PRODUCT_NAME "SliceLabTests")
target_sources(SliceLabTests PRIVATE ${SLICELAB_ALL_SOURCES} Source/Calibration.cpp Tests/CoreTests.cpp)
target_compile_definitions(SliceLabTests PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JucePlugin_Name="SliceLab" SLICELAB_VERSION="${PROJECT_VERSION}" SLICELAB_BUILD="${SLICELAB_BUILD}")
target_link_libraries(SliceLabTests
    PRIVATE SliceLabDigAssets juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Checks the Analog drums against recordings of real hardware (see Source/Calibration.h)
juce_add_console_app(SliceLabCalibrate PRODUCT_NAME "SliceLabCalibrate")
target_sources(SliceLabCalibrate PRIVATE ${SLICELAB_ALL_SOURCES} Source/Calibration.cpp Tools/CalibrateMain.cpp)
target_compile_definitions(SliceLabCalibrate PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JucePlugin_Name="SliceLab" SLICELAB_VERSION="${PROJECT_VERSION}" SLICELAB_BUILD="${SLICELAB_BUILD}")
target_link_libraries(SliceLabCalibrate
    PRIVATE SliceLabDigAssets juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
