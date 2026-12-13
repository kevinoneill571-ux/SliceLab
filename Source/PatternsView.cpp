#include "PatternsView.h"
#include <algorithm>

namespace
{
    constexpr int kRowHeight = 84;
    constexpr int kHeaderHeight = 54;
}

//==============================================================================
PatternsView::PatternsView (SliceLabProcessor& p) : proc (p)
{
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
}

juce::String PatternsView::partName (const seq::PatternPart& part) const
{
    switch (part.kind)
    {
        case seq::RowKind::drums: return "Drums";
        case seq::RowKind::bass:  return "Bass";
        case seq::RowKind::chops:
        {
            const auto n = proc.getProgramInfo (proc.getCurrentProgramIndex()).name;
            return (n.isNotEmpty() ? n : juce::String ("Chops")) + " (Edit page)";
        }
        case seq::RowKind::track:
        {
            const int t = proc.trackIndexForUid (part.trackUid);
            return t >= 0 ? proc.getTrack (t).name + " (Track " + juce::String (t + 1) + ")" : juce::String ("Removed track");
        }
    }
    return {};
}

juce::String PatternsView::signature() const
{
    // what the list shows: rebuilt only when this changes
    const auto& s = proc.getSequencer();
    juce::String sig;
    for (int i = 0; i < s.patternCount(); ++i)
    {
        const auto& pat = s.patterns[(size_t) i];
        const auto parts = seq::partsOf (pat);
        if (parts.empty()) continue;
        sig << i << ':' << pat.length << (s.patternInSong (i) ? "g" : "") << '[';
        for (const auto& pt : parts) sig << (int) pt.kind << '.' << pt.trackUid << '.' << pt.hits << ',';
        for (bool b : seq::stepsWithHits (pat)) sig << (b ? '1' : '0');
        sig << ']';
    }
    for (int t = 0; t < proc.getNumTracks(); ++t) sig << '|' << proc.getTrack (t).name;
    return sig;
}

