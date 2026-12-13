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
    SegmentedControl mode { { "Regions", "Manual", "Threshold", "BPM" } };
    DataField sensitivity { "Sensitivity" }, minLength { "Min length" }, regions { "Number of Slices" },
              bpm { "BPM" }, division { "Division" };
    juce::TextButton detect { "Detect" }, snap { "Snap 0X" }, clear { "Clear" };

    std::vector<slicelab::Slice> gestureOriginal;
    bool inGesture = false;
    int lastSliceCount = -1;
};

/** TRIM tab (MPC Trim mode): one slice at a time. Fine-tune its start and end, and set a loop:
    the loop point (yellow "L" on the waveform, drag it), Off / Forward / Reverse / Alternating,
    and a crossfade over the loop seam. */
class TrimPanel : public juce::Component
{
public:
    TrimPanel (SliceLabProcessor&, WaveformView&);
    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();
    StatusFn onStatus;

private:
    void setBoundary (bool isStart, int value);
    void edit (const std::function<void (slicelab::Slice&)>&);

    SliceLabProcessor& proc;
    WaveformView& wave;
    DataField slice { "Slice" }, start { "Start" }, end { "End" }, loopPoint { "Loop point" }, xfade { "X-fade" };
    SegmentedControl loop { { "Loop off", "Forward", "Reverse", "Alternating" } };
    SegmentedControl curve { { "Linear", "Equal power" } };
    juce::Rectangle<int> hintArea;
    juce::String hint;
    std::vector<slicelab::Slice> gestureOriginal;
    bool inGesture = false;
    int lastSliceCount = -1;
};

/** PAD tab: playback settings of the selected slice, on three small pages
    (Sound / Envelope / Filter) so only a handful of fields show at once. */
class SlicePanel : public juce::Component
{
public:
    explicit SlicePanel (SliceLabProcessor&);
    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();

    /** Cutoff field position (0..100) <-> Hz, on a log scale from 20 Hz to 20 kHz. */
    static double cutoffToPosition (double hz);
    static double positionToCutoff (double pos);

private:
    void setup (DataField&, double min, double max, double step, double def,
                std::function<juce::String (double)> text, std::function<void (slicelab::Slice&, float)> apply);
    void snapSelected();
    void showPage (int);

    SliceLabProcessor& proc;
    DataField tune { "Tune" }, fine { "Fine" }, level { "Level" }, pan { "Pan" }, velocity { "Velocity" },
              mute { "Mute group" },
              attack { "Attack" }, hold { "Hold" }, envDecay { "Decay" }, sustain { "Sustain" }, decay { "Release" },
              filter { "Filter" }, cutoff { "Cutoff" }, resonance { "Resonance" };
    SegmentedControl page { { "Sound", "Envelope", "Filter" } };
    juce::TextButton reverse { "Reverse" }, snap { "Snap 0X" };
    SegmentedControl trigger { { "One shot", "Note on" } };
    juce::String info;
    juce::Rectangle<int> infoArea;
};

/** PROCESS tab: destructive edits on the range, the selected slice or the whole sample.
    Row 1: one-click tools. Row 2: pick a tool from the list (like the MPC's process menu),
    set its values, then Apply. */
class ProcessPanel : public juce::Component
{
public:
    ProcessPanel (SliceLabProcessor&, WaveformView&);
    void resized() override;
    void visibilityChanged() override;
    bool cancelCrop();
    void paint (juce::Graphics&) override;
    StatusFn onStatus;

    enum Tool { stretchTool = 0, pitchTool, gainTool, bitsTool, monoTool, fadeTool, copyTool, slicesTool, numTools };

private:
    enum class Scope { selectedTarget, wholeSample };
    bool getTarget (int& a, int& b, Scope scope = Scope::selectedTarget);
    void run (const juce::String& name, std::function<void (slicelab::SampleData&, int, int)> op,
              bool clearsRange, Scope scope = Scope::selectedTarget);
    void toolChanged();
    void showCropControls (bool enabled);
    void startCrop();
    void applyCrop();
    void apply();

    SliceLabProcessor& proc;
    WaveformView& wave;
    SegmentedControl target { { "Range", "Slice", "Whole" } };
    juce::TextButton normalise { "Normalize" }, reverse { "Reverse" }, fadeIn { "Fade in" }, fadeOut { "Fade out" },
                     silence { "Silence" }, crop { "Crop" }, discard { "Discard" },
                     keepLength { "Keep length" }, applyButton { "Apply" };
    DataField tool { "Tool" }, length { "Length" }, semitones { "Pitch" }, gainDb { "Gain" }, bits { "Bits" },
              monoSource { "Channel" }, fadeDir { "Fade" }, fadeCurve { "Curve" };
    DataField cropIn { "In (seconds)" }, cropOut { "Out (seconds)" };
    juce::TextButton cropApply { "Apply crop" }, cropCancel { "Cancel" };
    juce::String hint;    juce::Rectangle<int> hintArea;
};
