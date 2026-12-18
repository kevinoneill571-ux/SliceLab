#include "Panels.h"
#include "SampleOps.h"
#include <cmath>

using namespace slicelab;

namespace
{
    const ChopMode kSegmentModes[] = { ChopMode::regions, ChopMode::manual, ChopMode::threshold, ChopMode::bpm };
    const double kDivisions[] = { 4.0, 2.0, 1.0, 0.5, 0.25 };

    int segmentForMode (ChopMode m)
    {
        for (int i = 0; i < 4; ++i) if (kSegmentModes[i] == m) return i;
        return 0;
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
        proc.beginHistoryEdit();
        gestureOriginal = proc.getData().slices;
        inGesture = true;
    };
    start.onGestureEnd = end.onGestureEnd = [this] { inGesture = false; proc.endHistoryEdit(); };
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
    regions.setWheelStep (1.0);
    regions.setWheelNeedsClick (true);
    regions.setTooltip ("Number of equal slices. Click it, then scroll the mouse wheel to change it (or drag up and down, or double-click to type)");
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
    ChopSettings s = proc.chopSettings;   // keeps what this panel doesn't show (Pads cut)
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
    const auto settingsLock = proc.lockSettings();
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

    const auto sl = movedSliceBoundary (d, inGesture ? gestureOriginal : d.slices, i, isStart, v, wave.linkSlices, wave.snapEnabled);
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
// TRIM
//==============================================================================
TrimPanel::TrimPanel (SliceLabProcessor& p, WaveformView& w) : proc (p), wave (w)
{
    for (auto* f : { &start, &end, &loopPoint })
    {
        f->setRange (0, 1, 1);
        f->textFromValue = [] (double v) { return juce::String ((juce::int64) v); };
        addAndMakeVisible (f);
    }
    start.onGestureStart = end.onGestureStart = [this]
    {
        proc.beginHistoryEdit();
        gestureOriginal = proc.getData().slices;
        inGesture = true;
    };
    start.onGestureEnd = end.onGestureEnd = [this] { inGesture = false; proc.endHistoryEdit(); };
    start.onChange = [this] { setBoundary (true, (int) start.getValue()); };
    end.onChange   = [this] { setBoundary (false, (int) end.getValue()); };

    slice.onChange = [this]
    {
        proc.setSelectedSlice ((int) slice.getValue());
        wave.zoomToSlice (proc.getSelectedSlice());
    };
    addAndMakeVisible (slice);

    loopPoint.onChange = [this]
    {
        const int v = (int) loopPoint.getValue();
        edit ([v] (Slice& s) { s.loopOffset = juce::jlimit (0, juce::jmax (0, s.length() - 32), v - s.start); });
    };

    xfade.setRange (0, 500, 1);
    xfade.setDragScale (2.0);
    xfade.textFromValue = [] (double v) { return v <= 0.0 ? juce::String ("Off") : juce::String ((int) v) + " ms"; };
    xfade.onChange = [this] { const float v = (float) xfade.getValue(); edit ([v] (Slice& s) { s.xfadeMs = v; }); };
    addAndMakeVisible (xfade);

    loop.onChange = [this] (int m)
    {
        const auto& d = proc.getData();
        const int i = proc.getSelectedSlice();
        if (i < 0 || i >= (int) d.slices.size()) return;
        const bool wasOneShot = d.slices[(size_t) i].mode == TriggerMode::oneShot;
        edit ([m] (Slice& s)
        {
            s.loopMode = (LoopMode) m;
            if (m != 0) s.mode = TriggerMode::noteOn;   // a loop plays while the key is held
        });
        if (m != 0 && wasOneShot && onStatus)
            onStatus ("Slice set to Note on: the loop plays while you hold the key", false);
    };
    addAndMakeVisible (loop);

    curve.onChange = [this] (int c) { edit ([c] (Slice& s) { s.xfadeEqualPower = c == 1; }); };
    addAndMakeVisible (curve);

    refresh();
}

void TrimPanel::edit (const std::function<void (Slice&)>& fn)
{
    proc.setSliceParams (proc.getSelectedSlice(), fn);
}

void TrimPanel::setBoundary (bool isStart, int v)
{
    const auto& d = proc.getData();
    const int i = proc.getSelectedSlice();
    if (i < 0 || i >= (int) d.slices.size()) return;
    const auto sl = movedSliceBoundary (d, inGesture ? gestureOriginal : d.slices, i, isStart, v, wave.linkSlices, wave.snapEnabled);
    if (inGesture) proc.setSlicesLive (sl);
    else proc.applyEdit ([sl] (SampleData& dd) { dd.slices = sl; });
}

void TrimPanel::refresh()
{
    const auto& d = proc.getData();
    const int i = proc.getSelectedSlice();
    const bool valid = d.hasAudio() && i >= 0 && i < (int) d.slices.size();
    for (auto* c : getChildren()) c->setEnabled (valid);

    if ((int) d.slices.size() != lastSliceCount)
    {
        lastSliceCount = (int) d.slices.size();
        juce::StringArray names;
        for (int k = 1; k <= juce::jmax (1, lastSliceCount); ++k) names.add (juce::String (k));
        slice.setChoices (names);
    }
    if (! valid) { hint = "Load a sample to trim its slices"; repaint(); return; }

    const auto& s = d.slices[(size_t) i];
    slice.setValue (i);
    for (auto* f : { &start, &end })
    {
        f->setRange (0, juce::jmax (1, d.numSamples()), 1);
        f->setDragScale (juce::jmax (1.0, s.length() / 1500.0));
    }
    loopPoint.setRange (s.start, juce::jmax (s.start + 1, s.end - 1), 1);
    loopPoint.setDragScale (juce::jmax (1.0, s.length() / 1500.0));
    if (! start.isDragging()) start.setValue (s.start);
    if (! end.isDragging())   end.setValue (s.end);
    if (! loopPoint.isDragging()) loopPoint.setValue (s.start + juce::jlimit (0, s.length(), s.loopOffset));
    if (! xfade.isDragging()) xfade.setValue (s.xfadeMs);
    loop.setSelected ((int) s.loopMode);
    curve.setSelected (s.xfadeEqualPower ? 1 : 0);

    const bool loops = s.loops();
    loopPoint.setEnabled (loops);
    xfade.setEnabled (loops);
    curve.setEnabled (loops && s.xfadeMs > 0.0f);
    hint = loops ? "Drag the yellow L on the waveform to move the loop. It plays while the key is held."
                 : "Pick a loop mode to make this slice sustain while the key is held.";
    repaint();
}

void TrimPanel::paint (juce::Graphics& g)
{
    g.setFont (theme::font (13.0f));
    g.setColour (theme::textDim);
    g.drawFittedText (hint, hintArea, juce::Justification::centredRight, 2);
}

void TrimPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto row2 = r.reduced (0, 4);