void PatternsView::refresh()
{
    lastSignature = signature();
    const auto& s = proc.getSequencer();
    rows.clear();
    empty = 0;
    for (int i = 0; i < s.patternCount(); ++i)
    {
        const auto& pat = s.patterns[(size_t) i];
        const auto parts = seq::partsOf (pat);
        if (parts.empty()) { ++empty; continue; }
        auto row = std::make_unique<Row> (*this, i);
        for (const auto& pt : parts)
        {
            PartInfo info;
            info.part = pt;
            info.label = partName (pt) + juce::String::fromUTF8 (" \xc2\xb7 ")
                         + seq::barsText (pt.steps * seq::stepBeats (pat.stepSize) / seq::kBeatsPerBar);
            row->parts.push_back (info);
        }
        row->steps = seq::stepsWithHits (pat);
        row->length = juce::jlimit (1, seq::kMaxSteps, pat.length);
        row->stepSize = pat.stepSize;
        row->recorded = std::any_of (pat.lanes.begin(), pat.lanes.end(), [] (const seq::Lane& l) { return ! l.hits.empty(); });
        row->quantize.setEnabled (row->recorded);
        row->inSong = s.patternInSong (i);
        row->refreshSwing();
        list.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    lastCurrent = s.current.load();
    lastRec = s.recording.load();
    resized();
    repaint();
}

void PatternsView::tick()
{
    const auto& s = proc.getSequencer();
    if (signature() != lastSignature) { refresh(); return; }
    for (auto& row : rows) row->refreshSwing();   // changed on the Drums page, or by undo
    const double bpm = std::round (proc.getPlayingBpm() * 10.0) / 10.0;
    const bool running = s.isRunning(), host = s.isHostDriven();
    if (s.current.load() != lastCurrent || s.recording.load() != lastRec || bpm != lastBpm || s.getStep() != lastStep
        || s.getPausedPattern() != lastPaused || running != lastRunning || host != lastHost)
    {
        lastCurrent = s.current.load();
        lastRec = s.recording.load();
        lastBpm = bpm;
        lastStep = s.getStep();
        lastPaused = s.getPausedPattern();
        lastRunning = running;
        lastHost = host;
        for (auto& row : rows) { row->refreshTransport(); row->repaint(); }
    }
}

void PatternsView::paint (juce::Graphics& g)
{
    g.fillAll (theme::screen);
    auto head = getLocalBounds().removeFromTop (kHeaderHeight).reduced (16, 10);
    g.setColour (theme::text);
    g.setFont (theme::font (20.0f, true));
    const int n = (int) rows.size();
    g.drawText (n == 0 ? juce::String ("No patterns recorded yet")
                       : juce::String (n) + (n == 1 ? " pattern" : " patterns") + " recorded",
                head, juce::Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    g.drawText (juce::String (empty) + (empty == 1 ? " empty slot" : " empty slots"), head, juce::Justification::centredRight);

    if (n == 0)
    {
        g.setFont (theme::font (15.0f));
        g.drawFittedText ("Record one: on the Tracks, Drums or Sequencer page press Play, turn on Rec and play the pads.\n"
                          "Or click steps on the Drums and Sequencer pages.",
                          getLocalBounds().withTrimmedTop (kHeaderHeight).reduced (40), juce::Justification::centred, 3);
    }
}

void PatternsView::resized()
{
    viewport.setBounds (getLocalBounds().withTrimmedTop (kHeaderHeight));
    const int w = viewport.getWidth() - viewport.getScrollBarThickness();
    list.setSize (w, (int) rows.size() * kRowHeight);
    for (int i = 0; i < (int) rows.size(); ++i) rows[(size_t) i]->setBounds (0, i * kRowHeight, w, kRowHeight);
}

//==============================================================================
void PatternsView::openPattern (int pattern)
{
    if (! onOpenPart) return;
    const auto parts = seq::partsOf (proc.getSequencer().patterns[(size_t) pattern]);
    if (! parts.empty()) onOpenPart (pattern, parts.front());
}

void PatternsView::deletePatternNow (int pattern)
{
    proc.editSequencer ([pattern] (seq::Sequencer& s) { s.deletePattern (pattern); });
    if (onStatus) onStatus ("Pattern " + juce::String (pattern + 1) + " deleted", false);
    refresh();
}

void PatternsView::deletePartNow (int pattern, seq::RowKind kind, int trackUid)
{
    const auto name = partName ({ kind, trackUid, 0 });
    proc.editSequencer ([=] (seq::Sequencer& s) { s.deletePart (pattern, kind, trackUid); });
    if (onStatus) onStatus (name + " deleted from pattern " + juce::String (pattern + 1), false);
    refresh();
}

void PatternsView::quantizeNow (int pattern)
{
    const int division = proc.getSequencer().quantizeDivision.load();
    int moved = 0;
    proc.editSequencer ([&] (seq::Sequencer& s) { moved = s.quantizePattern (pattern, division); });
    if (onStatus)
        onStatus (moved == 0 ? "Pattern " + juce::String (pattern + 1) + " is already on the 1/" + juce::String (division) + " grid"
                             : "Pattern " + juce::String (pattern + 1) + ": " + juce::String (moved) + (moved == 1 ? " hit" : " hits")
                                   + " snapped to 1/" + juce::String (division),
                  false);
    refresh();
}

void PatternsView::moveStepNow (int pattern, int from, int to)
{
    bool moved = false;
    proc.editSequencer ([&] (seq::Sequencer& s) { moved = s.moveStep (pattern, from, to); });
    if (moved && onStatus)
        onStatus ("Pattern " + juce::String (pattern + 1) + ": moved the notes on step " + juce::String (from + 1)
                      + " to step " + juce::String (to + 1), false);
    refresh();
}

void PatternsView::setSwingNow (int pattern, int amount, int division)
{
    amount = juce::jlimit (seq::kSwingMin, seq::kSwingMax, amount);
    division = division == 8 ? 8 : 16;
    proc.editSequencer ([=] (seq::Sequencer& s)
    {
        if (pattern < 0 || pattern >= s.patternCount()) return;
        auto& p = s.patterns[(size_t) pattern];
        p.swing = amount;
        p.swingDivision = division;
    });
    for (auto& row : rows) if (row->pattern == pattern) { row->refreshSwing(); row->repaint(); }
}

void PatternsView::askDeletePattern (int pattern)
{
    if (! proc.getSequencer().patternInSong (pattern)) { deletePatternNow (pattern); return; }
    juce::Component::SafePointer<PatternsView> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete pattern " + juce::String (pattern + 1) + "?",
                                        "The Grid's song uses this pattern. Deleting it also removes its blocks from the song.",
                                        "Delete", "Cancel", this,
                                        juce::ModalCallbackFunction::create ([safe, pattern] (int r)
                                        {
                                            if (safe != nullptr && r == 1) safe->deletePatternNow (pattern);
                                        }));
}

//==============================================================================
PatternsView::Row::Row (PatternsView& o, int p) : owner (o), pattern (p)
{
    remove.setTooltip ("Clear the whole pattern");
    remove.onClick = [this]
    {
        // the row goes away once deleted: call through the owner
        auto& view = owner;
        const int pat = pattern;
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PatternsView> (&view), pat]
                                         { if (safe != nullptr) safe->askDeletePattern (pat); });
    };
    addAndMakeVisible (remove);
    quantize.setTooltip ("Snap this pattern's recorded hits to the Quantize grid set in the top bar "
                         "(next to Play). Undo brings the played timing back.");
    quantize.onClick = [this] { owner.quantizeNow (pattern); };
    addAndMakeVisible (quantize);
    swing.setRange (seq::kSwingMin, 50, seq::kSwingMax, 1);
    swing.setSweepFromMinimum (true);
    swing.setArcColour (theme::orange);
    swing.setTooltip ("Swing: on each pair of notes the second plays later, for a looser groove. 50% = straight, "
                      "66% = triplet shuffle. Notes on the beat never move. Plays here, on the Grid and in stems; "
                      "your recording isn't changed. Double-click for straight.");
    swing.onGestureStart = [this] { owner.proc.beginHistoryEdit(); };
    swing.onGestureEnd = [this] { owner.proc.endHistoryEdit(); };
    swing.onChange = [this]
    {
        owner.setSwingNow (pattern, juce::roundToInt (swing.getValue()), swingDivision.getSelected() == 0 ? 8 : 16);
    };
    addAndMakeVisible (swing);
    swingDivision.setTooltip ("Which notes swing: 1/16 swings the 16ths in between (hats, ghost notes), "
                              "1/8 swings the off-beat 8ths for a slower shuffle.");
    swingDivision.onChange = [this] (int i)
    {
        owner.setSwingNow (pattern, juce::roundToInt (swing.getValue()), i == 0 ? 8 : 16);
    };
    addAndMakeVisible (swingDivision);
    open.setTooltip ("Open this pattern on its instrument page.");
    open.onClick = [this] { owner.openPattern (pattern); };
    addAndMakeVisible (open);

    // audition: play / pause and stop this pattern on its own
    playPause.onClick = [this]
    {
        auto& s = owner.proc.getSequencerUnlocked();
        if (playing() == Playing::playing) s.auditionPause();
        else owner.proc.auditionPattern (pattern);
        owner.tick();
    };
    stop.setButtonText (juce::String::fromUTF8 ("\xe2\x96\xa0"));
    stop.setTooltip ("Stop, back to the start");
    stop.onClick = [this] { owner.proc.getSequencerUnlocked().auditionStop(); owner.tick(); };
    playPause.setColour (juce::TextButton::buttonOnColourId, theme::marker);
    playPause.setColour (juce::TextButton::textColourOnId, theme::markerText);
    addAndMakeVisible (playPause);
    addAndMakeVisible (stop);
    refreshTransport();
}

