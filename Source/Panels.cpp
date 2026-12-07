#include "Panels.h"
#include "SampleOps.h"
#include <cmath>

using namespace slicelab;

namespace
{
    constexpr int kMinSliceLen = 64;
    const ChopMode kSegmentModes[] = { ChopMode::manual, ChopMode::threshold, ChopMode::regions, ChopMode::bpm };
    const double kDivisions[] = { 4.0, 2.0, 1.0, 0.5, 0.25 };

    int segmentForMode (ChopMode m)
    {
        for (int i = 0; i < 4; ++i) if (kSegmentModes[i] == m) return i;
        return 1;
    }

    /** Lays out components left-to-right in a row, each with a relative width. */
    void layoutRow (juce::Rectangle<int> row, std::initializer_list<std::pair<juce::Component*, float>> items, int gap = 6)
    {
        float total = 0.0f;
        int visible = 0;
        for (auto& [c, w] : items) if (c == nullptr || c->isVisible()) { total += w; ++visible; }
        const float unit = (row.getWidth() - gap * (visible - 1)) / juce::jmax (1.0f, total);
        for (auto& [c, w] : items)
        {
            if (c != nullptr && ! c->isVisible()) continue;
            auto cellArea = row.removeFromLeft ((int) (unit * w));
            row.removeFromLeft (gap);
            if (c != nullptr) c->setBounds (cellArea);
        }
    }
}

//==============================================================================
// CHOP
//==============================================================================
ChopPanel::ChopPanel (SliceLabProcessor& p, WaveformView& w) : proc (p), wave (w)
{
    for (auto* f : { &start, &end, &cue })
    {
        f->setRange (0, 1, 1);
        f->textFromValue = [] (double v) { return juce::String ((juce::int64) v); };
        addAndMakeVisible (f);
    }

    start.onGestureStart = end.onGestureStart = [this]
    {
        proc.pushUndoSnapshot();
        gestureOriginal = proc.getData().slices;
        inGesture = true;
    };
    start.onGestureEnd = end.onGestureEnd = [this] { inGesture = false; };
    start.onChange = [this] { setBoundary (true, (int) start.getValue()); };
    end.onChange   = [this] { setBoundary (false, (int) end.getValue()); };
    cue.onChange   = [this] { wave.setCue ((int) cue.getValue()); };

    slice.onChange = [this] { proc.setSelectedSlice ((int) slice.getValue()); };
    addAndMakeVisible (slice);

    makePill (link, "Shared slice points move together (hold Alt while dragging to split them)");
    link.setToggleState (true, juce::dontSendNotification);
    link.onClick = [this] { wave.linkSlices = link.getToggleState(); };
    addAndMakeVisible (link);

    mode.onChange = [this] (int) { modeChanged(); };
    addAndMakeVisible (mode);

    sensitivity.setRange (0, 100, 1);
    minLength.setRange (10, 1000, 1);
    minLength.setDragScale (2.0);
    minLength.textFromValue = [] (double v) { return juce::String ((int) v) + " ms"; };
    regions.setRange (2, 128, 1);
    regions.setDragScale (0.25);
    bpm.setRange (40, 250, 0.01);
    bpm.setDragScale (0.1);
    bpm.setWheelStep (1.0);
    bpm.textFromValue = [] (double v) { return juce::String (v, 2); };
    division.setChoices ({ "1 Bar", "1/2", "1/4", "1/8", "1/16" });
    for (auto* f : { &sensitivity, &minLength, &regions, &bpm, &division })
    {
        f->onChange = [this] { storeSettings(); requestChop(); };
        addAndMakeVisible (f);
    }

    detect.setTooltip ("Guess the tempo, assuming the sample is a whole number of 4/4 bars");
    detect.onClick = [this]
    {
        const auto& d = proc.getData();
        if (d.hasAudio()) bpm.setValue (estimateLoopBpm (d.numSamples(), d.sampleRate), true);
    };
    addAndMakeVisible (detect);

    makePill (snap, "Snap slice points to zero crossings to avoid clicks");
    snap.onClick = [this] { wave.snapEnabled = snap.getToggleState(); storeSettings(); requestChop(); };
    addAndMakeVisible (snap);

    clear.setTooltip ("Back to one slice covering the whole sample");
    clear.onClick = [this]
    {
        if (! proc.getData().hasAudio()) return;
        stopTimer();
        proc.applyEdit ([] (SampleData& d) { d.slices = slicesFromBoundaries ({}, d.numSamples(), d.slices); }, true);
        proc.setSelectedSlice (0);
        if (onStatus) onStatus ("Slices cleared", false);
    };
    addAndMakeVisible (clear);

    loadSettings();
}