    layoutRow (row1, { { &slice, 0.7f }, { &start, 1.0f }, { &end, 1.0f }, { &loopPoint, 1.0f }, { &xfade, 0.8f } }, 10);

    loop.setBounds (row2.removeFromLeft (juce::jmin (420, row2.getWidth() / 2)).reduced (0, 6));
    row2.removeFromLeft (14);
    curve.setBounds (row2.removeFromLeft (juce::jmin (230, row2.getWidth() / 2)).reduced (0, 6));
    row2.removeFromLeft (14);
    hintArea = row2;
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
    auto msText = [] (double v) { return v >= 1000.0 ? juce::String (v / 1000.0, 2) + " s" : juce::String ((int) v) + " ms"; };
    auto pctText = [] (double v) { return juce::String ((int) std::round (v * 100.0)) + " %"; };
    setup (velocity, 0, 1, 0.01, 1, pctText, [] (Slice& s, float v) { s.velToLevel = v; });
    setup (attack, 0, 2000, 1, 0, msText, [] (Slice& s, float v) { s.attackMs = v; });
    setup (hold, 0, 2000, 1, 0, msText, [] (Slice& s, float v) { s.holdMs = v; });
    setup (envDecay, 0, 5000, 1, 300, msText, [] (Slice& s, float v) { s.envDecayMs = v; });
    setup (sustain, 0, 1, 0.01, 1, pctText, [] (Slice& s, float v) { s.sustain = v; });
    setup (decay, 0, 5000, 1, 30, msText, [] (Slice& s, float v) { s.decayMs = v; });
    setup (cutoff, 0, 100, 0.1, 100,
           [] (double v)
           {
               const double hz = positionToCutoff (v);
               return hz >= 1000.0 ? juce::String (hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : juce::String ((int) hz) + " Hz";
           },
           [] (Slice& s, float v) { s.cutoffHz = (float) positionToCutoff (v); });
    setup (resonance, 0, 1, 0.01, 0, pctText, [] (Slice& s, float v) { s.resonance = v; });
    velocity.setDragScale (0.005);
    sustain.setDragScale (0.005);
    resonance.setDragScale (0.005);
    attack.setDragScale (4.0);
    hold.setDragScale (4.0);
    envDecay.setDragScale (8.0);
    decay.setDragScale (8.0);
    pan.setDragScale (0.01);
    cutoff.setDragScale (0.25);

    filter.setChoices ({ "Off", "Low pass", "High pass", "Band pass" });
    filter.onChange = [this]
    {
        const auto t = (FilterType) (int) filter.getValue();
        proc.setSliceParams (proc.getSelectedSlice(), [t] (Slice& s) { s.filter = t; });
        refresh();
    };
    addAndMakeVisible (filter);

    page.onChange = [this] (int p) { showPage (p); };
    addAndMakeVisible (page);

    velocity.valueFromText = sustain.valueFromText = resonance.valueFromText
        = [] (const juce::String& t) { return t.getDoubleValue() / 100.0; };
    cutoff.valueFromText = [] (const juce::String& t)
    {
        double hz = t.getDoubleValue();
        if (t.containsIgnoreCase ("k")) hz *= 1000.0;
        return cutoffToPosition (hz);
    };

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

    showPage (0);
    refresh();
}

double SlicePanel::positionToCutoff (double pos)
{
    return 20.0 * std::pow (1000.0, juce::jlimit (0.0, 100.0, pos) / 100.0);
}

double SlicePanel::cutoffToPosition (double hz)
{
    return juce::jlimit (0.0, 100.0, 100.0 * std::log (juce::jmax (20.0, hz) / 20.0) / std::log (1000.0));
}

void SlicePanel::showPage (int p)
{
    page.setSelected (p);
    for (auto* f : { &tune, &fine, &level, &pan, &velocity, &mute }) f->setVisible (p == 0);
    for (auto* f : { &attack, &hold, &envDecay, &sustain, &decay })  f->setVisible (p == 1);
    for (auto* f : { &filter, &cutoff, &resonance })                 f->setVisible (p == 2);
    resized();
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
    info = juce::String::formatted ("PAD %c%02d  -  ", 'A' + idx / 16, idx % 16 + 1)
           + (note <= 127 ? juce::MidiMessage::getMidiNoteName (note, true, true, 3) : juce::String ("-"))
           + "  -  " + juce::String (s.length() / d.sampleRate * 1000.0, 1) + " ms";

    auto set = [] (DataField& f, double v) { if (! f.isDragging()) f.setValue (v); };
    set (tune, s.tuneSemis);
    set (fine, s.fineCents);
    set (level, s.gainDb);
    set (pan, s.pan);
    set (velocity, s.velToLevel);
    set (attack, s.attackMs);
    set (hold, s.holdMs);
    set (envDecay, s.envDecayMs);
    set (sustain, s.sustain);
    set (decay, s.decayMs);
    set (cutoff, cutoffToPosition (s.cutoffHz));
    set (resonance, s.resonance);
    filter.setValue ((int) s.filter);
    cutoff.setEnabled (s.filter != FilterType::off);
    resonance.setEnabled (s.filter != FilterType::off);
    mute.setValue (s.muteGroup);
    reverse.setToggleState (s.reverse, juce::dontSendNotification);
    trigger.setSelected (s.mode == TriggerMode::noteOn ? 1 : 0);
    decay.setLabel (s.mode == TriggerMode::noteOn ? "Release" : "Fade out");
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
    g.drawText (info, infoArea, juce::Justification::centredRight, true);
}

void SlicePanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto row2 = r.reduced (0, 4);