void PatternsView::Row::refreshSwing()
{
    const auto& s = owner.proc.getSequencer();
    if (pattern < 0 || pattern >= s.patternCount()) return;
    const auto& p = s.patterns[(size_t) pattern];
    const bool changed = juce::roundToInt (swing.getValue()) != p.swing || (swingDivision.getSelected() == 0) != (p.swingDivision == 8);
    if (! swing.isDragging()) swing.setValue (p.swing);
    swingDivision.setSelected (p.swingDivision == 8 ? 0 : 1);
    if (changed) repaint (swingText);
}

PatternsView::Row::Playing PatternsView::Row::playing() const
{
    const auto& s = owner.proc.getSequencer();
    if (s.getPausedPattern() == pattern) return Playing::paused;
    if (s.isInternalPlay() && s.isRunning() && ! s.isHostDriven() && (s.current.load() == pattern || s.isLayered (pattern))) return Playing::playing;
    return Playing::no;
}

void PatternsView::Row::refreshTransport()
{
    const auto& s = owner.proc.getSequencer();
    const auto p = playing();
    const bool live = s.isHostDriven() && s.isRunning();
    playPause.setButtonText (juce::String::fromUTF8 (p == Playing::playing ? "\xe2\x9d\x9a\xe2\x9d\x9a" : "\xe2\x96\xb6"));
    playPause.setToggleState (p == Playing::playing, juce::dontSendNotification);
    playPause.setTooltip (live ? "Live is playing: the sequencer follows Live. Stop Live to audition patterns here."
                               : p == Playing::playing ? "Pause (play carries on from here)"
                               : p == Playing::paused ? "Carry on from where it paused" : "Play this pattern. Other instruments can play alongside it.");
    playPause.setEnabled (! live);
    stop.setEnabled (! live && p != Playing::no);
}