void ChopPanel::loadSettings()
{
    // the remembered settings (each library program has its own)
    const auto& cs = proc.chopSettings;
    mode.setSelected (segmentForMode (cs.mode));
    sensitivity.setValue (cs.sensitivity);
    minLength.setValue (cs.minSliceMs);
    regions.setValue (cs.regions);
    bpm.setValue (cs.bpm);
    int div = 2;
    for (int i = 0; i < 5; ++i) if (std::abs (kDivisions[i] - cs.beatsPerSlice) < 1e-6) div = i;
    division.setValue (div);
    snap.setToggleState (cs.snapToZero, juce::dontSendNotification);
    wave.snapEnabled = cs.snapToZero;

    modeChanged();
    stopTimer(); // don't re-chop just because the editor opened
    refresh();
}

ChopSettings ChopPanel::readSettings() const
{
    ChopSettings s;
    s.mode = kSegmentModes[juce::jlimit (0, 3, mode.getSelected())];
    s.sensitivity = (float) sensitivity.getValue();
    s.minSliceMs = (float) minLength.getValue();
    s.regions = (int) regions.getValue();
    s.bpm = bpm.getValue();
    s.beatsPerSlice = kDivisions[juce::jlimit (0, 4, (int) division.getValue())];
    s.snapToZero = snap.getToggleState();
    return s;
}

void ChopPanel::storeSettings()
{
    proc.chopSettings = readSettings();
}

void ChopPanel::modeChanged()
{
    const auto m = kSegmentModes[mode.getSelected()];
    sensitivity.setVisible (m == ChopMode::threshold);
    minLength.setVisible (m == ChopMode::threshold);
    regions.setVisible (m == ChopMode::regions);
    bpm.setVisible (m == ChopMode::bpm);
    division.setVisible (m == ChopMode::bpm);
    detect.setVisible (m == ChopMode::bpm);
    wave.setManualMode (m == ChopMode::manual);
    storeSettings();
    requestChop();
    resized();
}

void ChopPanel::requestChop()
{
    if (proc.getData().hasAudio() && kSegmentModes[mode.getSelected()] != ChopMode::manual)
        startTimer (180); // short debounce so dragging a value doesn't chop on every pixel
}

void ChopPanel::timerCallback()
{
    stopTimer();
    if (! proc.getData().hasAudio()) return;
    proc.chop (readSettings());
    if (onStatus) onStatus ("Chopped into " + juce::String (proc.getData().slices.size()) + " slices", false);
}

