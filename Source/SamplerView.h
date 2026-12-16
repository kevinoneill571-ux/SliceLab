#pragma once

#include "PluginProcessor.h"
#include "Widgets.h"

/** The Sample tab's screen (like the MPC's Sampler): the take as it records, its slice marks,
    the length counter and an input meter with the threshold (drag it on the meter). */
class SamplerScreen : public juce::Component
{
public:
    juce::String audioSettingsName { "Options > Audio/MIDI Settings" };   // where the app keeps its interface settings
    explicit SamplerScreen (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

    /** Call from the editor's timer: reads the meter and the new audio. */
    void tick();

    std::function<void()> onThresholdChanged;

private:
    void updatePeaks();
    float levelToY (float db) const;
    void setThresholdFromY (int y);

    SliceLabProcessor& proc;
    juce::Rectangle<int> waveArea, meterArea, infoArea;
    static constexpr int peakBlock = 256;
    std::vector<float> peakMin, peakMax;
    int peaksBuiltTo = 0;
    float meterDb = -100.0f, holdDb = -100.0f;
    int holdTicks = 0, silentTicks = 0;
};

/** The Edit page's Sample tab: how a sample gets in. Import and Library first (at the left),
    then recording: Input, Channels, Threshold, Max length and Method, then
    Arm / Record / Stop / Add slice, and Discard / Keep for a finished take. */
class SamplerPanel : public juce::Component
{
public:
    explicit SamplerPanel (SliceLabProcessor&);
    void paint (juce::Graphics&) override;
    /** Where the app keeps its audio interface settings, for the hints ("Options > Audio/MIDI Settings"). */
    void setAudioSettingsName (const juce::String&);
    void resized() override;
    void refresh();
    /** Call from the editor's timer: rebuilds Input when the audio interface changes. */
    void tick();

    std::function<void (const juce::String&, bool)> onStatus;
    /** A take was kept as a new program (index). */
    std::function<void (int)> onKept;
    /** Import: add samples to the library as programs. Library: open the library. */
    std::function<void()> onImport, onLibrary;

private:
    juce::String audioSettingsName { "Options > Audio/MIDI Settings" };
    /** Standalone app: fills Input with the interface's inputs (pairs, then single inputs). */
    void buildInputChoices();
    int inputIndexForSettings() const;

    SliceLabProcessor& proc;
    int inputsListed = -1;   // the interface's input count Input was last built for
    int dividerX = 0;        // the line between Import and recording
    DataField input { "Input" }, channels { "Channels" }, threshold { "Threshold" }, maxLength { "Max length" },
              method { "Method" };
    juce::TextButton importButton { "Import" }, libraryButton { "Library" };
    juce::TextButton arm { "Arm" }, record { "Record" }, stop { "Stop" }, addSlice { "Add slice" },
                     discard { "Discard" }, keep { "Keep as new program" };
};