void PatternsView::Row::resized()
{
    auto r = getLocalBounds().reduced (16, 0);
    auto right = r.removeFromRight (226);
    remove.setBounds (right.withLeft (right.getRight() - 80).withHeight (30).withY (10));
    quantize.setBounds (remove.getBounds().withWidth (84).translated (-90, 0));
    // play / pause and stop, in the bottom right corner
    auto tr = right.withHeight (26).withY (getHeight() - 26 - 10);
    stop.setBounds (tr.removeFromRight (36));
    tr.removeFromRight (6);
    playPause.setBounds (tr.removeFromRight (36));
    tr.removeFromRight (6);
    open.setBounds (tr.removeFromRight (84));

    // Swing: the knob, its value beside it and 1/8 | 1/16 under that
    auto sw = r.removeFromRight (150);
    swing.setBounds (sw.getX(), 12, 46, 46);
    swingText = { sw.getX() + 52, 8, 96, 36 };
    swingDivision.setBounds (sw.getX() + 52, 46, 88, 24);

    // part chips, laid out left to right in the middle column
    r.removeFromLeft (140);
    r.removeFromRight (12);
    int x = r.getX(), y = 12;
    const auto font = theme::font (13.0f);
    for (auto& pi : parts)
    {
        const int w = juce::GlyphArrangement::getStringWidthInt (font, pi.label) + 34;
        if (x + w > r.getRight() && x > r.getX()) { x = r.getX(); y += 26; }
        pi.chip = { x, y, juce::jmin (w, r.getWidth()), 22 };
        pi.cross = pi.chip.withTrimmedLeft (pi.chip.getWidth() - 22);
        x += w + 8;
    }
}