void ChopPanel::setBoundary (bool isStart, int v)
{
    const auto& d = proc.getData();
    const int i = proc.getSelectedSlice();
    if (i < 0 || i >= (int) d.slices.size()) return;

    auto sl = inGesture ? gestureOriginal : d.slices;
    auto& s = sl[(size_t) i];
    const int n = d.numSamples();
    if (wave.snapEnabled) v = nearestZeroCrossing (d.audio, v, 256);

    if (isStart)
    {
        const bool linked = wave.linkSlices && i > 0 && sl[(size_t) i - 1].end == s.start;
        const int lower = i > 0 ? sl[(size_t) i - 1].start + kMinSliceLen : 0;
        s.start = juce::jlimit (lower, juce::jmax (lower, s.end - kMinSliceLen), v);
        if (linked) sl[(size_t) i - 1].end = s.start;
    }
    else
    {
        const bool linked = wave.linkSlices && i + 1 < (int) sl.size() && sl[(size_t) i + 1].start == s.end;
        const int upper = linked ? sl[(size_t) i + 1].end - kMinSliceLen : n;
        s.end = juce::jlimit (s.start + kMinSliceLen, juce::jmax (s.start + kMinSliceLen, upper), v);
        if (linked) sl[(size_t) i + 1].start = s.end;
    }

    if (inGesture) proc.setSlicesLive (sl);
    else proc.applyEdit ([sl] (SampleData& dd) { dd.slices = sl; });
}

void ChopPanel::refresh()
{
    const auto& d = proc.getData();
    const int n = d.numSamples();
    const int i = proc.getSelectedSlice();
    const bool valid = d.hasAudio() && i >= 0 && i < (int) d.slices.size();

    for (auto* f : { &start, &end, &cue })
    {
        f->setRange (0, juce::jmax (1, n), 1);
        f->setDragScale (juce::jmax (1.0, n / 3000.0));
        f->setEnabled (d.hasAudio());
    }
    if (valid)
    {
        if (! start.isDragging()) start.setValue (d.slices[(size_t) i].start);
        if (! end.isDragging())   end.setValue (d.slices[(size_t) i].end);
    }
    cue.setValue (wave.getCue());

    if ((int) d.slices.size() != lastSliceCount)
    {
        lastSliceCount = (int) d.slices.size();
        juce::StringArray names;
        for (int k = 1; k <= juce::jmax (1, lastSliceCount); ++k) names.add (juce::String (k));
        slice.setChoices (names);
    }
    slice.setValue (juce::jmax (0, i));
    slice.setEnabled (d.hasAudio());
}

void ChopPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto row2 = r.reduced (0, 4);

    link.setBounds (row1.removeFromRight (86).reduced (0, 6));
    row1.removeFromRight (10);
    layoutRow (row1, { { &start, 1.0f }, { &end, 1.0f }, { &cue, 1.0f }, { &slice, 1.0f } }, 10);

    clear.setBounds (row2.removeFromRight (70).reduced (0, 6));
    row2.removeFromRight (6);
    snap.setBounds (row2.removeFromRight (80).reduced (0, 6));
    row2.removeFromRight (12);
    mode.setBounds (row2.removeFromLeft (juce::jmin (440, row2.getWidth() / 2)).reduced (0, 6));
    row2.removeFromLeft (14);
    layoutRow (row2, { { &sensitivity, 1.0f }, { &minLength, 1.0f }, { &regions, 1.0f },
                       { &bpm, 1.0f }, { &division, 1.0f }, { &detect, 0.7f } }, 8);
    if (detect.isVisible()) detect.setBounds (detect.getBounds().reduced (0, 6));
}

