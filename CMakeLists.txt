cmake_minimum_required(VERSION 3.22)

project(SliceLab VERSION 0.1.0)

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
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(SliceLab
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Headless tests for the chop / process engine and the processor
juce_add_console_app(SliceLabTests PRODUCT_NAME "SliceLabTests")
target_sources(SliceLabTests PRIVATE ${SLICELAB_ALL_SOURCES} Source/Calibration.cpp Tests/CoreTests.cpp)
target_compile_definitions(SliceLabTests PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JucePlugin_Name="SliceLab")
target_link_libraries(SliceLabTests
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Checks the Analog drums against recordings of real hardware (see Source/Calibration.h)
juce_add_console_app(SliceLabCalibrate PRODUCT_NAME "SliceLabCalibrate")
target_sources(SliceLabCalibrate PRIVATE ${SLICELAB_ALL_SOURCES} Source/Calibration.cpp Tools/CalibrateMain.cpp)
target_compile_definitions(SliceLabCalibrate PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JucePlugin_Name="SliceLab")
target_link_libraries(SliceLabCalibrate
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