void PatternsView::Row::paint (juce::Graphics& g)
{
    const auto& s = owner.proc.getSequencer();
    const bool current = s.current.load() == pattern;
    auto r = getLocalBounds();
    g.setColour (current ? theme::header : theme::screen);
    g.fillRect (r);
    const auto state = playing();
    if (state != Playing::no)
    {
        g.setColour (theme::marker.withAlpha (state == Playing::playing ? 1.0f : 0.5f));
        g.drawRect (r.reduced (1), 1);
    }
    g.setColour (theme::divider);
    g.fillRect (r.removeFromTop (1));

    auto left = getLocalBounds().reduced (16, 0).removeFromLeft (140);
    g.setColour (theme::text);
    g.setFont (theme::font (16.0f, true));
    const auto name = "Pattern " + juce::String (pattern + 1);
    g.drawText (name, left.withHeight (40).withY (8), juce::Justification::centredLeft);
    if (state != Playing::no)
    {
        const int x = left.getX() + juce::GlyphArrangement::getStringWidthInt (theme::font (16.0f, true), name) + 8;
        g.setColour (theme::marker);
        g.setFont (theme::font (12.0f, true));
        g.drawText (juce::String::fromUTF8 (state == Playing::playing ? "\xe2\x96\xb6 PLAYING" : "\xe2\x9d\x9a\xe2\x9d\x9a PAUSED"),
                    juce::Rectangle<int> (x, 8, left.getRight() - x, 40), juce::Justification::centredLeft);
    }
    else if (current && s.recording.load())
    {
        // just after the name
        const int x = left.getX() + juce::GlyphArrangement::getStringWidthInt (theme::font (16.0f, true), name) + 8;
        g.setColour (theme::red);
        g.setFont (theme::font (12.0f, true));
        g.drawText (juce::String::fromUTF8 ("\xe2\x97\x8f REC"), juce::Rectangle<int> (x, 8, left.getRight() - x, 40),
                    juce::Justification::centredLeft);
    }
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.0f));
    // its length in bars, and how long that lasts at Live's tempo (or the app's own)
    const double beats = length * seq::stepBeats (stepSize);
    const double bpm = juce::jmax (1.0, owner.proc.getPlayingBpm());
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    g.drawText (seq::barsText (beats / seq::kBeatsPerBar) + dot + juce::String (beats * 60.0 / bpm, 1) + " s at "
                    + juce::String (juce::roundToInt (bpm)) + " BPM",
                left.withHeight (20).withY (36), juce::Justification::centredLeft);
    if (inSong) g.drawText ("On the Grid", left.withHeight (18).withY (54), juce::Justification::centredLeft);

    // the Swing knob's label and value
    {
        const int amount = juce::roundToInt (swing.getValue());
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.0f, true));
        g.drawText ("SWING", swingText.withHeight (14), juce::Justification::centredLeft);
        g.setColour (amount == 50 ? theme::textDim : theme::orange);
        g.setFont (theme::font (18.0f, true));
        g.drawText (amount == 50 ? juce::String ("Off") : juce::String (amount) + "%",
                    swingText.withTrimmedTop (14), juce::Justification::centredLeft);
    }

    // parts
    g.setFont (theme::font (13.0f));
    for (int i = 0; i < (int) parts.size(); ++i)
    {
        const auto& pi = parts[(size_t) i];
        g.setColour (theme::control);
        g.fillRect (pi.chip);
        g.setColour (theme::outline);
        g.drawRect (pi.chip);
        g.setColour (theme::textSoft);
        g.drawText (pi.label, pi.chip.withTrimmedLeft (8).withTrimmedRight (22), juce::Justification::centredLeft, true);
        g.setColour (hoverCross == i ? theme::red : theme::textDim);
        g.drawText (juce::String::fromUTF8 ("\xc3\x97"), pi.cross, juce::Justification::centred);
    }

    // the step strip, under the parts
    if (const auto st = strip(); st.shown)
    {
        const int group = st.group, n = st.cells, cell = st.cell, x0 = st.x0, top = st.top;
        // the playhead: the step playing, or where it paused
        int head = -1;
        if (state == Playing::playing && current && s.getStep() >= 0) head = (s.getStep() % length) / group;
        else if (state == Playing::paused && s.getPausedStep() >= 0) head = (s.getPausedStep() % length) / group;
        for (int c = 0; c < n; ++c)
        {
            bool on = false;
            for (int i = c * group; i < juce::jmin (length, (c + 1) * group) && i < (int) steps.size(); ++i) on = on || steps[(size_t) i];
            // dragging: the step being moved shows where it will land
            if (dragFrom >= 0 && c == dragFrom) on = dragTo == dragFrom;
            if (dragFrom >= 0 && c == dragTo) on = true;
            const juce::Rectangle<int> box (x0 + c * (cell + 2), top, cell, cell);
            g.setColour (on ? theme::wave : theme::control);
            g.fillRect (box);
            if (dragFrom >= 0 && c == dragTo)
            {
                g.setColour (theme::text);
                g.drawRect (box.expanded (1), 1);
            }
            else if (c == head)
            {
                g.setColour (theme::marker);
                g.drawRect (box.expanded (1), 1);
            }
        }
        // the beat numbers under the strip (bar.beat at 1/16), to see where a note sits
        if (group == 1 && cell >= 8 && top + cell + 12 <= getHeight())
        {
            g.setColour (theme::textDim);
            g.setFont (theme::font (10.0f));
            const int perBeat = juce::jmax (1, (int) std::lround (1.0 / seq::stepBeats (stepSize)));
            for (int c = 0; c < n; c += perBeat)
                g.drawText (juce::String (c / perBeat + 1), x0 + c * (cell + 2), top + cell + 1, cell * 2, 11,
                            juce::Justification::centredLeft);
        }
    }
}

