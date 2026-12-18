#pragma once

#include "PluginProcessor.h"
#include "Widgets.h"

using TrackStatusFn = std::function<void (const juce::String&, bool isError)>;

/** Tracks view display: the current track's audio with its chops as numbered regions.
    The chop on the selected pad is highlighted. Clicking a chop puts it on the selected pad. */
class TrackWaveView : public juce::Component
{
public:
    explicit TrackWaveView (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    TrackStatusFn onStatus;

private:
    const slicelab::Track* track() const;
    void rebuildPeaks (const slicelab::Track&, int width);
    float sampleToX (const slicelab::Track&, double s) const;
    int chopAt (const slicelab::Track&, float x) const;

    SliceLabProcessor& proc;
    juce::Rectangle<int> waveArea;
    std::vector<float> peakMin, peakMax;
    int peaksUid = -1, peaksWidth = 0;
    int heldPad = -1, heldTrack = -1;
};

/** Settings of the selected pad on the current track, and the track's own controls. */
class TrackPanel : public juce::Component
{
public:
    explicit TrackPanel (SliceLabProcessor&);
    void resized() override;
    void refresh();

    TrackStatusFn onStatus;

    void renameCurrent();
    void saveCurrent();
    void loadTrack();
    void deleteCurrent();

private:
    void setup (DataField&, double min, double max, double step, double def,
                std::function<juce::String (double)> text, std::function<void (slicelab::Slice&, float)> apply);
    void editPad (const std::function<void (slicelab::Slice&)>& fn);
    bool hasTrack() const { return proc.currentTrack >= 0 && proc.currentTrack < proc.getNumTracks(); }
    void status (const juce::String& s, bool err = false) { if (onStatus) onStatus (s, err); }

public:
    /** The MIDI ch field's choices: None (0, no channel of its own), then 2-16. */
    static int channelOfChoice (int choice) noexcept { return choice <= 0 ? 0 : choice + SliceLabProcessor::kFirstTrackChannel - 1; }
    static int choiceOfChannel (int midiChannel) noexcept
    { return midiChannel < SliceLabProcessor::kFirstTrackChannel ? 0 : juce::jmin (midiChannel, 16) - SliceLabProcessor::kFirstTrackChannel + 1; }
    /** What the status line says after a track file loads as track `idx`. */
    static juce::String loadedText (const SliceLabProcessor&, int idx, const juce::String& fileName);

private:
    SliceLabProcessor& proc;
    DataField chop { "Chop" }, tune { "Tune" }, fine { "Fine" }, level { "Level" }, pan { "Pan" },
              attack { "Attack" }, decay { "Decay" }, mute { "Mute" }, channel { "MIDI ch" },
              padsCut { "Pads cut" };
    juce::TextButton reverse { "Reverse" }, rename { "Rename" }, save { "Save file" }, load { "Load file" },
                     remove { "Delete" };
    SegmentedControl trigger { { "One shot", "Note on" } };
    int lastNumChops = -1;
    std::unique_ptr<juce::FileChooser> chooser;
};