    // the fields of the page on show (6 slots, so every page lines up the same way)
    layoutRow (row1, { { &tune, 1.0f }, { &fine, 1.0f }, { &level, 1.0f }, { &pan, 1.0f }, { &velocity, 1.0f }, { &mute, 1.0f },
                       { &attack, 1.0f }, { &hold, 1.0f }, { &envDecay, 1.0f }, { &sustain, 1.0f }, { &decay, 1.0f },
                       { &filter, 1.0f }, { &cutoff, 1.0f }, { &resonance, 1.0f } }, 10);
    if (page.getSelected() != 0)
    {
        // keep the same field width as the Sound page
        const int w = (row1.getWidth() - 50) / 6;
        int x = row1.getX();
        for (auto* f : { &attack, &hold, &envDecay, &sustain, &decay, &filter, &cutoff, &resonance })
            if (f->isVisible()) { f->setBounds (x, row1.getY(), w, row1.getHeight()); x += w + 10; }
    }

    page.setBounds (row2.removeFromLeft (juce::jmin (300, row2.getWidth() / 3)).reduced (0, 6));
    row2.removeFromLeft (14);
    snap.setBounds (row2.removeFromRight (84).reduced (0, 6));
    row2.removeFromRight (12);
    infoArea = row2.removeFromRight (juce::jmin (280, juce::jmax (0, row2.getWidth() - 340))).withTrimmedRight (4);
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
    target.setTooltip ("Choose the audio to process: a Shift-dragged range, the selected slice, or the whole sample.");
    addAndMakeVisible (target);