PatternsView::Row::Strip PatternsView::Row::strip() const
{
    Strip st;
    if (parts.empty()) return st;
    st.top = parts.back().chip.getBottom() + 8;
    st.x0 = parts.front().chip.getX();
    // long patterns: one cell per 4 steps (a beat at 1/16), lit if any of them has a hit
    st.group = length > 64 ? 4 : 1;
    st.cells = (length + st.group - 1) / st.group;
    st.cell = juce::jlimit (3, 16, (swing.getX() - 12 - st.x0) / juce::jmax (1, st.cells) - 2);
    st.cell = juce::jmin (st.cell, getHeight() - st.top - 14);
    st.shown = st.cell >= 3;
    return st;
}

int PatternsView::Row::stepAt (juce::Point<int> p, bool clamp) const
{
    const auto st = strip();
    if (! st.shown) return -1;
    if (! clamp && (p.y < st.top - 3 || p.y > st.top + st.cell + 3)) return -1;
    const int c = (p.x - st.x0 + 1) / (st.cell + 2);
    if (! clamp && (p.x < st.x0 || c >= st.cells)) return -1;
    return juce::jlimit (0, st.cells - 1, c);
}

void PatternsView::Row::mouseDrag (const juce::MouseEvent& e)
{
    if (dragFrom < 0) return;
    const int to = stepAt (e.getPosition(), true);
    if (to != dragTo) { dragTo = to; repaint(); }
}

void PatternsView::Row::mouseUp (const juce::MouseEvent&)
{
    if (dragFrom < 0) return;
    const int from = dragFrom, to = dragTo, pat = pattern;
    dragFrom = dragTo = -1;
    repaint();
    if (to < 0 || to == from) return;
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PatternsView> (&owner), pat, from, to]
                                     { if (safe != nullptr) safe->moveStepNow (pat, from, to); });
}

void PatternsView::Row::mouseMove (const juce::MouseEvent& e)
{
    int h = -1;
    for (int i = 0; i < (int) parts.size(); ++i) if (parts[(size_t) i].cross.contains (e.getPosition())) h = i;
    if (h != hoverCross) { hoverCross = h; repaint(); }
    const int step = strip().group == 1 ? stepAt (e.getPosition(), false) : -1;
    const bool onNote = step >= 0 && step < (int) steps.size() && steps[(size_t) step];
    setMouseCursor (h >= 0 ? juce::MouseCursor::PointingHandCursor
                           : onNote ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
    setTooltip (onNote ? "Drag to move the notes on this step" : juce::String());
}

void PatternsView::Row::mouseExit (const juce::MouseEvent&)
{
    if (hoverCross >= 0) { hoverCross = -1; repaint(); }
}

void PatternsView::Row::mouseDown (const juce::MouseEvent& e)
{
    for (const auto& pi : parts)
        if (pi.cross.contains (e.getPosition()))
        {
            const auto part = pi.part;
            const int pat = pattern;
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PatternsView> (&owner), pat, part]
                                             { if (safe != nullptr) safe->deletePartNow (pat, part.kind, part.trackUid); });
            return;
        }
    // a lit step in the strip: drag it to move its notes (long patterns show 4 steps a cell: open them to move notes)
    if (strip().group == 1)
        if (const int step = stepAt (e.getPosition(), false); step >= 0 && step < (int) steps.size() && steps[(size_t) step])
        {
            dragFrom = dragTo = step;
            repaint();
        }
}
