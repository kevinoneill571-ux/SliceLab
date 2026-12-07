#pragma once

#include "PluginProcessor.h"
#include "WaveformView.h"
#include "Widgets.h"

using StatusFn = std::function<void (const juce::String&, bool isError)>;

/** CHOP tab: START / END / CUE / SLICE fields, LINK SLICES, and the chop mode selector
    with its settings. Changing a chop setting re-chops straight away, as on the MPC. */
class ChopPanel : public juce::Component, private juce::Timer
{
public:
    ChopPanel (SliceLabProcessor&, WaveformView&);
    void resized() override;
    void refresh();
    void loadSettings();   // shows proc.chopSettings without re-chopping
    StatusFn onStatus;

private:
    void timerCallback() override;
    void modeChanged();
    void requestChop();
    void storeSettings();
    slicelab::ChopSettings readSettings() const;
    void setBoundary (bool isStart, int value);

    SliceLabProcessor& proc;
    WaveformView& wave;

    DataField start { "Start" }, end { "End" }, cue { "Cue" }, slice { "Slice" };
    juce::TextButton link { "Link slices" };
    SegmentedControl mode { { "Manual", "Threshold", "Regions", "BPM" } };
    DataField sensitivity { "Sensitivity" }, minLength { "Min length" }, regions { "Regions" },
              bpm { "BPM" }, division { "Division" };
    juce::TextButton detect { "Detect" }, snap { "Snap 0X" }, clear { "Clear" };

    std::vector<slicelab::Slice> gestureOriginal;
    bool inGesture = false;
    int lastSliceCount = -1;
};

/** PAD tab: playback settings of the selected slice. */
class SlicePanel : public juce::Component
{
public:
    explicit SlicePanel (SliceLabProcessor&);
    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();

private:
    void setup (DataField&, double min, double max, double step, double def,
                std::function<juce::String (double)> text, std::function<void (slicelab::Slice&, float)> apply);
    void snapSelected();

    SliceLabProcessor& proc;
    DataField tune { "Tune" }, fine { "Fine" }, level { "Level" }, pan { "Pan" }, attack { "Attack" },
              decay { "Decay" }, mute { "Mute group" };
    juce::TextButton reverse { "Reverse" }, snap { "Snap 0X" };
    SegmentedControl trigger { { "One shot", "Note on" } };
    juce::String info;
    juce::Rectangle<int> infoArea;
};

/** PROCESS tab: destructive edits on the range, the selected slice or the whole sample. */
class ProcessPanel : public juce::Component
{
public:
    ProcessPanel (SliceLabProcessor&, WaveformView&);
    void resized() override;
    void paint (juce::Graphics&) override;
    StatusFn onStatus;

private:
    bool getTarget (int& a, int& b);
    void run (const juce::String& name, std::function<void (slicelab::SampleData&, int, int)> op, bool clearsRange);

    SliceLabProcessor& proc;
    WaveformView& wave;
    SegmentedControl target { { "Range", "Slice", "Whole" } };
    juce::TextButton normalise { "Normalize" }, reverse { "Reverse" }, fadeIn { "Fade in" }, fadeOut { "Fade out" },
                     silence { "Silence" }, crop { "Crop" }, discard { "Discard" }, stretch { "Stretch" },
                     pitch { "Pitch" }, keepLength { "Keep length" };
    DataField length { "Length" }, semitones { "Pitch" };
    juce::Rectangle<int> hintArea;
};