    normalise.onClick = [this]
    {
        run ("Normalized whole sample", [] (SampleData& d, int a, int b) { ops::normalise (d, a, b); },
             false, Scope::wholeSample);
    };
    normalise.setTooltip ("Normalize the whole sample to a peak of -0.3 dBFS");
    reverse.onClick   = [this] { run ("Reversed",   [] (SampleData& d, int a, int b) { ops::reverse (d, a, b); }, false); };
    fadeIn.onClick    = [this] { run ("Faded in",   [] (SampleData& d, int a, int b) { ops::fadeIn (d, a, b); }, false); };
    fadeOut.onClick   = [this] { run ("Faded out",  [] (SampleData& d, int a, int b) { ops::fadeOut (d, a, b); }, false); };
    silence.onClick   = [this] { run ("Silenced",   [] (SampleData& d, int a, int b) { ops::silence (d, a, b); }, false); };
    crop.onClick      = [this] { startCrop(); };
    discard.onClick   = [this] { run ("Discarded",  [] (SampleData& d, int a, int b) { ops::discard (d, a, b); }, true); };
    crop.setTooltip ("Trim the whole sample from either edge");
    discard.setTooltip ("Delete the target from the sample");

    tool.setChoices ({ "Time stretch", "Pitch shift", "Gain change", "Bit reduce", "Flip to mono",
                       "Fade shape", "Copy to new program", "Slices to programs" });
    tool.onChange = [this] { toolChanged(); };

    length.setRange (25, 400, 1);
    length.setValue (100);
    length.textFromValue = [] (double v) { return juce::String ((int) v) + " %"; };