//==============================================================================
// PAD
//==============================================================================
SlicePanel::SlicePanel (SliceLabProcessor& p) : proc (p)
{
    auto signedText = [] (int decimals, juce::String suffix)
    {
        return [decimals, suffix] (double v) { return (v > 0 ? "+" : "") + juce::String (v, decimals) + suffix; };
    };

    setup (tune, -36, 36, 1, 0, signedText (0, " st"), [] (Slice& s, float v) { s.tuneSemis = v; });
    setup (fine, -100, 100, 1, 0, signedText (0, " ct"), [] (Slice& s, float v) { s.fineCents = v; });
    setup (level, -48, 12, 0.1, 0, signedText (1, " dB"), [] (Slice& s, float v) { s.gainDb = v; });
    setup (pan, -1, 1, 0.01, 0,
           [] (double v)
           {
               const int pct = (int) std::round (std::abs (v) * 100.0);
               return pct == 0 ? juce::String ("C") : juce::String (pct) + (v < 0 ? " L" : " R");
           },
           [] (Slice& s, float v) { s.pan = v; });
    setup (attack, 0, 2000, 1, 0, [] (double v) { return juce::String ((int) v) + " ms"; },
           [] (Slice& s, float v) { s.attackMs = v; });
    setup (decay, 0, 5000, 1, 30, [] (double v) { return juce::String ((int) v) + " ms"; },
           [] (Slice& s, float v) { s.decayMs = v; });
    attack.setDragScale (4.0);
    decay.setDragScale (8.0);
    pan.setDragScale (0.01);

    juce::StringArray groups { "Off" };
    for (int i = 1; i <= 16; ++i) groups.add (juce::String (i));
    mute.setChoices (groups);
    mute.onChange = [this]
    {
        const int g = (int) mute.getValue();
        proc.setSliceParams (proc.getSelectedSlice(), [g] (Slice& s) { s.muteGroup = g; });
    };
    addAndMakeVisible (mute);

    makePill (reverse, "Play this slice backwards");
    reverse.onClick = [this]
    {
        const bool on = reverse.getToggleState();
        proc.setSliceParams (proc.getSelectedSlice(), [on] (Slice& s) { s.reverse = on; });
    };
    addAndMakeVisible (reverse);

    trigger.onChange = [this] (int idx)
    {
        const auto m = idx == 1 ? TriggerMode::noteOn : TriggerMode::oneShot;
        proc.setSliceParams (proc.getSelectedSlice(), [m] (Slice& s) { s.mode = m; });
    };
    addAndMakeVisible (trigger);

    snap.setTooltip ("Move this slice's start and end to the nearest zero crossings");
    snap.onClick = [this] { snapSelected(); };
    addAndMakeVisible (snap);

    refresh();
}

void SlicePanel::setup (DataField& f, double min, double max, double step, double def,
                        std::function<juce::String (double)> text, std::function<void (Slice&, float)> apply)
{
    f.setRange (min, max, step);
    f.setValue (def);
    f.textFromValue = std::move (text);
    f.onChange = [this, &f, apply]
    {
        const float v = (float) f.getValue();
        proc.setSliceParams (proc.getSelectedSlice(), [apply, v] (Slice& s) { apply (s, v); });
    };
    addAndMakeVisible (f);
}

void SlicePanel::refresh()
{
    const auto& d = proc.getData();
    const int idx = proc.getSelectedSlice();
    const bool valid = d.hasAudio() && idx >= 0 && idx < (int) d.slices.size();
    for (auto* c : getChildren()) c->setEnabled (valid);

    if (! valid) { info = "Load a sample to edit its slices"; repaint(); return; }

    const auto& s = d.slices[(size_t) idx];
    const int note = proc.getRootNote() + idx;
    info = juce::String::formatted ("SLICE %d  -  PAD %c%02d  -  ", idx + 1, 'A' + idx / 16, idx % 16 + 1)
           + (note <= 127 ? juce::MidiMessage::getMidiNoteName (note, true, true, 3) : juce::String ("-"))
           + "  -  " + juce::String (s.length() / d.sampleRate * 1000.0, 1) + " ms";

    auto set = [] (DataField& f, double v) { if (! f.isDragging()) f.setValue (v); };
    set (tune, s.tuneSemis);
    set (fine, s.fineCents);
    set (level, s.gainDb);
    set (pan, s.pan);
    set (attack, s.attackMs);
    set (decay, s.decayMs);
    mute.setValue (s.muteGroup);
    reverse.setToggleState (s.reverse, juce::dontSendNotification);
    trigger.setSelected (s.mode == TriggerMode::noteOn ? 1 : 0);
    decay.setLabel (s.mode == TriggerMode::noteOn ? "Release" : "Decay");
    repaint();
}

