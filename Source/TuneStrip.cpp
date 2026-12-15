#include "TuneStrip.h"
#include <cmath>

using namespace slicelab;

TuneStrip::TuneStrip (SliceLabProcessor& p) : proc (p)
{
    // original key: pick from the list if the detection got it wrong
    juce::StringArray keys { "-" };
    for (int minor = 0; minor < 2; ++minor)
        for (int t = 0; t < 12; ++t) keys.add (keyName (makeKey (t, minor == 1)));
    key.setChoices (keys);
    key.onChange = [this] { proc.setOriginalKey ((int) key.getValue() - 1); };
    addAndMakeVisible (key);

    // original BPM: double-click to type it if the detection got it wrong
    bpm.setRange (0.0, 400.0, 0.1);
    bpm.setDragScale (0.2);
    bpm.setWheelStep (1.0);
    bpm.textFromValue = [] (double v) { return v <= 0.0 ? juce::String ("-") : bpmText (v); };
    bpm.onChange = [this]
    {
        const double v = bpm.getValue();
        proc.setOriginalBpm (v < 20.0 ? 0.0 : v);
    };
    addAndMakeVisible (bpm);

    pitchDial.setRange (-SliceLabProcessor::kMaxSemitones, 0.0, SliceLabProcessor::kMaxSemitones, 1.0);
    pitchDial.setTooltip ("Pitch: turn right to go up, left to go down, up to 4 octaves each way.\n"
                          "Drag or scroll; Shift for fine control; double-click for 0.");
    pitchDial.onChange = [this] { proc.setSemitones ((int) std::lround (pitchDial.getValue())); repaint(); };
    addAndMakeVisible (pitchDial);

    tempoDial.setTooltip ("Tempo: turn right to speed up (up to 200%), left to slow down (down to 10%).\n"
                          "Drag or scroll; Shift for fine control; double-click for the original tempo.");
    tempoDial.onChange = [this] { proc.setTargetBpm (tempoDial.getValue()); repaint(); };
    addAndMakeVisible (tempoDial);

    for (auto* dial : { &pitchDial, &tempoDial })
    {
        dial->onGestureStart = [this] { proc.beginHistoryEdit(); };
        dial->onGestureEnd = [this] { proc.endHistoryEdit(); };
    }
    bpm.onGestureStart = [this] { proc.beginHistoryEdit(); };
    bpm.onGestureEnd = [this] { proc.endHistoryEdit(); };

    makePill (preserve, "On: tempo changes keep the key.\nOff: faster plays higher and slower plays lower, like a record.");
    preserve.onClick = [this] { proc.setPreserveKey (preserve.getToggleState()); repaint(); };
    addAndMakeVisible (preserve);

    reset.setTooltip ("Back to the original pitch and tempo");
    reset.onClick = [this] { proc.resetTune(); refresh(); };
    addAndMakeVisible (reset);

    refresh();
}

juce::String TuneStrip::bpmText (double v)
{
    const double r = std::round (v);
    return std::abs (v - r) < 0.05 ? juce::String ((int) r) : juce::String (v, 1);
}

void TuneStrip::refresh()
{
    const auto& t = proc.getTune();
    const bool hasAudio = proc.getData().hasAudio();
    const bool hasBpm = t.originalBpm > 0.0;

    key.setValue (t.originalKey + 1);
    if (! bpm.isDragging()) bpm.setValue (t.originalBpm);
    key.setEnabled (hasAudio);
    bpm.setEnabled (hasAudio);

    if (! pitchDial.isDragging()) pitchDial.setValue (t.semitones);
    pitchDial.setEnabled (hasAudio);

    if (hasBpm)
        tempoDial.setRange (proc.getMinTargetBpm(), t.originalBpm, proc.getMaxTargetBpm(), 1.0);
    else
        tempoDial.setRange (-1.0, 0.0, 1.0, 1.0);
    if (! tempoDial.isDragging()) tempoDial.setValue (hasBpm ? t.targetBpm : 0.0);
    tempoDial.setEnabled (hasAudio && hasBpm);
    tempoDial.setTooltip (hasBpm ? "Tempo: turn right to speed up (up to 200%), left to slow down (down to 10%).\n"
                                   "Drag or scroll; Shift for fine control; double-click for the original tempo."
                                 : "Set the sample's BPM first (double-click the BPM field to type it)");

    preserve.setToggleState (t.preserveKey, juce::dontSendNotification);
    preserve.setEnabled (hasAudio);
    reset.setEnabled (hasAudio && proc.isTuneActive());
    repaint();
}