    semitones.setRange (-24, 24, 0.1);
    semitones.setWheelStep (1.0);
    semitones.textFromValue = [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, 1) + " st"; };
    makePill (keepLength, "On: shift pitch and keep the length. Off: repitch like changing tape speed.");
    keepLength.setToggleState (true, juce::dontSendNotification);

    gainDb.setRange (-18, 18, 0.1);
    gainDb.setWheelStep (0.5);
    gainDb.textFromValue = [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, 1) + " dB"; };

    bits.setRange (1, 16, 1);
    bits.setValue (8);
    bits.setDragScale (0.1);
    bits.textFromValue = [] (double v) { return juce::String ((int) v) + " bit"; };

    monoSource.setChoices ({ "Left", "Right", "Both, mixed" });
    monoSource.setValue (0);
    fadeDir.setChoices ({ "Fade in", "Fade out" });
    fadeCurve.setChoices ({ "Linear", "Log", "Exp", "Sqrt", "Square", "Sine" });
    fadeCurve.setValue (5);

    applyButton.getProperties().set ("primary", true);
    applyButton.onClick = [this] { apply(); };

    for (juce::Component* c : { (juce::Component*) &normalise, (juce::Component*) &reverse, (juce::Component*) &fadeIn,
                                (juce::Component*) &fadeOut, (juce::Component*) &silence, (juce::Component*) &crop,
                                (juce::Component*) &discard, (juce::Component*) &tool, (juce::Component*) &applyButton })
        addAndMakeVisible (c);
    for (juce::Component* c : { (juce::Component*) &length, (juce::Component*) &semitones, (juce::Component*) &keepLength,
                                (juce::Component*) &gainDb, (juce::Component*) &bits, (juce::Component*) &monoSource,
                                (juce::Component*) &fadeDir, (juce::Component*) &fadeCurve })
        addChildComponent (c);
    addChildComponent (cropIn);
    addChildComponent (cropOut);
    addChildComponent (cropApply);
    addChildComponent (cropCancel);
    cropApply.getProperties().set ("primary", true);
    cropApply.onClick = [this] { applyCrop(); };
    cropCancel.onClick = [this] { cancelCrop(); };

    for (auto* edge : { &cropIn, &cropOut })
    {
        edge->setTooltip ("Double-click to enter a time in seconds");
        edge->textFromValue = [this] (double v) { return juce::String (v / proc.getData().sampleRate, 3); };
        edge->valueFromText = [this] (const juce::String& time) { return time.getDoubleValue() * proc.getData().sampleRate; };
    }
    cropIn.onChange = [this] { wave.setCropEdge (true, (int) cropIn.getValue()); };
    cropOut.onChange = [this] { wave.setCropEdge (false, (int) cropOut.getValue()); };
    wave.onCropChanged = [this]
    {
        if (! wave.isCropMode())
        {
            showCropControls (false);
            return;
        }

        const auto range = wave.getCropRange();
        cropIn.setValue (range.getStart());
        cropOut.setValue (range.getEnd());
        cropApply.setEnabled (range.getLength() < proc.getData().numSamples());
    };
    toolChanged();
}

void ProcessPanel::visibilityChanged()
{
    if (! isVisible()) cancelCrop();
}

void ProcessPanel::showCropControls (bool enabled)
{
    for (auto* child : getChildren())
        child->setVisible (! enabled);
    for (juce::Component* child : { (juce::Component*) &cropIn, (juce::Component*) &cropOut,
                                    (juce::Component*) &cropApply, (juce::Component*) &cropCancel })
        child->setVisible (enabled);

    if (! enabled) toolChanged();
    resized();
    repaint();
}

void ProcessPanel::startCrop()
{
    const auto& data = proc.getData();
    if (! data.hasAudio())
    {
        if (onStatus) onStatus ("Load a sample first", true);
        return;
    }

    for (auto* edge : { &cropIn, &cropOut })
    {
        edge->setRange (0, data.numSamples(), 1);
        edge->setWheelStep (data.sampleRate * 0.01);
    }
    wave.setCropMode (true);
    showCropControls (true);
}