void SlicePanel::snapSelected()
{
    const int idx = proc.getSelectedSlice();
    if (idx < 0 || idx >= (int) proc.getData().slices.size()) return;

    proc.applyEdit ([idx] (SampleData& data)
    {
        auto& sl = data.slices;
        auto& s = sl[(size_t) idx];
        const int oldStart = s.start, oldEnd = s.end;
        s.start = nearestZeroCrossing (data.audio, s.start, 1024);
        s.end = juce::jmax (s.start + 1, nearestZeroCrossing (data.audio, s.end, 1024));
        if (idx > 0 && sl[(size_t) idx - 1].end == oldStart) sl[(size_t) idx - 1].end = s.start;
        if (idx + 1 < (int) sl.size() && sl[(size_t) idx + 1].start == oldEnd) sl[(size_t) idx + 1].start = s.end;
        sanitiseSlices (sl, data.numSamples());
    });
}

void SlicePanel::paint (juce::Graphics& g)
{
    g.setFont (theme::font (14.0f, true));
    g.setColour (theme::textSoft);
    g.drawText (info, infoArea, juce::Justification::centredLeft, true);
}

void SlicePanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto row2 = r.reduced (0, 4);

    layoutRow (row1, { { &tune, 1.0f }, { &fine, 1.0f }, { &level, 1.0f }, { &pan, 1.0f },
                       { &attack, 1.0f }, { &decay, 1.0f } }, 10);

    infoArea = row2.removeFromLeft (juce::jmin (300, row2.getWidth() / 3)).withTrimmedLeft (8);
    row2.removeFromLeft (8);
    snap.setBounds (row2.removeFromRight (84).reduced (0, 6));
    row2.removeFromRight (12);
    mute.setBounds (row2.removeFromRight (120));
    row2.removeFromRight (12);
    reverse.setBounds (row2.removeFromLeft (84).reduced (0, 6));
    row2.removeFromLeft (12);
    trigger.setBounds (row2.removeFromLeft (juce::jmin (240, row2.getWidth())).reduced (0, 6));
}

//==============================================================================
// PROCESS
//==============================================================================
ProcessPanel::ProcessPanel (SliceLabProcessor& p, WaveformView& w) : proc (p), wave (w)
{
    target.setSelected (1);
    addAndMakeVisible (target);

    normalise.onClick = [this] { run ("Normalized", [] (SampleData& d, int a, int b) { ops::normalise (d, a, b); }, false); };
    reverse.onClick   = [this] { run ("Reversed",   [] (SampleData& d, int a, int b) { ops::reverse (d, a, b); }, false); };
    fadeIn.onClick    = [this] { run ("Faded in",   [] (SampleData& d, int a, int b) { ops::fadeIn (d, a, b); }, false); };
    fadeOut.onClick   = [this] { run ("Faded out",  [] (SampleData& d, int a, int b) { ops::fadeOut (d, a, b); }, false); };
    silence.onClick   = [this] { run ("Silenced",   [] (SampleData& d, int a, int b) { ops::silence (d, a, b); }, false); };
    crop.onClick      = [this] { run ("Cropped",    [] (SampleData& d, int a, int b) { ops::crop (d, a, b); }, true); };
    discard.onClick   = [this] { run ("Discarded",  [] (SampleData& d, int a, int b) { ops::discard (d, a, b); }, true); };
    crop.setTooltip ("Keep only the target and throw away the rest");
    discard.setTooltip ("Delete the target from the sample");

    length.setRange (25, 400, 1);
    length.setValue (100);
    length.textFromValue = [] (double v) { return juce::String ((int) v) + " %"; };
    stretch.setTooltip ("Time-stretch the target to this length, keeping its pitch");
    stretch.onClick = [this]
    {
        const double ratio = length.getValue() / 100.0;
        run ("Stretched", [ratio] (SampleData& d, int a, int b) { ops::timeStretch (d, a, b, ratio); }, true);
    };

    semitones.setRange (-24, 24, 0.1);
    semitones.setWheelStep (1.0);
    semitones.textFromValue = [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, 1) + " st"; };
    makePill (keepLength, "On: shift pitch and keep the length. Off: repitch like changing tape speed.");
    keepLength.setToggleState (true, juce::dontSendNotification);
    pitch.onClick = [this]
    {
        const double st = semitones.getValue();
        const bool keep = keepLength.getToggleState();
        run ("Pitched", [st, keep] (SampleData& d, int a, int b) { ops::pitchShift (d, a, b, st, keep); }, ! keep);
    };

    for (juce::Component* c : { (juce::Component*) &normalise, (juce::Component*) &reverse, (juce::Component*) &fadeIn,
                                (juce::Component*) &fadeOut, (juce::Component*) &silence, (juce::Component*) &crop,
                                (juce::Component*) &discard, (juce::Component*) &length, (juce::Component*) &stretch,
                                (juce::Component*) &semitones, (juce::Component*) &keepLength, (juce::Component*) &pitch })
        addAndMakeVisible (c);
}