void TuneStrip::resized()
{
    auto r = getLocalBounds().reduced (10, 4);

    auto originals = r.removeFromLeft (190);
    key.setBounds (originals.removeFromLeft (100));
    bpm.setBounds (originals);
    r.removeFromLeft (8);
    dividerArea = r.removeFromLeft (1);
    r.removeFromLeft (12);

    const int dialSize = juce::jmin (r.getHeight(), 88);   // (68 in the desktop layout)
    pitchDial.setBounds (r.removeFromLeft (dialSize).withSizeKeepingCentre (dialSize, dialSize));
    r.removeFromLeft (6);
    pitchText = r.removeFromLeft (80);
    r.removeFromLeft (12);
    tempoDial.setBounds (r.removeFromLeft (dialSize).withSizeKeepingCentre (dialSize, dialSize));
    r.removeFromLeft (6);
    tempoText = r.removeFromLeft (96);
    r.removeFromLeft (10);
    // (34 and 30 tall in the desktop layout's strip; taller in the touch layout's)
    preserve.setBounds (r.removeFromLeft (120).withSizeKeepingCentre (120, r.getHeight() / 2));

    reset.setBounds (r.removeFromRight (70).withSizeKeepingCentre (70, juce::roundToInt ((float) r.getHeight() * 0.44f)));
    r.removeFromRight (12);
    nowArea = r.removeFromRight (juce::jmin (130, r.getWidth()));
}

void TuneStrip::paint (juce::Graphics& g)
{
    g.setColour (theme::header);
    g.fillRect (getLocalBounds());
    g.setColour (theme::divider);
    g.drawHorizontalLine (0, 0.0f, (float) getWidth());
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    g.setColour (theme::outline);
    g.fillRect (dividerArea.reduced (0, 6));

    const auto& t = proc.getTune();
    const bool hasAudio = proc.getData().hasAudio();

    auto readout = [&] (juce::Rectangle<int> area, const juce::String& label, const juce::String& value,
                        const juce::String& hint, juce::Justification just, bool enabled)
    {
        auto a = area.withSizeKeepingCentre (area.getWidth(), 56);
        g.setFont (theme::font (12.5f));
        g.setColour (theme::textDim);
        g.drawText (label, a.removeFromTop (15), just);
        g.setFont (theme::font (21.0f));
        g.setColour (enabled ? theme::bright : theme::textDim);
        g.drawFittedText (value, a.removeFromTop (24), just, 1, 0.8f);
        g.setFont (theme::font (12.0f));
        g.setColour (theme::textDim);
        g.drawText (hint, a, just);
    };

    const int st = (int) std::lround (pitchDial.getValue());
    readout (pitchText, "PITCH", (st > 0 ? "+" : "") + juce::String (st) + " st", "-48 to +48",
             juce::Justification::centredLeft, hasAudio);

    const bool hasBpm = t.originalBpm > 0.0;
    readout (tempoText, "TEMPO", hasBpm ? bpmText (tempoDial.getValue()) + " BPM" : juce::String ("-"),
             hasBpm ? bpmText (proc.getMinTargetBpm()) + " to " + bpmText (proc.getMaxTargetBpm()) : juce::String ("set BPM first"),
             juce::Justification::centredLeft, hasAudio && hasBpm);

    // what it plays as now
    auto now = nowArea.withSizeKeepingCentre (nowArea.getWidth(), 66);
    g.setFont (theme::font (12.5f));
    g.setColour (theme::textDim);
    g.drawText ("PLAYS IN", now.removeFromTop (14), juce::Justification::centredRight);
    g.setFont (theme::font (19.0f));
    g.setColour (hasAudio ? theme::bright : theme::textDim);
    g.drawText (hasAudio ? keyName (proc.getCurrentKey()) : juce::String ("-"), now.removeFromTop (20), juce::Justification::centredRight);
    now.removeFromTop (2);
    g.setFont (theme::font (12.5f));
    g.setColour (proc.isRenderPending() ? theme::orange : theme::textDim);
    g.drawText (proc.isRenderPending() ? "NEW BPM  (UPDATING)" : "NEW BPM", now.removeFromTop (14), juce::Justification::centredRight);
    g.setFont (theme::font (19.0f));
    g.setColour (hasAudio ? theme::bright : theme::textDim);
    g.drawText (hasAudio && hasBpm ? bpmText (t.targetBpm) : juce::String ("-"), now.removeFromTop (20), juce::Justification::centredRight);
}