bool ProcessPanel::cancelCrop()
{
    if (! wave.isCropMode()) return false;
    wave.setCropMode (false);
    return true;
}

void ProcessPanel::applyCrop()
{
    if (! wave.isCropMode() || ! cropApply.isEnabled()) return;
    const auto range = wave.getCropRange();
    cancelCrop();
    proc.applyEdit ([range] (SampleData& data) { ops::crop (data, range.getStart(), range.getEnd()); }, true);
    wave.clearRange();
    wave.setCue (0);
    wave.audioChanged();
    wave.zoomToFit();
    if (onStatus) onStatus ("Cropped", false);
}

void ProcessPanel::toolChanged()
{
    const int t = (int) tool.getValue();
    length.setVisible (t == stretchTool);
    semitones.setVisible (t == pitchTool);
    keepLength.setVisible (t == pitchTool);
    gainDb.setVisible (t == gainTool);
    bits.setVisible (t == bitsTool);
    monoSource.setVisible (t == monoTool);
    fadeDir.setVisible (t == fadeTool);
    fadeCurve.setVisible (t == fadeTool);

    static const char* hints[] = {
        "Change the length, keeping the pitch",
        "Change the pitch",
        "Turn the level up or down",
        "Lo-fi: fewer bits, more grit",
        "Copies one channel into a new mono program; the stereo original stays in your library",
        "Fade with the curve you pick",
        "The target becomes a new program (this one stays as it is)",
        "Every slice becomes its own program",
    };
    hint = hints[juce::jlimit (0, (int) numTools - 1, t)];
    resized();
    repaint();
}

void ProcessPanel::apply()
{
    switch ((int) tool.getValue())
    {
        case stretchTool:
        {
            const double ratio = length.getValue() / 100.0;
            run ("Stretched", [ratio] (SampleData& d, int a, int b) { ops::timeStretch (d, a, b, ratio); }, true);
            break;
        }
        case pitchTool:
        {
            const double st = semitones.getValue();
            const bool keep = keepLength.getToggleState();
            run ("Pitched", [st, keep] (SampleData& d, int a, int b) { ops::pitchShift (d, a, b, st, keep); }, ! keep);
            break;
        }
        case gainTool:
        {
            const float db = (float) gainDb.getValue();
            run ("Gain changed", [db] (SampleData& d, int a, int b) { ops::gain (d, a, b, db); }, false);
            break;
        }
        case bitsTool:
        {
            const int nb = (int) bits.getValue();
            run ("Bit reduced", [nb] (SampleData& d, int a, int b) { ops::bitReduce (d, a, b, nb); }, false);
            break;
        }
        case monoTool:
        {
            // always the whole sample: a new program made from part of it would be confusing
            if (! proc.getData().hasAudio()) { if (onStatus) onStatus ("Load a sample first", true); return; }
            if (proc.getData().audio.getNumChannels() < 2) { if (onStatus) onStatus ("The sample is already mono", true); return; }
            const int idx = proc.monoToNewProgram ((int) monoSource.getValue());
            if (onStatus)
            {
                if (idx < 0) onStatus ("Couldn't make a new program (is the library full?)", true);
                else onStatus ("Flipped to mono as program " + juce::String (idx + 1), false);
            }
            break;
        }
        case fadeTool:
        {
            const auto c = (ops::FadeCurve) (int) fadeCurve.getValue();
            if ((int) fadeDir.getValue() == 0)
                run ("Faded in", [c] (SampleData& d, int a, int b) { ops::fadeIn (d, a, b, c); }, false);
            else
                run ("Faded out", [c] (SampleData& d, int a, int b) { ops::fadeOut (d, a, b, c); }, false);
            break;
        }
        case copyTool:
        {
            int a = 0, b = 0;
            if (! getTarget (a, b)) return;
            const int idx = proc.extractToNewProgram (a, b);
            if (onStatus)
            {
                if (idx < 0) onStatus ("Couldn't make a new program (is the library full?)", true);
                else onStatus ("Copied to program " + juce::String (idx + 1), false);
            }
            break;
        }
        case slicesTool:
        {
            if (! proc.getData().hasAudio()) { if (onStatus) onStatus ("Load a sample first", true); return; }
            juce::MouseCursor::showWaitCursor();
            const int n = proc.slicesToPrograms();
            juce::MouseCursor::hideWaitCursor();
            if (onStatus)
            {
                if (n == 0) onStatus ("Couldn't make new programs (is the library full?)", true);
                else onStatus (juce::String (n) + (n == 1 ? " new program" : " new programs") + ", one per slice", false);
            }
            break;
        }
        default: break;
    }
}