bool ProcessPanel::getTarget (int& a, int& b)
{
    const auto& d = proc.getData();
    if (! d.hasAudio()) { if (onStatus) onStatus ("Load a sample first", true); return false; }

    switch (target.getSelected())
    {
        case 0:
            if (! wave.hasRange())
            { if (onStatus) onStatus ("Shift-drag on the waveform to select a range", true); return false; }
            a = wave.getRangeStart(); b = wave.getRangeEnd();
            return true;

        case 1:
        {
            const int i = proc.getSelectedSlice();
            if (i < 0 || i >= (int) d.slices.size()) { if (onStatus) onStatus ("No slice selected", true); return false; }
            a = d.slices[(size_t) i].start; b = d.slices[(size_t) i].end;
            return true;
        }

        default:
            a = 0; b = d.numSamples();
            return true;
    }
}

void ProcessPanel::run (const juce::String& name, std::function<void (SampleData&, int, int)> op, bool clearsRange)
{
    int a = 0, b = 0;
    if (! getTarget (a, b)) return;
    if (name == "Discarded" && b - a >= proc.getData().numSamples())
    { if (onStatus) onStatus ("You can't discard the whole sample", true); return; }

    juce::MouseCursor::showWaitCursor();
    proc.applyEdit ([&] (SampleData& d) { op (d, a, b); }, true);
    juce::MouseCursor::hideWaitCursor();

    if (clearsRange) wave.clearRange();
    if (onStatus) onStatus (name, false);
}

void ProcessPanel::paint (juce::Graphics& g)
{
    g.setFont (theme::font (13.0f));
    g.setColour (theme::textDim);
    g.drawFittedText ("Shift-drag the waveform to select a range", hintArea, juce::Justification::centredRight, 2);
}

void ProcessPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 8);
    auto row2 = r.reduced (0, 4);

    target.setBounds (row1.removeFromLeft (juce::jmin (260, row1.getWidth() / 3)));
    row1.removeFromLeft (14);
    layoutRow (row1, { { &normalise, 1.2f }, { &reverse, 1.0f }, { &fadeIn, 1.0f }, { &fadeOut, 1.0f },
                       { &silence, 1.0f }, { &crop, 0.8f }, { &discard, 1.0f } }, 6);

    length.setBounds (row2.removeFromLeft (130));
    stretch.setBounds (row2.removeFromLeft (80).reduced (0, 6));
    row2.removeFromLeft (24);
    semitones.setBounds (row2.removeFromLeft (130));
    keepLength.setBounds (row2.removeFromLeft (96).reduced (0, 6));
    row2.removeFromLeft (6);
    pitch.setBounds (row2.removeFromLeft (70).reduced (0, 6));
    row2.removeFromLeft (12);
    hintArea = row2;
}
