#pragma once

#include "PluginProcessor.h"
#include "Widgets.h"

/** The strip under the waveform: the sample's original KEY and BPM (detected, editable),
    PITCH and TEMPO dials (12 o'clock = original), PRESERVE KEY, and what it plays as now
    (PLAYS IN / NEW BPM). */
class TuneStrip : public juce::Component
{
public:
    explicit TuneStrip (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    static juce::String bpmText (double bpm);

    SliceLabProcessor& proc;
    DataField key { "Key" }, bpm { "BPM" };
    Dial pitchDial, tempoDial;
    juce::TextButton preserve { "Preserve key" }, reset { "Reset" };

    juce::Rectangle<int> pitchText, tempoText, nowArea, dividerArea;
};