bool ProcessPanel::getTarget (int& a, int& b, Scope scope)
{
    const auto& d = proc.getData();
    if (! d.hasAudio()) { if (onStatus) onStatus ("Load a sample first", true); return false; }

    if (scope == Scope::wholeSample)
    {
        a = 0;
        b = d.numSamples();
        return true;
    }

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

void ProcessPanel::run (const juce::String& name, std::function<void (SampleData&, int, int)> op,
                        bool clearsRange, Scope scope)
{
    int a = 0, b = 0;
    if (! getTarget (a, b, scope)) return;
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
    if (wave.isCropMode())
    {
        g.drawFittedText ("Drag the gold In and Out markers, or double-click a time to type it. Apply crop keeps the audio between them.",
                          hintArea, juce::Justification::centredLeft, 2);
        return;
    }
    g.drawFittedText ((int) tool.getValue() == monoTool ? hint + ". Works on the whole sample." : hint + ".  Range: shift-drag the waveform.", hintArea, juce::Justification::centredRight, 2);
}

void ProcessPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    if (wave.isCropMode())
    {
        auto controls = r.removeFromTop (r.getHeight() / 2);
        cropIn.setBounds (controls.removeFromLeft (126));
        controls.removeFromLeft (10);
        cropOut.setBounds (controls.removeFromLeft (126));
        controls.removeFromLeft (14);
        cropApply.setBounds (controls.removeFromLeft (112).reduced (0, 6));
        controls.removeFromLeft (8);
        cropCancel.setBounds (controls.removeFromLeft (84).reduced (0, 6));
        hintArea = r;
        return;
    }

    auto row1 = r.removeFromTop (r.getHeight() / 2).reduced (0, 8);
    auto row2 = r.reduced (0, 4);

    target.setBounds (row1.removeFromLeft (juce::jmin (260, row1.getWidth() / 3)));
    row1.removeFromLeft (14);
    layoutRow (row1, { { &normalise, 1.2f }, { &reverse, 1.0f }, { &fadeIn, 1.0f }, { &fadeOut, 1.0f },
                       { &silence, 1.0f }, { &crop, 0.8f }, { &discard, 1.0f } }, 6);

    tool.setBounds (row2.removeFromLeft (220));
    row2.removeFromLeft (10);
    for (juce::Component* c : { (juce::Component*) &length, (juce::Component*) &semitones, (juce::Component*) &gainDb,
                                (juce::Component*) &bits, (juce::Component*) &monoSource, (juce::Component*) &fadeDir,
                                (juce::Component*) &fadeCurve })
        if (c->isVisible()) { c->setBounds (row2.removeFromLeft (130)); row2.removeFromLeft (10); }
    if (keepLength.isVisible()) { keepLength.setBounds (row2.removeFromLeft (100).reduced (0, 6)); row2.removeFromLeft (10); }
    applyButton.setBounds (row2.removeFromLeft (90).reduced (0, 6));
    row2.removeFromLeft (12);
    hintArea = row2;
}
