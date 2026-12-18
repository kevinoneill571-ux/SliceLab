#include "DrumView.h"

using seq_ui::EditMode;

//==============================================================================
int seq_ui::findDrumLane (const seq::Pattern& p, int voice)
{
    for (int i = 0; i < (int) p.lanes.size(); ++i)
        if (p.lanes[(size_t) i].kind == seq::LaneKind::drum && p.lanes[(size_t) i].index == voice) return i;
    return -1;
}

int seq_ui::findAccentLane (const seq::Pattern& p)
{
    for (int i = 0; i < (int) p.lanes.size(); ++i)
        if (p.lanes[(size_t) i].kind == seq::LaneKind::accent) return i;
    return -1;
}

juce::String seq_ui::padName (int pad)
{
    return juce::String::charToString ((juce::juce_wchar) ('A' + pad / 16)) + juce::String (pad % 16 + 1).paddedLeft ('0', 2);
}

juce::String seq_ui::laneName (const SliceLabProcessor& p, const seq::Lane& l)
{
    switch (l.kind)
    {
        case seq::LaneKind::accent: return "Accent";
        case seq::LaneKind::drum:   return p.drumVoiceName (l.index);
        case seq::LaneKind::chop:   return "Chop " + juce::String (l.index + 1);
        case seq::LaneKind::bass:   return "Bass";
        case seq::LaneKind::trackPad:
        {
            const int t = p.trackIndexForUid (l.trackUid);
            if (t < 0) return "(track removed)";
            return p.getTrack (t).name + juce::String::fromUTF8 (" \xc2\xb7 ") + padName (l.index);
        }
    }
    return {};
}

juce::String seq_ui::noteName (int n)
{
    static const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[((n % 12) + 12) % 12]) + juce::String (n / 12 - 2);   // as Live names them: 36 = C1
}

namespace
{
    /** Applies one click (or one cell of a drag) to a step. */
    void applyStepEdit (seq::Pattern& pat, int laneIndex, int step, EditMode mode, bool paintOn)
    {
        if (mode == EditMode::accent)
        {
            int a = seq_ui::findAccentLane (pat);
            if (a < 0)
            {
                seq::Lane l;
                l.kind = seq::LaneKind::accent;
                pat.lanes.insert (pat.lanes.begin(), l);
                a = 0;
            }
            pat.lanes[(size_t) a].steps[(size_t) step].on = paintOn;
            return;
        }
        if (laneIndex < 0 || laneIndex >= (int) pat.lanes.size()) return;
        auto& lane = pat.lanes[(size_t) laneIndex];
        auto& st = lane.steps[(size_t) step];
        if (lane.kind == seq::LaneKind::bass)
        {
            // bass: a new note takes the pitch of the note before it; Repeat sets its length
            if (! st.on && (paintOn || mode == EditMode::repeat))
            {
                st.note = 36;
                for (int i = step; --i >= 0;)
                    if (lane.steps[(size_t) i].on) { st.note = lane.steps[(size_t) i].note; break; }
                st.ties = 1;
            }
            if (mode == EditMode::repeat)
            {
                st.ties = (uint8_t) (st.on ? (st.ties >= seq::kMaxTies ? 1 : st.ties * 2) : 1);
                st.on = true;
                for (auto& hit : lane.hitsAt (step)) hit.holdBeats = 0.0;
                return;
            }
        }
        switch (mode)
        {
            case EditMode::steps:
                st.on = paintOn;
                if (! paintOn) std::erase_if (lane.hits, [step] (const auto& hit) { return hit.step == step; });
                break;
            case EditMode::prob:   st.prob = ! st.prob; st.on = st.on || st.prob; break;
            case EditMode::flam:   st.flam = ! st.flam; st.on = st.on || st.flam; break;
            case EditMode::repeat: st.repeat = (uint8_t) (st.repeat >= 8 ? 1 : st.repeat * 2); st.on = true; break;
            case EditMode::rand:   if (lane.kind != seq::LaneKind::bass) { st.rand = ! st.rand; st.on = st.on || st.rand; } break;
            default: break;
        }
    }

    /** Bass page: a recorded note (played timing and length) becomes a plain note on its step: the
        first note played there, held for as many steps as it was. */
    void putOnGrid (seq::Lane& lane, int step, int stepSize)
    {
        const auto hits = lane.hitsAt (step);
        if (hits.empty()) return;
        auto& st = lane.steps[(size_t) step];
        st.note = hits.front().note;
        if (hits.front().holdBeats > 0.0)
            st.ties = (uint8_t) juce::jlimit (1, seq::kMaxTies, juce::roundToInt (hits.front().holdBeats / seq::stepBeats (stepSize)));
        std::erase_if (lane.hits, [step] (const auto& hit) { return hit.step == step; });
    }

    void styleSmall (juce::TextButton& b, juce::Colour on)
    {
        b.setClickingTogglesState (false);
        b.setColour (juce::TextButton::buttonOnColourId, on);
        b.setColour (juce::TextButton::textColourOnId, theme::paleText);
    }

    void layoutPages (std::array<juce::TextButton, 4>& pages, juce::Rectangle<int> r)
    {
        const int w = r.getWidth() / 4;
        for (auto& p : pages) p.setBounds (r.removeFromLeft (w).reduced (2, 0));
    }

    /** Up to 64 steps: four page buttons, each on or off (the pages on show stacked). Longer patterns
        (up to 16 bars): ◀ [Bar 5 of 16] ▶, one page at a time, the middle two buttons' room taken by the label. */
    void refreshPages (std::array<juce::TextButton, 4>& pages, const std::vector<int>& shown, int length, int stepSize,
                       bool extends = false)   // the Bass page: a page past the end lengthens the pattern to it
    {
        const int numPages = (juce::jmax (1, length) + 15) / 16;
        const bool pager = numPages > 4;
        const int page = shown.empty() ? 0 : shown.front();
        static const char* names[] { "1-16", "17-32", "33-48", "49-64" };
        auto& mid = pages[1];
        const int slot = pages[0].getWidth();
        mid.setBounds (mid.getX(), mid.getY(), pager ? pages[2].getRight() - mid.getX() : slot, mid.getHeight());
        pages[2].setVisible (! pager);
        if (! pager)
        {
            for (int i = 0; i < 4; ++i)
            {
                pages[(size_t) i].setButtonText (names[i]);
                pages[(size_t) i].setEnabled (extends || i * 16 < length);
                pages[(size_t) i].setToggleState (std::find (shown.begin(), shown.end(), i) != shown.end(), juce::dontSendNotification);
                pages[(size_t) i].setTooltip (i * 16 >= length ? "Make the pattern " + juce::String ((i + 1) * 16) + " steps long and show steps " + names[i]
                                                               : "Show or hide steps " + juce::String (names[i])
                                                                 + ". With several on, they stack, one row of 16 each.");
            }
            return;
        }
        for (auto& b : pages) b.setTooltip ({});
        pages[0].setButtonText (juce::String::fromUTF8 ("\xe2\x97\x80"));
        pages[3].setButtonText (juce::String::fromUTF8 ("\xe2\x96\xb6"));
        pages[0].setEnabled (page > 0);
        pages[3].setEnabled (page < numPages - 1);
        for (auto* b : { &pages[0], &pages[3] }) b->setToggleState (false, juce::dontSendNotification);
        mid.setEnabled (true);
        mid.setToggleState (true, juce::dontSendNotification);
        mid.setButtonText (stepSize == seq::sixteenth ? "Bar " + juce::String (page + 1) + " of " + juce::String (numPages)
                                                      : juce::String (page * 16 + 1) + "-" + juce::String (juce::jmin (length, page * 16 + 16))
                                                          + " of " + juce::String (length));
    }

    /** Keeps the pages shown within the pattern: none past its end, one only in pager mode, never none. */
    void clampPages (std::vector<int>& shown, int length)
    {
        const int numPages = (juce::jmax (1, length) + 15) / 16;
        shown.erase (std::remove_if (shown.begin(), shown.end(), [numPages] (int p) { return p < 0 || p >= numPages; }), shown.end());
        if (shown.empty()) shown.push_back (0);
        if (numPages > 4 && shown.size() > 1) shown.resize (1);
        std::sort (shown.begin(), shown.end());
    }

    /** Clicking page button `i`: up to 64 steps it turns that page on or off (the last one on stays on);
        longer patterns step one page back or on. */
    void clickPage (std::vector<int>& shown, int i, int length)
    {
        const int numPages = (juce::jmax (1, length) + 15) / 16;
        if (numPages <= 4)
        {
            const auto it = std::find (shown.begin(), shown.end(), i);
            if (it == shown.end()) shown.push_back (i);
            else if (shown.size() > 1) shown.erase (it);
        }
        else
        {
            const int page = shown.empty() ? 0 : shown.front();
            shown = { i == 0 ? juce::jmax (0, page - 1) : i == 3 ? juce::jmin (numPages - 1, page + 1) : page };
        }
        clampPages (shown, length);
    }
}

//==============================================================================
SeqTransport::SeqTransport (SliceLabProcessor& p) : proc (p)
{
    prev.setTooltip ("Previous pattern (Left arrow key)");
    next.setTooltip ("Next pattern (Right arrow key)");
    prev.onClick = [this] { stepPattern (-1); };
    next.onClick = [this] { stepPattern (1); };
    patternBox.setTooltip ("The pattern playing and on screen (16 of them). Click to copy or clear it.");
    patternBox.onClick = [this] { if (workMode()) showWorkMenu(); else showPatternMenu(); };
    play.setTooltip ("Runs the sequencer when Live is stopped, at Live's tempo.\n"
                     "When Live plays, the sequencer follows Live's song position by itself.");
    play.setColour (juce::TextButton::buttonOnColourId, theme::marker);
    play.setColour (juce::TextButton::textColourOnId, theme::markerText);
    play.onClick = [this]
    {
        auto& s = proc.getSequencerUnlocked();
        if (workMode() && s.toolbarTarget() == seq::Sequencer::toolbarGrid && s.isRunning())
            s.setInternalPlay (false);   // playing along with the Grid: Stop stops it all
        else
            s.setInternalPlay (s.toolbarTarget() != 0 || ! s.isInternalPlay());
        refresh();
    };
    for (auto* b : { &prev, &next, &patternBox, &play }) addAndMakeVisible (b);
    overdub.setTooltip ("Overdub: record on top of the pattern you're on as it loops, until you click again "
                        "(Shift+Rec does the same). Rec, by itself, records a new pattern.");
    overdub.setColour (juce::TextButton::buttonOnColourId, theme::marker);
    overdub.setColour (juce::TextButton::textColourOnId, theme::markerText);
    overdub.onClick = [this] { if (onOverdub) onOverdub(); };
    addChildComponent (overdub);
    refresh();
}

std::vector<int> SeqTransport::ownPatterns() const
{
    const auto& s = proc.getSequencer();
    const bool tracks = tracksWork(), bass = ! tracks && bassWork();
    const int uid = s.trackWorkUid.load(), machine = s.drumWorkMachine.load();
    std::vector<int> own;
    for (int i = 0; i < s.patternCount(); ++i)
    {
        const auto& p = s.patterns[(size_t) i];
        const auto parts = seq::partsOf (p);
        if (std::any_of (parts.begin(), parts.end(), [&] (const seq::PatternPart& part)
                         {
                             if (tracks) return part.kind == seq::RowKind::track && part.trackUid == uid;
                             if (bass) return part.kind == seq::RowKind::bass;
                             return part.kind == seq::RowKind::drums && seq::drumMachineOf (p) == machine;
                         }))
            own.push_back (i);
    }
    return own;
}

void SeqTransport::openOwn (int pattern)
{
    if (tracksWork()) proc.loadTrackWork (pattern);
    else if (bassWork()) proc.loadBassWork (pattern);
    else proc.loadDrumWork (pattern);
}

void SeqTransport::stepPattern (int delta)
{
    if (boundWork())
    {
        // Drums, Tracks and Bass: through this instrument's patterns; past the last, a new one
        const auto own = ownPatterns();
        const int from = workFrom();
        const auto at = std::find (own.begin(), own.end(), from);
        const SliceLabProcessor::HistoryEdit history (proc);
        if (at == own.end())
        {
            if (delta < 0 && ! own.empty()) openOwn (own.back());
        }
        else if (delta < 0 && at != own.begin())
        {
            openOwn (*(at - 1));
        }
        else if (delta > 0)
        {
            if (at + 1 != own.end()) openOwn (*(at + 1));
            else proc.startNewWorkPattern();
        }
        refresh();
        return;
    }
    // the Seq page: through the patterns of the instrument on screen (all of them for an empty one)
    const int current = proc.getSequencer().current.load();
    int nextPattern = proc.getSequencer().patternIndex (current + delta);
    if (const auto same = samePatterns(); ! same.empty())
    {
        const auto at = std::find (same.begin(), same.end(), current);
        nextPattern = current;
        if (at != same.end())
        {
            if (delta < 0 && at != same.begin()) nextPattern = *(at - 1);
            if (delta > 0 && at + 1 != same.end()) nextPattern = *(at + 1);
        }
    }
    if (nextPattern != current) proc.openPattern (nextPattern);
    refresh();
}

namespace
{
    // who a pattern belongs to: its instrument, and for drums its machine
    struct Owner
    {
        seq::RowKind kind = seq::RowKind::drums;
        int uid = 0, machine = 0;
        bool operator== (const Owner&) const noexcept = default;
    };
    std::optional<Owner> ownerOf (const seq::Pattern& p)
    {
        const auto parts = seq::partsOf (p);
        if (parts.empty()) return {};
        const auto& part = parts.front();
        return Owner { part.kind, part.kind == seq::RowKind::track ? part.trackUid : 0,
                       part.kind == seq::RowKind::drums ? seq::drumMachineOf (p) : 0 };
    }
}

std::vector<int> SeqTransport::samePatterns() const
{
    const auto& s = proc.getSequencer();
    const auto mine = ownerOf (s.patterns[(size_t) s.patternIndex (s.current.load())]);
    std::vector<int> same;
    if (! mine) return same;
    for (int i = 0; i < s.patternCount(); ++i)
        if (ownerOf (s.patterns[(size_t) i]) == mine) same.push_back (i);
    return same;
}

juce::String SeqTransport::instrumentName (int pattern) const
{
    const auto& s = proc.getSequencer();
    if (pattern < 0 || pattern >= s.patternCount()) return {};
    const auto owner = ownerOf (s.patterns[(size_t) pattern]);
    if (! owner) return {};
    switch (owner->kind)
    {
        case seq::RowKind::drums: return owner->machine == 1 ? "Drums Hybrid" : "Drums Analog";
        case seq::RowKind::bass:  return "Bass";
        case seq::RowKind::chops: return "Chops";
        case seq::RowKind::track:
        {
            const int t = proc.trackIndexForUid (owner->uid);
            return t >= 0 ? proc.getTrack (t).name : juce::String ("Track");
        }
    }
    return {};
}

void SeqTransport::addPatternItems (juce::PopupMenu& m)
{
    const int index = proc.pagePatternIndex();
    m.addSeparator();
    m.addItem (quantizePatternId, "Quantize this pattern's recorded hits to 1/" + juce::String (proc.getSequencer().quantizeDivision.load())
                        + " for good", index >= 0);
    m.addItem (deletePatternId, "Delete this pattern", index >= 0);
}

bool SeqTransport::handlePatternItem (int r)
{
    if (r == quantizePatternId) { quantizeNow(); return true; }
    if (r == deletePatternId) { askDelete(); return true; }
    return false;
}

void SeqTransport::quantizeNow()
{
    const int index = proc.pagePatternIndex();
    const int division = proc.getSequencer().quantizeDivision.load();
    const int moved = proc.quantizePagePattern();
    if (moved >= 0 && onStatus)
        onStatus (moved == 0 ? "Pattern " + juce::String (index + 1) + " is already on the 1/" + juce::String (division) + " grid"
                             : "Pattern " + juce::String (index + 1) + ": " + juce::String (moved) + (moved == 1 ? " hit" : " hits")
                                   + " snapped to 1/" + juce::String (division), false);
    refresh();
}

void SeqTransport::askDelete()
{
    const int index = proc.pagePatternIndex();
    if (index < 0) return;
    if (! proc.getSequencer().patternInSong (index)) { deleteNow(); return; }
    juce::Component::SafePointer<SeqTransport> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete pattern " + juce::String (index + 1) + "?",
                                        "The Grid's song uses this pattern. Deleting it also removes its blocks from the song.",
                                        "Delete", "Cancel", this,
                                        juce::ModalCallbackFunction::create ([safe] (int r)
                                        {
                                            if (safe != nullptr && r == 1) safe->deleteNow();
                                        }));
}

void SeqTransport::deleteNow()
{
    const int index = proc.pagePatternIndex();
    // where to go afterwards (Drums, Bass and Tracks): the pattern before it, else the one after
    int then = -1;
    if (boundWork())
    {
        const auto own = ownPatterns();
        if (const auto at = std::find (own.begin(), own.end(), index); at != own.end())
            then = at != own.begin() ? *(at - 1) : at + 1 != own.end() ? *(at + 1) : -1;
    }
    if (! proc.deletePagePattern()) return;
    if (then >= 0) openOwn (then);
    if (onStatus) onStatus ("Pattern " + juce::String (index + 1) + " deleted", false);
    refresh();
}

int SeqTransport::duplicateNow()
{
    int to = -1;
    proc.editSequencer ([&to] (seq::Sequencer& s)
    {
        const int from = s.patternIndex (s.current.load());
        to = s.emptyPatternSlot (-1, from);
        if (to < 0) return;
        const auto copy = s.patterns[(size_t) from];
        s.claim (to) = copy;
        s.current = to;
    });
    if (to >= 0 && onStatus) onStatus ("Duplicated as Pattern " + juce::String (to + 1) + ", and that's the one you're on now", false);
    refresh();
    return to;
}

void SeqTransport::showPatternMenu()
{
    const auto& s = proc.getSequencer();
    const int cur = s.current.load();
    // another instrument: its first pattern
    juce::PopupMenu others;
    juce::StringArray seen;
    for (int i = 0; i < s.patternCount(); ++i)
        if (const auto name = instrumentName (i); name.isNotEmpty() && ! seen.contains (name))
        {
            seen.add (name);
            others.addItem (openPatternId + i, name, true, name == instrumentName (cur));
        }
    juce::PopupMenu m;
    m.addSubMenu ("Show another instrument's patterns", others, others.getNumItems() > 0);
    m.addItem (3, "Duplicate as a new pattern", ! seq::partsOf (s.patterns[(size_t) s.patternIndex (cur)]).empty());
    m.addItem (1, "Clear all steps");
    m.addItem (2, "Reset lanes (accent and the 11 drums, no steps)");
    addPatternItems (m);
    juce::Component::SafePointer<SeqTransport> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (patternBox), [safe, cur] (int r)
    {
        if (safe == nullptr || r <= 0 || safe->handlePatternItem (r)) return;
        if (r >= openPatternId) { safe->proc.openPattern (r - openPatternId); safe->refresh(); return; }
        if (r == 3) { safe->duplicateNow(); return; }
        safe->proc.editSequencer ([r, cur] (seq::Sequencer& sq)
        {
            auto& p = sq.patterns[(size_t) sq.patternIndex (cur)];
            if (r == 1) for (auto& l : p.lanes) l.clear();
            else if (r == 2) p.lanes = seq::Sequencer::defaultLanes();
        });
    });
}

bool SeqTransport::workMode() const noexcept
{
    const auto& s = proc.getSequencer();
    return s.drumWorkMode.load() || s.bassWorkMode.load() || s.trackWorkMode.load();
}

int SeqTransport::workFrom() const noexcept
{
    const auto& s = proc.getSequencer();
    return tracksWork() ? s.trackWorkFrom.load() : bassWork() ? s.bassWorkFrom.load() : s.drumWorkFrom.load();
}

void SeqTransport::showWorkMenu()
{
    const auto& s = proc.getSequencer();
    const bool tracks = tracksWork(), bass = ! tracks && bassWork();
    juce::PopupMenu load;
    for (const int i : ownPatterns())
    {
        const auto& p = s.patterns[(size_t) i];
        int steps = 0;
        for (const auto& part : seq::partsOf (p)) steps = juce::jmax (steps, part.steps);
        const double bars = steps * seq::stepBeats (p.stepSize) / seq::kBeatsPerBar;
        load.addItem (openPatternId + i, "Pattern " + juce::String (i + 1) + juce::String::fromUTF8 (" \xc2\xb7 ") + seq::barsText (bars),
                      i != workFrom());
    }
    // the pattern itself: nothing to save
    juce::PopupMenu m;
    m.addItem (3, "Start new pattern (or just Rec)");
    m.addItem (4, "Overdub this pattern (Shift+Rec)", onOverdub != nullptr);
    m.addSubMenu (tracks ? "Open another pattern of this track" : bass ? "Open another bass pattern" : "Open another drum pattern",
                  load, load.getNumItems() > 0);
    m.addItem (2, "Duplicate as a new pattern", onSaveWork != nullptr && workFrom() >= 0);
    m.addItem (1, "Clear this pattern's steps", workFrom() >= 0);
    addPatternItems (m);
    juce::Component::SafePointer<SeqTransport> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (patternBox), [safe, tracks, bass] (int r)
    {
        if (safe == nullptr || r <= 0 || safe->handlePatternItem (r)) return;
        if (r == 3) safe->proc.startNewWorkPattern();
        else if (r == 4) { if (safe->onOverdub) safe->onOverdub(); }
        else if (r == 2) { if (safe->onSaveWork) safe->onSaveWork(); }
        else
        {
            const SliceLabProcessor::HistoryEdit history (safe->proc);
            if (r >= openPatternId) safe->openOwn (r - openPatternId);
            else if (r == 1) { if (tracks) safe->proc.clearTrackWork(); else if (bass) safe->proc.clearBassWork(); else safe->proc.clearDrumWork(); }
        }
        safe->refresh();
    });
}

void SeqTransport::refresh()
{
    const auto& s = proc.getSequencer();
    const bool work = workMode();
    if (showArrows() != laidOutArrows || boundWork() != laidOutBound) layout();   // the arrows and Overdub come and go
    overdub.setToggleState (overdubLit, juce::dontSendNotification);
    const int from = workFrom();
    if (work && boundWork())
    {
        // Tracks and Bass: the pattern itself
        const auto arrow = juce::String::fromUTF8 ("  \xe2\x96\xbe");
        const int w = patternBox.getWidth();
        patternBox.setButtonText ((from >= 0 ? (w < 80 ? "Pat " : "Pattern ") + juce::String (from + 1)
                                             : juce::String (w < 110 ? "New" : "New pattern")) + arrow);
        patternBox.setTooltip (juce::String (tracksWork() ? "This track's pattern: " : bassWork() ? "The bass pattern: " : "The drum pattern: ")
            + "what Play loops, the same pattern the Seq and Grid pages show, "
              "kept as you go" + (drumsWork() ? ", played with the knobs as they are" : "") + ".\n"
              "Rec records a new pattern; Overdub (Shift+Rec) adds to this one. Undo takes a recording back. "
              "The arrows step through " + (tracksWork() ? "this track's" : bassWork() ? "the bass" : "this machine's drum") + " patterns.");
    }
    else
    {
        // the Seq page: the pattern on screen, and whose it is
        const int cur = s.current.load();
        const auto who = instrumentName (cur);
        const int w = patternBox.getWidth();
        patternBox.setButtonText ((w < 80 ? "Pat " : "Pattern ") + juce::String (cur + 1)
                                  + (who.isNotEmpty() && w >= 170 ? juce::String::fromUTF8 (" \xc2\xb7 ") + who : juce::String())
                                  + juce::String::fromUTF8 ("  \xe2\x96\xbe"));
        patternBox.setTooltip ("The pattern on screen" + (who.isNotEmpty() ? " (" + who + ")" : juce::String())
                               + ". The arrows step through " + (who.isNotEmpty() ? who + "'s" : juce::String ("the"))
                               + " patterns. Click to show another instrument's, duplicate, clear, quantize or delete it.");
    }
    prev.setVisible (showArrows());
    next.setVisible (showArrows());
    play.setTooltip (work ? "Play this pattern on a loop. (The top Play plays the Grid.)"
                          : "Runs the sequencer when Live is stopped, at Live's tempo.\n"
                            "When Live plays, the sequencer follows Live's song position by itself.");
    lastWork = work;
    lastWorkFrom = from;
    if (work && boundWork())
    {
        const auto own = ownPatterns();
        prev.setEnabled (! own.empty() && (from < 0 || own.front() != from));
        next.setEnabled (from >= 0);   // past the last: a new one
    }
    else if (const auto same = samePatterns(); ! same.empty())
    {
        prev.setEnabled (same.front() != s.current.load());
        next.setEnabled (same.back() != s.current.load());
    }
    else
    {
        prev.setEnabled (s.current.load() > 0);
        next.setEnabled (s.current.load() < s.patternCount() - 1);
    }
    const bool withGrid = work && s.toolbarTarget() == seq::Sequencer::toolbarGrid && s.isRunning();
    const bool patternPlayback = s.toolbarTarget() == 0 || withGrid;
    const bool host = patternPlayback && s.isHostDriven() && s.isRunning();
    play.setToggleState (patternPlayback && s.isRunning(), juce::dontSendNotification);
    play.setButtonText (host ? "Live" : patternPlayback && s.isInternalPlay() ? "Stop" : "Play");
    if (withGrid) play.setTooltip (juce::String ("This pattern is playing along with the Grid, in place of its ")
                                   + (bassWork() ? "Bass" : "Drums") + " row. Click to stop.");
    lastDivision = s.quantizeDivision.load();   // (the pattern menu's Quantize item names it)
    lastCurrent = s.current.load();
    lastRunning = s.isRunning();
    lastHost = host;
    lastRoute = s.toolbarTarget();
}

void SeqTransport::tick()
{
    const auto& s = proc.getSequencer();
    if (s.toolbarTarget() != lastRoute || s.isRunning() != lastRunning
        || ((s.toolbarTarget() == 0 || (workMode() && s.toolbarTarget() == seq::Sequencer::toolbarGrid))
            && s.isHostDriven() && s.isRunning()) != lastHost
        || s.current.load() != lastCurrent || workMode() != lastWork || workFrom() != lastWorkFrom || showArrows() != laidOutArrows
        || boundWork() != laidOutBound || overdub.getToggleState() != overdubLit
        || s.quantizeDivision.load() != lastDivision)
        refresh();
}

void SeqTransport::paint (juce::Graphics& g)
{
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.0f, true));
    g.drawText ("PATTERN", patternBox.getBounds().translated (0, -patternBox.getHeight()).withHeight (patternBox.getY()),
                juce::Justification::bottomLeft);
}

void SeqTransport::setShowPatternPlay (bool show)
{
    play.setVisible (show);
}

void SeqTransport::moveOverdubTo (juce::Component* row)
{
    if (row == nullptr) row = this;
    if (overdub.getParentComponent() == row) return;
    row->addChildComponent (overdub);
    layout();
}

void SeqTransport::resized()
{
    layout();
    refresh();   // labels depend on the widths
}

void SeqTransport::layout()
{
    laidOutArrows = showArrows();
    laidOutBound = boundWork();
    auto r = getLocalBounds();
    const bool compact = getWidth() < 300;   // the pattern arrows keep their size in the toolbar row (340)
    if (play.isVisible())
    {
        play.setBounds (r.removeFromRight (compact ? 40 : 64).reduced (0, 6));
        r.removeFromRight (4);
    }
    const bool overdubHere = overdub.getParentComponent() == this;
    overdub.setVisible (laidOutBound && (overdubHere || isVisible()));
    if (laidOutBound && overdubHere)
    {
        overdub.setButtonText (compact ? "Dub" : "Overdub");
        overdub.setBounds (r.removeFromRight (compact ? 40 : 72).reduced (0, 6));
        r.removeFromRight (4);
    }
    r.removeFromRight (8);
    if (showArrows())
    {
        prev.setBounds (r.removeFromLeft (compact ? 19 : 30).reduced (0, 6));
        r.removeFromLeft (4);
        next.setBounds (r.removeFromRight (compact ? 19 : 30).reduced (0, 6));
        r.removeFromRight (4);
    }
    patternBox.setBounds (r.reduced (0, 6));
}

//==============================================================================
GrooveControls::GrooveControls (SliceLabProcessor& p, bool drumEditing) : proc (p)
{
    swing.setRange (seq::kSwingMin, seq::kSwingMax, 1);
    swing.textFromValue = [] (double v) { return juce::roundToInt (v) == 50 ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + "%"; };
    swing.setTooltip ("This pattern's swing: on each pair of 16ths the second plays later (50% = straight, 66% = triplet feel). "
                      "Swing on picks whether it swings the 8ths or the 16ths.");
    swingOn.setChoices ({ "8ths", "16ths" });
    swingOn.setTooltip ("Which notes Swing moves: every second 8th, or every second 16th");
    swingOn.onChange = [this, drumEditing]
    {
        proc.editSequencer ([v = swingOn.getValue() < 0.5 ? 8 : 16, drumEditing] (seq::Sequencer& s)
        {
            if (! drumEditing || s.selectInstrumentPattern ({ seq::RowKind::drums })) s.pattern().swingDivision = v;
        });
    };
    prob.setRange (0, 100, 1);
    prob.textFromValue = [] (double v) { return juce::String (juce::roundToInt (v)) + "%"; };
    prob.setTooltip ("How often steps marked Prob play");
    flam.setRange (0, 24, 1);
    flam.textFromValue = [] (double v) { return juce::String (juce::roundToInt (v) * 2) + " ms"; };
    flam.setTooltip ("How far before the beat the grace hit of a Flam step comes");
    juce::StringArray sizes;
    for (int i = 0; i < seq::numStepSizes; ++i) sizes.add (seq::stepSizeName (i));
    stepSize.setChoices (sizes);
    stepSize.setTooltip ("How long each step is, for this pattern");
    length.setRange (1, seq::kMaxSteps, 1);
    length.setTooltip ("Steps in this pattern (up to 256: 16 bars of 16ths). A lane can have its own length on the Sequencer page.");

    swing.onChange = [this, drumEditing]
    {
        proc.editSequencer ([v = juce::roundToInt (swing.getValue()), drumEditing] (seq::Sequencer& s)
        {
            if (! drumEditing || s.selectInstrumentPattern ({ seq::RowKind::drums })) s.pattern().swing = v;
        });
    };
    prob.onChange = [this] { proc.editSequencer ([v = juce::roundToInt (prob.getValue())] (seq::Sequencer& s) { s.probability = v; }); };
    flam.onChange = [this] { proc.editSequencer ([v = juce::roundToInt (flam.getValue())] (seq::Sequencer& s) { s.flam = v; }); };
    stepSize.onChange = [this, drumEditing]
    {
        proc.editSequencer ([v = juce::roundToInt (stepSize.getValue()), drumEditing] (seq::Sequencer& s)
        {
            if (! drumEditing || s.selectInstrumentPattern ({ seq::RowKind::drums })) s.pattern().stepSize = v;
        });
        refresh();
    };
    length.onChange = [this, drumEditing]
    {
        proc.editSequencer ([v = juce::roundToInt (length.getValue()), drumEditing] (seq::Sequencer& s)
        {
            if (! drumEditing || s.selectInstrumentPattern ({ seq::RowKind::drums })) s.pattern().length = v;
        });
        refresh();
    };
    for (auto* control : { &swing, &prob, &flam, &length })
    {
        control->onGestureStart = [this] { proc.beginHistoryEdit(); };
        control->onGestureEnd = [this] { proc.endHistoryEdit(); };
    }
    for (auto* f : { &swing, &swingOn, &prob, &flam, &stepSize, &length }) addAndMakeVisible (f);
    refresh();
}

void GrooveControls::refresh()
{
    const auto& s = proc.getSequencer();
    if (! swing.isDragging()) swing.setValue (s.pattern().swing);
    swingOn.setValue (s.pattern().swingDivision == 8 ? 0 : 1);
    if (! prob.isDragging()) prob.setValue (s.probability.load());
    if (! flam.isDragging()) flam.setValue (s.flam.load());
    stepSize.setValue (s.pattern().stepSize);
    if (! length.isDragging()) length.setValue (s.pattern().length);
}

void GrooveControls::resized()
{
    auto r = getLocalBounds();
    const int w = r.getWidth() / 6;
    for (auto* f : { &swing, &swingOn, &prob, &flam, &stepSize, &length })
        f->setBounds (r.removeFromLeft (w).reduced (3, 0));
}

//==============================================================================
StepCells::StepCells (SliceLabProcessor& p) : proc (p) {}

juce::Rectangle<float> StepCells::cellBounds (int i) const
{
    auto r = getLocalBounds().toFloat();
    const int rows = juce::jmax (1, (int) pages.size());
    if (showNumbers && rows == 1) r.removeFromBottom (16.0f);   // stacked rows number each cell inside it
    const float groupGap = 8.0f, gap = 3.0f;
    // more than 4 rows (the Drums page's 8 bars): tighter rows, a wider gap after every 4th bar
    const float rowGap = rows > 4 ? 2.0f : 4.0f, barGroupGap = rows > 4 ? 6.0f : rowGap;
    const int groupBreaks = (rows - 1) / 4;
    const float w = (r.getWidth() - 3 * groupGap - 12 * gap) / 16.0f;
    const float h = (r.getHeight() - (rows - 1) * rowGap - groupBreaks * (barGroupGap - rowGap)) / (float) rows;
    const int c = i % 16, row = i / 16;
    const float x = r.getX() + c * (w + gap) + (c / 4) * (groupGap - gap);
    return { x, r.getY() + row * (h + rowGap) + (row / 4) * (barGroupGap - rowGap), w, h };
}

int StepCells::cellAt (juce::Point<int> pt) const
{
    for (int i = 0; i < numCells(); ++i)
        if (cellBounds (i).expanded (2.0f, 2.0f).contains (pt.toFloat())) return i;
    return -1;
}

void StepCells::paint (juce::Graphics& g)
{
    const auto& sq = proc.getSequencer();
    const auto& pat = sq.pattern();
    const int patLen = juce::jlimit (1, seq::kMaxSteps, pat.length);
    auto& patMutable = const_cast<seq::Pattern&> (pat);   // laneOf with create = false only reads
    const int li = laneOf ? laneOf (patMutable, false) : -1;
    const seq::Lane* lane = li >= 0 && li < (int) pat.lanes.size() ? &pat.lanes[(size_t) li] : nullptr;
    const int ai = seq_ui::findAccentLane (pat);
    const seq::Lane* acc = ai >= 0 ? &pat.lanes[(size_t) ai] : nullptr;
    const bool isAccentLane = lane != nullptr && ! lane->isSound();
    const bool isBass = lane != nullptr && lane->kind == seq::LaneKind::bass;
    const int laneLen = lane != nullptr ? juce::jlimit (1, seq::kMaxSteps, lane->lengthIn (patLen)) : patLen;
    const int playStep = sq.getStep();
    const int playing = playStep >= 0 ? playStep % laneLen : -1;
    const auto m = mode ? mode() : EditMode::steps;

    const bool stacked = pages.size() > 1;
    for (int cell = 0; cell < numCells(); ++cell)
    {
        const int i = cell % 16;
        const int step = stepOf (cell);
        const auto r = cellBounds (cell);
        // stacked rows: each cell shows its step number in its corner
        const auto cornerNumber = [&] (bool bright)
        {
            if (! stacked || r.getHeight() < 16.0f) return;
            g.setColour (bright ? theme::text : theme::textDim);
            g.setFont (theme::font (10.0f));
            g.drawText (juce::String (step + 1), r.reduced (4.0f, 2.0f), juce::Justification::bottomLeft, false);
        };
        const bool inLane = step < laneLen;
        const auto st = lane != nullptr ? lane->steps[(size_t) step] : seq::Step{};
        const bool accented = acc != nullptr && acc->steps[(size_t) (step % juce::jlimit (1, seq::kMaxSteps, acc->lengthIn (patLen)))].on;

        juce::Colour fill = ! inLane ? theme::bar : (i / 4) % 2 == 0 ? theme::control : theme::control.brighter (0.08f);
        if (m == EditMode::cutoff)
        {
            // the pattern's filter automation: a bar for each step's cutoff (empty = none)
            const bool inPat = step < patLen;
            const int c = pat.cutoff[(size_t) step];
            g.setColour (inPat ? ((i / 4) % 2 == 0 ? theme::control : theme::control.brighter (0.08f)) : theme::bar);
            g.fillRoundedRectangle (r, theme::corner (3.0f));
            if (inPat && c >= 0)
            {
                g.setColour (theme::orange.withAlpha (0.85f));
                g.fillRoundedRectangle (r.reduced (3.0f).withTrimmedTop ((r.getHeight() - 6.0f) * (1.0f - (float) c / 255.0f)), theme::corner (2.0f));
                g.setColour (theme::bright);
                g.setFont (theme::font (juce::jmin (13.0f, r.getHeight() * 0.3f), true));
                g.drawText (juce::String (c), r.reduced (2.0f), juce::Justification::centredTop, false);
            }
            g.setColour (theme::outline.withAlpha (inPat ? 1.0f : 0.4f));
            g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (3.0f), 1.0f);
            if (playStep >= 0 && step == playStep % patLen && inPat)
            {
                g.setColour (theme::bright);
                g.drawRoundedRectangle (r.reduced (1.0f), theme::corner (3.0f), 2.0f);
            }
            if (showNumbers && ! stacked)
            {
                g.setColour (theme::textDim);
                g.setFont (theme::font (12.0f));
                g.drawText (juce::String (step + 1), juce::Rectangle<float> (r.getX(), r.getBottom(), r.getWidth(), 16.0f), juce::Justification::centred);
            }
            cornerNumber (false);
            continue;
        }
        if (inLane && st.on) fill = isAccentLane ? theme::orange : theme::red;
        if (inLane && ! st.on && isBass)
            for (int b = step; --b >= juce::jmax (0, step - seq::kMaxTies + 1);)
                if (lane->steps[(size_t) b].on)
                {
                    if (step - b < lane->steps[(size_t) b].ties) fill = theme::red.withAlpha (0.4f);   // the note is still held
                    break;
                }
        g.setColour (fill);
        g.fillRoundedRectangle (r, theme::corner (3.0f));
        g.setColour (theme::outline.withAlpha (inLane ? 1.0f : 0.4f));
        g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (3.0f), 1.0f);

        // accented hits get an orange bar (in Accent mode, every accented step shows it)
        if (inLane && ! isAccentLane && accented && (st.on || m == EditMode::accent))
        {
            g.setColour (st.on ? theme::orange : theme::orange.withAlpha (0.6f));
            g.fillRoundedRectangle (r.reduced (4.0f, 0.0f).withHeight (4.0f).translated (0.0f, 4.0f), theme::corner (2.0f));
        }

        if (inLane && st.on)
        {
            g.setColour (theme::bright);
            g.setFont (theme::font (juce::jmin (13.0f, r.getHeight() * 0.38f), true));
            juce::String tags;
            if (isBass)
            {
                g.drawText (seq_ui::noteName (st.note), r.reduced (2.0f), juce::Justification::centredTop, false);
                if (st.ties > 1) tags << "L" << (int) st.ties;
            }
            if (st.prob) tags << "%";
            if (st.flam) tags << "F";
            if (st.rand) tags << "?";
            if (st.repeat > 1 && ! isBass) tags << "x" << (int) st.repeat;
            if (tags.isNotEmpty())
                g.drawText (tags, r.reduced (2.0f), juce::Justification::centredBottom, false);
        }

        // bass notes recorded with their played timing (editing one on the Bass page puts it on the grid)
        if (inLane && st.on && isBass && ! lane->hitsAt (step).empty())
        {
            g.setColour (theme::lfo);
            g.fillEllipse (r.getRight() - 9.0f, r.getY() + 3.0f, 6.0f, 6.0f);
        }

        if (step == playing && inLane)
        {
            g.setColour (theme::bright);
            g.drawRoundedRectangle (r.reduced (1.0f), theme::corner (3.0f), 2.0f);
        }
        if (bassPage && step == selectedStep && inLane && st.on)
        {
            g.setColour (theme::orange);
            g.drawRoundedRectangle (r.reduced (1.0f), theme::corner (3.0f), 2.0f);
        }

        cornerNumber (inLane && (st.on || step == playing));
        if (showNumbers && ! stacked)
        {
            g.setColour (step == playing ? theme::text : theme::textDim);
            g.setFont (theme::font (12.0f));
            g.drawText (juce::String (step + 1), juce::Rectangle<float> (r.getX(), r.getBottom(), r.getWidth(), 16.0f),
                        juce::Justification::centred);
        }
    }
    // Pad steps: a bracket round the bar the pads program
    for (int row = 0; row < (int) pages.size(); ++row)
        if (pages[(size_t) row] == padPage)
        {
            const auto bar = cellBounds (row * 16).getUnion (cellBounds (row * 16 + 15)).expanded (3.0f, 2.0f);
            g.setColour (theme::marker);
            g.drawRoundedRectangle (bar, theme::corner (4.0f), 2.0f);
        }
}

bool StepCells::prepareEdit (seq::Sequencer& sequencer, bool needsDrums)
{
    if (needsDrums ? sequencer.selectInstrumentPattern ({ seq::RowKind::drums })
                   : (! instrument || sequencer.selectInstrumentPattern (*instrument))) return true;
    if (! reportedFullBank && onNoPatternSlot) onNoPatternSlot();
    reportedFullBank = true;
    return false;
}

void StepCells::edit (int step, bool first)
{
    const auto m = mode ? mode() : EditMode::steps;
    if (first)
    {
        // the first cell decides whether a drag paints steps on or off
        const auto& pat = proc.getSequencer().pattern();
        auto& pm = const_cast<seq::Pattern&> (pat);
        const int li = m == EditMode::accent ? seq_ui::findAccentLane (pat) : (laneOf ? laneOf (pm, false) : -1);
        const bool on = li >= 0 && li < (int) pat.lanes.size() && step < pat.length && pat.lanes[(size_t) li].steps[(size_t) step].on;
        paintValue = ! on;
    }
    int from = -1, to = -1;
    proc.editSequencer ([this, step, m, &from, &to] (seq::Sequencer& s)
    {
        from = s.current.load();
        if (! prepareEdit (s, drumEditing || m == EditMode::accent)) return;
        to = s.current.load();
        auto& pat = s.pattern();
        if (extendsPattern && step >= pat.length) seq::extendToStep (pat, step);
        const int li = m != EditMode::accent && laneOf ? laneOf (pat, true) : -1;
        if (bassPage && m != EditMode::steps && li >= 0 && li < (int) pat.lanes.size())
            putOnGrid (pat.lanes[(size_t) li], step, pat.stepSize);
        applyStepEdit (pat, li, step, m, paintValue);
    });
    if (to >= 0 && to != from && ! proc.getSequencer().drumWorkMode.load() && onMovedPattern) onMovedPattern (from, to);
    repaint();
}

const seq::Lane* StepCells::bassLane() const
{
    const auto& pat = proc.getSequencer().pattern();
    const int li = laneOf ? laneOf (const_cast<seq::Pattern&> (pat), false) : -1;
    if (li < 0 || li >= (int) pat.lanes.size() || pat.lanes[(size_t) li].kind != seq::LaneKind::bass) return nullptr;
    return &pat.lanes[(size_t) li];
}

void StepCells::setBassNote (int step, int note)
{
    proc.editSequencer ([this, step, note] (seq::Sequencer& s)
    {
        auto& pat = s.pattern();
        const int li = laneOf ? laneOf (pat, false) : -1;
        if (li >= 0 && li < (int) pat.lanes.size())
        {
            auto& lane = pat.lanes[(size_t) li];
            if (bassPage) putOnGrid (lane, step, pat.stepSize);
            auto& st = lane.steps[(size_t) step];
            st.note = (uint8_t) juce::jlimit (0, 127, note);
            for (auto& hit : lane.hitsAt (step)) hit.note = st.note;
        }
    });
    repaint();
}

void StepCells::select (int step)
{
    if (step == selectedStep) return;
    selectedStep = step;
    repaint();
    if (onSelectionChanged) onSelectionChanged();
}

bool StepCells::keyPitch (int note)
{
    const auto* b = bassLane();
    if (selectedStep < 0 || b == nullptr || ! b->steps[(size_t) selectedStep].on)
    {
        clearSelection();
        return false;
    }
    const SliceLabProcessor::HistoryEdit history (proc);
    setBassNote (selectedStep, note);
    return true;
}

void StepCells::setCutoffAt (const juce::MouseEvent& e)
{
    const int c = cellAt (e.getPosition());
    if (c < 0) return;
    const int step = stepOf (c);
    const auto r = cellBounds (c);
    // height in the cell sets the value; a right-click (or Alt-click) removes it
    const int v = e.mods.isPopupMenu() || e.mods.isAltDown() ? -1
                : juce::jlimit (0, 255, juce::roundToInt ((1.0f - ((float) e.y - r.getY() - 3.0f) / (r.getHeight() - 6.0f)) * 255.0f));
    proc.editSequencer ([this, step, v] (seq::Sequencer& s)
    {
        if (v < 0 && s.pattern().cutoff[(size_t) step] < 0) return;
        if (prepareEdit (s, true) && step < s.pattern().length)
            s.pattern().cutoff[(size_t) step] = (int16_t) v;
    });
    repaint();
}

void StepCells::mouseDown (const juce::MouseEvent& e)
{
    proc.beginHistoryEdit();
    reportedFullBank = false;
    pitchStep = -1;
    lastCell = cellAt (e.getPosition());
    if (lastCell < 0) { if (bassPage) select (-1); return; }
    if ((mode ? mode() : EditMode::steps) == EditMode::cutoff) { setCutoffAt (e); return; }
    const auto& pat = proc.getSequencer().pattern();
    auto& pm = const_cast<seq::Pattern&> (pat);
    const int li = laneOf ? laneOf (pm, false) : -1;
    const int patLen = juce::jlimit (1, seq::kMaxSteps, pat.length);
    const int laneLen = li >= 0 ? pat.lanes[(size_t) li].lengthIn (patLen) : patLen;
    const auto editMode = mode ? mode() : EditMode::steps;
    const bool extend = extendsPattern && stepOf (lastCell) >= patLen && laneLen == patLen
                        && (editMode == EditMode::steps || editMode == EditMode::accent);
    if (stepOf (lastCell) >= laneLen && ! extend) return;
    // bass: dragging a note up or down changes its pitch; a click without dragging removes it
    if (const auto* b = bassLane(); b != nullptr && (mode ? mode() : EditMode::steps) == EditMode::steps
                                    && b->steps[(size_t) (stepOf (lastCell))].on)
    {
        pitchStep = stepOf (lastCell);
        pitchStart = b->steps[(size_t) pitchStep].note;
        pitchMoved = false;
        wasSelected = selectedStep == pitchStep;
        if (bassPage) select (pitchStep);
        return;
    }
    edit (stepOf (lastCell), true);
    if (bassPage)
    {
        const auto* lane = bassLane();
        select (lane != nullptr && lane->steps[(size_t) stepOf (lastCell)].on ? stepOf (lastCell) : -1);
    }
}

void StepCells::mouseUp (const juce::MouseEvent&)
{
    // a click on a note removes it (on the Bass page, the first click selects it and a second removes it)
    if (pitchStep >= 0 && ! pitchMoved && (! bassPage || wasSelected))
    {
        if (selectedStep == pitchStep) select (-1);
        paintValue = false;
        const int st = pitchStep;
        proc.editSequencer ([this, st] (seq::Sequencer& s)
        {
            auto& pat = s.pattern();
            applyStepEdit (pat, laneOf ? laneOf (pat, true) : -1, st, EditMode::steps, false);
        });
        repaint();
    }
    pitchStep = -1;
    proc.endHistoryEdit();
}

void StepCells::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto* b = bassLane();
    const int c = cellAt (e.getPosition());
    if (b == nullptr || c < 0 || ! b->steps[(size_t) (stepOf (c))].on || w.deltaY == 0.0f)
    {
        Component::mouseWheelMove (e, w);
        return;
    }
    setBassNote (stepOf (c), b->steps[(size_t) (stepOf (c))].note + (w.deltaY > 0.0f ? 1 : -1));
}

void StepCells::mouseDrag (const juce::MouseEvent& e)
{
    if (pitchStep >= 0)
    {
        const int semis = -e.getDistanceFromDragStartY() / 6;
        if (semis != 0) pitchMoved = true;
        if (pitchMoved) setBassNote (pitchStep, pitchStart + semis);
        return;
    }
    const auto m = mode ? mode() : EditMode::steps;
    if (m == EditMode::cutoff) { setCutoffAt (e); return; }
    if (m != EditMode::steps && m != EditMode::accent) return;
    const int c = cellAt (e.getPosition());
    if (c < 0 || c == lastCell) return;
    lastCell = c;
    const auto& pat = proc.getSequencer().pattern();
    if (stepOf (c) >= pat.length) return;
    edit (stepOf (c), false);
}

void StepCells::tick()
{
    const int st = proc.getSequencer().getStep();
    if (st != lastShown)
    {
        lastShown = st;
        repaint();
    }
}

//==============================================================================
BarPager::BarPager()
{
    prev.setTooltip ("The bar before");
    next.setTooltip ("The next bar. One past the pattern's end shows greyed steps: turn one on to make the pattern longer.");
    label.setTooltip ("The bar on show. Tap for a list of the bars.");
    follow.setTooltip ("Follow: while the pattern plays, the bar playing stays on show");
    follow.setClickingTogglesState (true);
    follow.setColour (juce::TextButton::buttonOnColourId, theme::pale);
    follow.setColour (juce::TextButton::textColourOnId, theme::paleText);
    prev.onClick = [this] { pick (shown - 1); };
    next.onClick = [this] { pick (shown + 1); };
    label.onClick = [this]
    {
        juce::PopupMenu menu;
        for (int b = 0; b < bars; ++b)
            menu.addItem (b + 1, "Bar " + juce::String (b + 1) + (b == bars - 1 && b > 0 ? " (new)" : ""), true, b == shown);
        juce::Component::SafePointer<BarPager> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (label), [safe] (int r)
        {
            if (safe != nullptr && r > 0) safe->pick (r - 1);
        });
    };
    for (auto* b : { &prev, &label, &next, &follow }) addAndMakeVisible (b);
}

void BarPager::set (int bar, int patternBars, bool sixteenthSteps)
{
    bars = juce::jlimit (1, seq::kMaxSteps / 16, patternBars + 1);
    shown = juce::jlimit (0, seq::kMaxSteps / 16 - 1, bar);
    bars = juce::jmax (bars, shown + 1);
    sixteenths = sixteenthSteps;
    const bool past = shown >= patternBars;
    label.setButtonText (sixteenths ? "Bar " + juce::String (shown + 1) + " of " + juce::String (past ? shown + 1 : patternBars)
                                    : "Steps " + juce::String (shown * 16 + 1) + "-" + juce::String (shown * 16 + 16));
    prev.setEnabled (shown > 0);
    next.setEnabled (shown < bars - 1);
}

void BarPager::pick (int bar)
{
    bar = juce::jlimit (0, bars - 1, bar);
    if (bar != shown && onBar) onBar (bar);
}

int BarPager::followBar (int playing, int length) const noexcept
{
    if (! follows() || playing < 0) return -1;
    const int bar = (playing % juce::jlimit (1, seq::kMaxSteps, length)) / 16;
    return bar != shown ? bar : -1;
}

void BarPager::resized()
{
    auto r = getLocalBounds();
    follow.setBounds (r.removeFromRight (juce::jmin (84, r.getWidth() / 4)));
    r.removeFromRight (8);
    const int arrow = juce::jmin (48, r.getWidth() / 4);
    prev.setBounds (r.removeFromLeft (arrow));
    next.setBounds (r.removeFromRight (arrow));
    label.setBounds (r.reduced (4, 0));
}

//==============================================================================
BassSteps::BassSteps (SliceLabProcessor& p) : proc (p), cells (p)
{
    barPager.onBar = [this] (int bar) { showBar (bar); };
    addChildComponent (barPager);
    editMode.setTooltip ("What clicking a note does: add or remove it (Notes), make it last 1, 2, 4, 8 or 16 steps "
                         "(Length), or make it play by chance (Prob)");
    editMode.onChange = [this] (int) { cells.repaint(); };
    addAndMakeVisible (editMode);
    const char* pageNames[] { "1-16", "17-32", "33-48", "49-64" };
    for (int i = 0; i < 4; ++i)
    {
        pages[(size_t) i].setButtonText (pageNames[i]);
        pages[(size_t) i].setColour (juce::TextButton::buttonOnColourId, theme::pale);
        pages[(size_t) i].setColour (juce::TextButton::textColourOnId, theme::paleText);
        pages[(size_t) i].onClick = [this, i]
        {
            const int len = proc.getSequencer().pattern().length;
            if (len <= 64 && i * 16 >= len)
            {
                // a page past the end: the pattern grows to it (its notes stay), and the new steps show
                const SliceLabProcessor::HistoryEdit history (proc);
                proc.editSequencer ([to = (i + 1) * 16] (seq::Sequencer& s)
                {
                    if (s.selectInstrumentPattern ({ seq::RowKind::bass })) s.pattern().length = to;
                });
                refresh();
                if (std::find (cells.pages.begin(), cells.pages.end(), i) == cells.pages.end()) clickPage (cells.pages, i, proc.getSequencer().pattern().length);
                refresh();
                return;
            }
            clickPage (cells.pages, i, len);
            refresh();
        };
        addAndMakeVisible (pages[(size_t) i]);
    }

    length.setRange (1, seq::kMaxSteps, 1);
    length.textFromValue = [] (double v) { return juce::String (juce::roundToInt (v)) + " steps"; };
    length.setTooltip ("Steps in this pattern (up to 256: 16 bars of 16ths). Drag or scroll to change it. "
                       "The 17-32, 33-48 and 49-64 buttons lengthen a shorter one too");
    length.onGestureStart = [this] { proc.beginHistoryEdit(); };
    length.onGestureEnd = [this] { proc.endHistoryEdit(); };
    length.onChange = [this]
    {
        proc.editSequencer ([v = juce::roundToInt (length.getValue())] (seq::Sequencer& s)
        {
            if (s.selectInstrumentPattern ({ seq::RowKind::bass })) s.pattern().length = v;
        });
        refresh();
    };
    addAndMakeVisible (length);

    cells.showNumbers = true;
    cells.bassPage = true;
    cells.instrument = seq::Instrument { seq::RowKind::bass };
    cells.mode = [this]
    {
        switch (editMode.getSelected())
        {
            case 1:  return EditMode::repeat;
            case 2:  return EditMode::prob;
            default: return EditMode::steps;
        }
    };
    cells.laneOf = [] (seq::Pattern& pat, bool create) { return bassLaneOf (pat, create); };
    cells.onNoPatternSlot = [this] { if (onStatus) onStatus ("Free a pattern slot before adding bass notes.", true); };
    cells.onMovedPattern = [this] (int from, int to)
    {
        if (onStatus) onStatus ("Pattern " + juce::String (from + 1) + " holds another instrument, so the bass notes start pattern "
                                + juce::String (to + 1) + ".", false);
        refresh();
    };
    cells.onSelectionChanged = [this] { repaint (hintArea); };
    addAndMakeVisible (cells);

    clear.setTooltip ("Clears the bass notes of this pattern");
    clear.onClick = [this]
    {
        cells.clearSelection();
        const SliceLabProcessor::HistoryEdit history (proc);
        proc.editSequencer ([] (seq::Sequencer& sq)
        {
            const int li = bassLaneOf (sq.pattern(), false);
            if (li >= 0) sq.pattern().lanes[(size_t) li].clear();
        });
        cells.repaint();
    };
    addAndMakeVisible (clear);
    refresh();
}

int BassSteps::bassLaneOf (seq::Pattern& pat, bool create)
{
    for (int i = 0; i < (int) pat.lanes.size(); ++i)
        if (pat.lanes[(size_t) i].kind == seq::LaneKind::bass) return i;
    if (! create || pat.lanes.size() >= (size_t) seq::kMaxLanes) return -1;
    seq::Lane l;
    l.kind = seq::LaneKind::bass;
    pat.lanes.push_back (l);
    return (int) pat.lanes.size() - 1;
}

void BassSteps::refresh()
{
    const auto& sq = proc.getSequencer();
    const auto& pat = sq.pattern();
    if (const int from = sq.bassWorkMode.load() ? sq.bassWorkFrom.load() : -1; from != lastWorkFrom)
    {
        lastWorkFrom = from;
        cells.clearSelection();
    }
    if (sq.current.load() != lastCurrent)
    {
        lastCurrent = sq.current.load();
        cells.clearSelection();
    }
    const int numPages = (juce::jmax (1, pat.length) + 15) / 16;
    if (oneBar)
    {
        // one bar: the one on show, or one past the end (a shorter pattern: back to bar 1)
        int bar = cells.pages.empty() ? 0 : cells.pages.front();
        if (bar > numPages || (pat.length != shownLength && bar >= numPages)) bar = 0;
        shownLength = pat.length;
        cells.pages = { bar };
        barPager.set (bar, numPages, pat.stepSize == seq::sixteenth);
    }
    else
    {
        if (pat.length != shownLength)
        {
            cells.pages.clear();
            for (int i = 0; i < (numPages > 4 ? 1 : numPages); ++i) cells.pages.push_back (i);
            shownLength = pat.length;
        }
        clampPages (cells.pages, pat.length);
        refreshPages (pages, cells.pages, pat.length, pat.stepSize, true);
    }
    if (! length.isDragging()) length.setValue (pat.length);
    cells.repaint();
    repaint();
}

void BassSteps::setOneBar (bool on)
{
    if (std::exchange (oneBar, on) == on) return;
    cells.extendsPattern = on;   // as on the Drums page: a greyed step past the end lengthens the pattern
    cells.pages = { 0 };
    shownLength = -1;
    for (auto& b : pages) b.setVisible (! on);
    barPager.setVisible (on);
    resized();
    refresh();
}

void BassSteps::showBar (int bar)
{
    if (! oneBar) return;
    cells.clearSelection();
    cells.pages = { juce::jlimit (0, seq::kMaxSteps / 16 - 1, bar) };
    refresh();
}

void BassSteps::tick()
{
    if (const int v = proc.getSequencerVersion(); v != lastVersion || proc.getSequencer().current.load() != lastCurrent)
    {
        lastVersion = v;
        refresh();
    }
    if (oneBar)
        if (const int bar = barPager.followBar (proc.getSequencer().getStep(), proc.getSequencer().pattern().length); bar >= 0)
            showBar (bar);
    // a key played while a note is selected sets its pitch (not while a take records: the key records)
    int note = -1;
    const uint32_t keys = proc.getBassKeyPresses (note);
    if (keys != lastKeys)
    {
        lastKeys = keys;
        if (note >= 0 && proc.getSequencer().getTakeState() == seq::TakeState::idle) cells.keyPitch (note);
    }
    cells.tick();
}

void BassSteps::resized()
{
    auto r = getLocalBounds();
    titleArea = r.withHeight (26);
    auto top = r.reduced (10, 0).withHeight (26).withTrimmedTop (3).withTrimmedBottom (1);
    clear.setBounds (top.removeFromRight (64));
    top.removeFromRight (10);
    length.setBounds (top.removeFromRight (110));
    top.removeFromRight (10);
    if (oneBar) barPager.setBounds (top.removeFromRight (juce::jmin (320, top.getWidth() / 3)));
    else
    {
        layoutPages (pages, top.removeFromRight (juce::jmin (240, top.getWidth() / 3)));
        refreshPages (pages, cells.pages, proc.getSequencer().pattern().length, proc.getSequencer().pattern().stepSize, true);
    }
    top.removeFromRight (10);
    editMode.setBounds (top.removeFromRight (juce::jmin (240, top.getWidth() / 2)));
    hintArea = top;
    cells.setBounds (r.reduced (10, 0).withTrimmedTop (32).withTrimmedBottom (6));
}

void BassSteps::paint (juce::Graphics& g)
{
    g.setColour (theme::header);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), theme::corner (5.0f));
    g.setColour (theme::divider);
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), theme::corner (5.0f), 1.0f);

    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    const int sel = cells.getSelectedStep();
    g.drawText (sel >= 0 ? "Step " + juce::String (sel + 1) + " selected: play a key to set its pitch"
                         : juce::String ("Click a note to select it"),
                hintArea.reduced (6, 0), juce::Justification::centredLeft, true);
}

//==============================================================================
DrumView::DrumView (SliceLabProcessor& p)
    : proc (p), s (p.apvts), fltType (p.apvts, "drum_flt_hp", { "LP", "HP" }), groove (p, true), cells (p)
{
    struct K { juce::String id, label; };
    const juce::String hatDecayTooltip = "Hi-hat decay: 0% keeps the attack, 100% plays the full sound";
    for (int c = 0; c <= DrumSynth::numVoices; ++c)
    {
        auto col = std::make_unique<Column>();
        col->voice = c - 1;
        std::vector<K> knobs;
        if (col->voice < 0)
        {
            knobs = { { "drum_accent", "Level" }, { "drum_volume", "Volume" } };
            col->name.setButtonText ("Accent");
            col->name.setTooltip ("Accent: steps on the Accent lane, and notes with velocity 110 or more, play louder by this level");
        }
        else
        {
            const int v = col->voice;
            const juce::String base = "drum_" + DrumSynth::voiceId (v) + "_";
            knobs.push_back ({ base + "level", "Level" });
            for (auto [suffix, label] : { std::pair { "tune", "Tune" }, std::pair { "tone", "Tone" } })
                if (s.getParameter (base + suffix) != nullptr) knobs.push_back ({ base + suffix, label });
            const auto decayId = DrumSynth::isHat (v) ? DrumSynth::hatDecayParamId (v, false) : base + "decay";
            if (s.getParameter (decayId) != nullptr) knobs.push_back ({ decayId, "Decay" });
            if (v == DrumSynth::snare) knobs.push_back ({ "drum_sd_snappy", "Snappy" });
            if (v == DrumSynth::clap)  knobs.push_back ({ "drum_cp_length", "Length" });
            const auto standardNote = DrumSynth::midiNote (v);
            const auto gmNote = DrumSynth::midiNote (v, true);
            auto notes = juce::String (standardNote);
            if (gmNote != standardNote) notes += " (GM MIDI: " + juce::String (gmNote) + ")";
            col->name.setTooltip ("Click to hear it and to edit its steps below.\nMIDI note "
                                  + notes + " on the drum channel, pad " + seq_ui::padName (v) + " on this page.");
            if (DrumSynth::hasAltSound (v))
            {
                const juce::StringArray items = v == DrumSynth::rim ? juce::StringArray { "Rim", "Claves" }
                                              : v == DrumSynth::clap ? juce::StringArray { "Clap", "Maracas" }
                                                                     : juce::StringArray { "Tom", "Conga" };
                col->alt = std::make_unique<ParamChoice> (s, base + "alt", items);
                col->alt->setTooltip ("Switches this voice to its second sound");
                addAndMakeVisible (*col->alt);
            }
            // the Hybrid machine's knobs, as on its panel
            {
                std::vector<K> hk { { DrumSynth::hybridParamId (v, "level"), "Level" } };
                auto add = [&] (const juce::String& knob, const juce::String& label)
                {
                    if (s.getParameter (DrumSynth::hybridParamId (v, knob)) != nullptr) hk.push_back ({ DrumSynth::hybridParamId (v, knob), label });
                };
                add ("tune", "Tune");
                add ("attack", "Attack");
                add ("tone", "Tone");
                add ("snappy", "Snappy");
                if (DrumSynth::isHat (v)) hk.push_back ({ DrumSynth::hatDecayParamId (v, true), "Decay" });
                else                    add ("decay", "Decay");
                for (const auto& k : hk)
                {
                    col->hKnobs.push_back (std::make_unique<ParamKnob> (s, k.id, k.label));
                    col->hKnobs.back()->arcColour = theme::orange;
                    if (DrumSynth::isHat (v) && k.label == "Decay") col->hKnobs.back()->setTooltip (hatDecayTooltip);
                    addChildComponent (*col->hKnobs.back());
                }
            }
            col->send = std::make_unique<ParamToggle> (s, base + "send", "Send");
            col->send->setTooltip ("Sends this voice through the FX bus (Wave Designer, then the filter). "
                                   "Voices not sent go straight out.");
            addAndMakeVisible (*col->send);
        }
        for (const auto& k : knobs)
        {
            col->knobs.push_back (std::make_unique<ParamKnob> (s, k.id, k.label));
            if (DrumSynth::isHat (col->voice) && k.label == "Decay") col->knobs.back()->setTooltip (hatDecayTooltip);
            addAndMakeVisible (*col->knobs.back());
        }
        col->name.setClickingTogglesState (false);
        col->name.setColour (juce::TextButton::buttonOnColourId, theme::pale);
        col->name.setColour (juce::TextButton::textColourOnId, theme::paleText);
        col->name.onClick = [this, c] { selectColumn (c); if (cols[(size_t) c]->voice >= 0) proc.drumUiHit (cols[(size_t) c]->voice); };
        styleSmall (col->mute, theme::orange);
        styleSmall (col->solo, theme::marker);
        col->mute.setTooltip ("Mute this voice's lane in the pattern");
        col->solo.setTooltip ("Solo this voice's lane in the pattern");
        col->mute.onClick = [this, c] { toggleLaneFlag (c, false); };
        col->solo.onClick = [this, c] { toggleLaneFlag (c, true); };
        addAndMakeVisible (col->name);
        addAndMakeVisible (col->mute);
        if (col->voice >= 0) addAndMakeVisible (col->solo);
        cols.push_back (std::move (col));
    }

    machine.setTooltip ("Analog: the all-analog drum machine.\nHybrid: analog drums with digital hi-hats and cymbals.\n"
                        "Patterns, sends and stems are shared. Each kit keeps its own knobs.");
    addAndMakeVisible (machine);
    midiMap.setTooltip ("Choose the note map for the Hybrid kit on the drum MIDI channel.");
    addChildComponent (midiMap);
    wdAttack.setTooltip ("Wave Designer: more or less punch at the start of each hit");
    wdSustain.setTooltip ("Wave Designer: longer or shorter ring after each hit");
    fltOn.setTooltip ("Turns the FX bus filter on");
    fltAuto.setTooltip ("Plays the pattern's filter automation (set it in the step row's Cutoff mode, or turn Cutoff "
                        "while Rec is on). Turning Cutoff while playing without Rec turns Auto off, for live control.");
    fltType.setTooltip ("Low-pass or high-pass");
    for (juce::Component* c : { (juce::Component*) &wdAttack, (juce::Component*) &wdSustain, (juce::Component*) &cutoff,
                                (juce::Component*) &reso, (juce::Component*) &fltOn, (juce::Component*) &fltAuto, (juce::Component*) &fltType,
                                (juce::Component*) &groove })
        addAndMakeVisible (c);

    editMode.setTooltip ("What clicking a step does: turn it on/off, accent it, make it play by chance (Prob), "
                         "add a grace hit (Flam), repeat it 2, 4 or 8 times, or make it one of a random pick (Rand: "
                         "of the voices with Rand on a step, one plays, chosen at random each time)");
    editMode.onChange = [this] (int) { cells.repaint(); repaint (stepTitleArea); };
    addAndMakeVisible (editMode);
    for (int i = 0; i < 4; ++i)
    {
        pages[(size_t) i].setColour (juce::TextButton::buttonOnColourId, theme::pale);
        pages[(size_t) i].setColour (juce::TextButton::textColourOnId, theme::paleText);
        pages[(size_t) i].onClick = [this, i] { showStepView (i); };
        addAndMakeVisible (pages[(size_t) i]);
    }
    barPager.onBar = [this] (int bar) { showStepView (bar); };
    addChildComponent (barPager);
    cells.showNumbers = true;
    cells.drumEditing = true;
    cells.extendsPattern = true;
    cells.onNoPatternSlot = [this]
    {
        if (onStatus) onStatus ("Free a pattern slot before adding drum steps.", true);
    };
    cells.mode = [this] { return (EditMode) editMode.getSelected(); };
    cells.laneOf = [this] (seq::Pattern& pat, bool create) { return laneForColumn (pat, selected, create); };
    addAndMakeVisible (cells);
    clearLane.setTooltip ("Clears this voice's steps in the pattern (in Cutoff mode: the pattern's filter automation)");
    clearLane.onClick = [this]
    {
        const bool automation = (EditMode) editMode.getSelected() == EditMode::cutoff;
        proc.editSequencer ([this, automation] (seq::Sequencer& sq)
        {
            if (automation) { sq.pattern().cutoff.fill (-1); return; }
            const int li = laneForColumn (sq.pattern(), selected, false);
            if (li >= 0) sq.pattern().lanes[(size_t) li].clear();
        });
    };
    addAndMakeVisible (clearLane);
    padSteps.setClickingTogglesState (true);
    padSteps.setTooltip ("Pads program steps: pads 1-16 turn the selected voice's steps on and off, "
                         "in one bar: pad banks A-H pick bars 1-8, and the panel's bank keys step through all 16. "
                         "Off: the pads play the voices.");
    padSteps.onClick = [this] { setStepMode (padSteps.getToggleState()); };
    addAndMakeVisible (padSteps);
    // a touch anywhere in a voice's column selects it (its knobs and buttons included)
    addMouseListener (this, true);

    juce::StringArray chans { "Off" };
    for (int i = 1; i <= 16; ++i) chans.add (juce::String (i));
    channel.setChoices (chans);
    channel.setTooltip ("The drums use the selected note map on this MIDI channel, on any page.\n"
                        "On the Drums page, every channel no track uses plays them from the pads too.\n"
                        "If a SliceLab track uses this channel, the track plays instead.");
    channel.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.drumChannel = juce::roundToInt (channel.getValue()); };
    showMachine (proc.isDrumHybrid());
    selectColumn (1);
}

int DrumView::laneForColumn (seq::Pattern& pat, int column, bool create) const
{
    const int v = cols[(size_t) column]->voice;
    if (v < 0)
    {
        int a = seq_ui::findAccentLane (pat);
        if (a < 0 && create)
        {
            seq::Lane l;
            l.kind = seq::LaneKind::accent;
            pat.lanes.insert (pat.lanes.begin(), l);
            a = 0;
        }
        return a;
    }
    int li = seq_ui::findDrumLane (pat, v);
    if (li < 0 && create && pat.lanes.size() < (size_t) seq::kMaxLanes)
    {
        seq::Lane l;
        l.kind = seq::LaneKind::drum;
        l.index = v;
        pat.lanes.push_back (l);
        li = (int) pat.lanes.size() - 1;
    }
    return li;
}

void DrumView::toggleLaneFlag (int column, bool solo)
{
    proc.editSequencer ([this, column, solo] (seq::Sequencer& sq)
    {
        const int li = laneForColumn (sq.pattern(), column, false);
        if (li < 0) return;
        auto& l = sq.pattern().lanes[(size_t) li];
        if (solo) l.solo = ! l.solo;
        else l.mute = ! l.mute;
    });
}

void DrumView::showMachine (bool hybrid)
{
    shownHybrid = hybrid;
    midiMap.setVisible (hybrid);
    for (auto& col : cols)
    {
        if (col->voice < 0)
        {
            for (auto& k : col->knobs) { k->arcColour = hybrid ? theme::orange : theme::red; k->repaint(); }
            continue;
        }
        for (auto& k : col->knobs) k->setVisible (! hybrid);
        for (auto& k : col->hKnobs) k->setVisible (hybrid);
        if (col->alt != nullptr) col->alt->setVisible (! hybrid);
        col->name.setButtonText (proc.drumVoiceName (col->voice));
    }
    repaint (stepTitleArea);
}

void DrumView::selectColumn (int column)
{
    selected = juce::jlimit (0, (int) cols.size() - 1, column);
    for (int c = 0; c < (int) cols.size(); ++c)
        cols[(size_t) c]->name.setToggleState (c == selected, juce::dontSendNotification);
    cells.repaint();
    repaint (stepTitleArea);
}

void DrumView::refresh()
{
    if (proc.isDrumHybrid() != shownHybrid) showMachine (proc.isDrumHybrid());
    const auto& pat = proc.getSequencer().pattern();
    for (int c = 0; c < (int) cols.size(); ++c)
    {
        auto& col = *cols[(size_t) c];
        if (col.voice >= 0) col.name.setButtonText (proc.drumVoiceName (col.voice));
        auto& pm = const_cast<seq::Pattern&> (pat);
        const int li = laneForColumn (pm, c, false);
        col.mute.setToggleState (li >= 0 && pat.lanes[(size_t) li].mute, juce::dontSendNotification);
        col.solo.setToggleState (li >= 0 && pat.lanes[(size_t) li].solo, juce::dontSendNotification);
    }
    if (pat.length != shownLength)
    {
        // a new, shorter pattern: back to a view that shows some of it
        if (stepView * barsPerView * 16 >= pat.length) stepView = 0;   // (one bar: a step past the end lengthened it)
        shownLength = pat.length;
    }
    refreshStepView();
    groove.refresh();
    channel.setValue (proc.drumChannel.load());
    cells.repaint();
    repaint (stepTitleArea);
}

void DrumView::tick()
{
    if (const int v = proc.getSequencerVersion(); v != lastVersion)
    {
        lastVersion = v;
        refresh();
    }
    if (barsPerView == 1)
        if (const int bar = barPager.followBar (proc.getSequencer().getStep(), proc.getSequencer().pattern().length); bar >= 0)
            showStepView (bar);
    if (proc.isDrumHybrid() != shownHybrid) showMachine (proc.isDrumHybrid());
    // Cutoff knob moved: with Rec on (and playing) it records into the pattern; playing without Rec
    // it takes over from the automation (Auto off)
    if (auto* cutParam = s.getParameter ("drum_flt_cutoff"))
    {
        const float cut = cutParam->getValue();
        if (lastCutoff >= 0.0f && std::abs (cut - lastCutoff) > 1.0e-4f && proc.getSequencer().isRunning())
        {
            bool wrote = false;
            const int v = juce::roundToInt (cut * 255.0f);
            const SliceLabProcessor::HistoryEdit history (proc);
            proc.editSequencer ([&wrote, v] (seq::Sequencer& sq) { wrote = sq.recordCutoff (v); });
            if (wrote) cells.repaint();
            else if (proc.getSequencer().pattern().hasCutoff())
                if (auto* a = s.getParameter ("drum_flt_auto"); a != nullptr && a->getValue() > 0.5f) a->setValueNotifyingHost (0.0f);
        }
        lastCutoff = cut;
    }
    for (auto& col : cols)
    {
        if (col->voice < 0) continue;
        const uint32_t h = proc.getDrumHitCount (col->voice);
        if (h != col->lastHits) { col->lastHits = h; col->flash = 5; repaint (col->area); }
        else if (col->flash > 0 && --col->flash == 0) repaint (col->area);
        // the alt switch renames the voice
        const auto name = proc.drumVoiceName (col->voice);
        if (col->name.getButtonText() != name) { col->name.setButtonText (name); repaint (stepTitleArea); }
    }
    // Step mode: the pads pressed, and the steps of the pad bank on show
    padSteps.setToggleState (isStepMode(), juce::dontSendNotification);
    if (isStepMode())
    {
        const int bank = proc.padBank.load();
        if (bank != lastBank && lastBank >= 0) setPadBar (bank);   // bank A-H: bars 1-8
        lastBank = bank;
        if (const uint32_t padsDown = proc.takeDrumStepPads())
            for (int pad = 0; pad < 16; ++pad)
                if ((padsDown & (1u << pad)) != 0) stepPad (pad);
    }
    else
    {
        lastBank = -1;
        proc.takeDrumStepPads();
    }
    cells.tick();
}

void DrumView::setBarsPerView (int bars)
{
    bars = bars <= 1 ? 1 : bars <= 4 ? 4 : 8;
    if (bars == barsPerView) return;
    for (auto& b : pages) b.setVisible (bars != 1);
    barPager.setVisible (bars == 1);
    stepView = stepView * barsPerView / bars;   // the same first bar stays on show (as near as it can)
    barsPerView = bars;
    resized();
    refresh();
}

void DrumView::showStepView (int view)
{
    stepView = juce::jlimit (0, seq::kMaxSteps / (16 * barsPerView) - 1, view);
    if (padBar / barsPerView != stepView) padBar = stepView * barsPerView;   // the pads follow the bars on show
    markPadBar();
    refreshStepView();
}

void DrumView::refreshStepView()
{
    const auto& pat = proc.getSequencer().pattern();
    const int views = seq::kMaxSteps / (16 * barsPerView);   // 16 bars: 2 views of 8, or 4 of 4
    stepView = juce::jlimit (0, views - 1, stepView);
    std::vector<int> shown;
    for (int b = 0; b < barsPerView; ++b) shown.push_back (stepView * barsPerView + b);
    if (cells.pages != shown)
    {
        cells.pages = std::move (shown);
        cells.repaint();
    }
    const int len = juce::jlimit (1, seq::kMaxSteps, pat.length);
    const int bars = (len + 15) / 16;
    if (barsPerView == 1)
    {
        barPager.set (stepView, bars, pat.stepSize == seq::sixteenth);
        return;
    }
    for (int i = 0; i < 4; ++i)
    {
        auto& b = pages[(size_t) i];
        b.setVisible (i < views);
        if (i >= views) continue;
        const int first = i * barsPerView + 1, last = first + barsPerView - 1;
        b.setButtonText (pat.stepSize == seq::sixteenth ? "Bars " + juce::String (first) + "-" + juce::String (last)
                                                        : juce::String ((first - 1) * 16 + 1) + "-" + juce::String (last * 16));
        b.setToggleState (i == stepView, juce::dontSendNotification);
        b.setTooltip ("Show bars " + juce::String (first) + "-" + juce::String (last) + " of the pattern ("
                      + juce::String (bars) + (bars == 1 ? " bar" : " bars")
                      + " long). Bars past its end are greyed out: turn a step on there to make the pattern longer.");
    }
    // two views (the plugin): each button takes half the room
    if (views == 2 && pages[0].getWidth() > 0)
    {
        const auto area = pages[0].getBounds().getUnion (pages[3].getBounds());
        pages[0].setBounds (area.withWidth (area.getWidth() / 2 - 2));
        pages[1].setBounds (area.withTrimmedLeft (area.getWidth() / 2 + 2));
    }
}

void DrumView::setStepMode (bool on)
{
    proc.drumStepMode = on;
    proc.takeDrumStepPads();
    lastBank = -1;
    padSteps.setToggleState (on, juce::dontSendNotification);
    if (on) padBar = stepView * barsPerView;   // the first bar on show (as on the Seq page); bank keys pick another
    markPadBar();
    if (onStatus) onStatus (on ? "Pads program steps: pads 1-16 are the selected voice's steps in bar " + juce::String (padBar + 1)
                                     + " (bank keys: another bar)"
                               : juce::String ("Pads play the voices"), false);
}

void DrumView::markPadBar()
{
    const int mark = isStepMode() ? padBar : -1;
    if (cells.padPage != mark) { cells.padPage = mark; cells.repaint(); }
}

void DrumView::setPadBar (int bar)
{
    padBar = juce::jlimit (0, seq::kMaxSteps / 16 - 1, bar);
    if (padBar / barsPerView != stepView) showStepView (padBar / barsPerView);   // its bar on show
    markPadBar();
    if (onStatus && isStepMode())
        onStatus ("Pads program bar " + juce::String (padBar + 1) + " (steps " + juce::String (padBar * 16 + 1) + "-"
                  + juce::String (padBar * 16 + 16) + ")", false);
}

void DrumView::movePadBar (int delta) { setPadBar (padBar + delta); }

void DrumView::stepPad (int pad)
{
    if (pad < 0 || pad >= 16) return;
    // a bank change not seen by tick() yet: bank A-H is bar 1-8, as there
    if (const int bank = proc.padBank.load(); bank != lastBank && lastBank >= 0) { lastBank = bank; setPadBar (bank); }
    const int step = padBar * 16 + pad;   // any of the 256 steps (16 bars)
    const SliceLabProcessor::HistoryEdit history (proc);
    if (padBar / barsPerView != stepView) showStepView (padBar / barsPerView);   // the pad bar on show
    cells.toggleStep (step);   // a step past the end lengthens the pattern to reach it
    refresh();
    if (step >= proc.getSequencer().pattern().length) return;   // no pattern slot free (onNoPatternSlot says so)
    // hear the voice when its step goes on
    const auto& pat = proc.getSequencer().pattern();
    const int li = laneForColumn (const_cast<seq::Pattern&> (pat), selected, false);
    const int voice = cols[(size_t) selected]->voice;
    if (voice >= 0 && li >= 0 && pat.lanes[(size_t) li].steps[(size_t) step].on) proc.drumUiHit (voice);
}

void DrumView::mouseDown (const juce::MouseEvent& e)
{
    const auto pos = e.getEventRelativeTo (this).getPosition();
    for (int c = 0; c < (int) cols.size(); ++c)
        if (cols[(size_t) c]->area.contains (pos))
        {
            if (c != selected) selectColumn (c);
            return;
        }
}

juce::String DrumView::knobParamFor (int slot) const
{
    static const juce::StringArray slotLabels[numKnobSlots] = { { "Level" }, { "Tune" }, { "Tone", "Attack" }, { "Decay" },
                                                                { "Snappy", "Length", "Volume" } };
    if (slot < 0 || slot >= numKnobSlots) return {};
    const auto& col = *cols[(size_t) selected];
    const auto& knobs = shownHybrid && col.voice >= 0 ? col.hKnobs : col.knobs;
    for (const auto& k : knobs)
        if (slotLabels[slot].contains (k->getLabel(), true)) return k->getParamId();
    return {};
}

juce::RangedAudioParameter* DrumView::channelParam (const juce::String& which) const
{
    const int v = cols[(size_t) selected]->voice;
    if (v < 0) return nullptr;
    const auto& col = *cols[(size_t) selected];
    if (which == "alt" && (col.alt == nullptr || shownHybrid)) return nullptr;
    if (which == "send" && col.send == nullptr) return nullptr;
    return s.getParameter ("drum_" + DrumSynth::voiceId (v) + "_" + which);
}

bool DrumView::pressChannelButton (const juce::String& which)
{
    auto& col = *cols[(size_t) selected];
    if (which == "solo" && col.voice < 0) return false;
    if (which == "mute" || which == "solo")
    {
        const SliceLabProcessor::HistoryEdit history (proc);
        toggleLaneFlag (selected, which == "solo");
        refresh();
        return true;
    }
    auto* p = channelParam (which);
    if (p == nullptr) return false;
    const SliceLabProcessor::HistoryEdit history (proc);
    p->beginChangeGesture();
    p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f);
    p->endChangeGesture();
    return true;
}

int DrumView::channelButtonState (const juce::String& which) const
{
    const auto& col = *cols[(size_t) selected];
    if (which == "mute") return col.mute.getToggleState() ? 1 : 0;
    if (which == "solo") return col.voice < 0 ? -1 : col.solo.getToggleState() ? 1 : 0;
    auto* p = channelParam (which);
    return p == nullptr ? -1 : p->getValue() > 0.5f ? 1 : 0;
}

juce::Rectangle<int> DrumView::addSection (juce::Rectangle<int> area, const juce::String& title)
{
    sections.push_back ({ area, title });
    return area.reduced (10, 0).withTrimmedTop (26).withTrimmedBottom (8);
}

void DrumView::resized()
{
    sections.clear();
    auto r = getLocalBounds().reduced (10, 8);
    constexpr int gap = 8;

    // bottom: the step row for the voice selected
    auto stepsArea = r.removeFromBottom (juce::jlimit (150, 220, r.getHeight() * 24 / 100));
    r.removeFromBottom (gap);
    {
        auto inner = addSection (stepsArea, {});
        stepTitleArea = stepsArea.withHeight (26);
        auto top = stepsArea.reduced (10, 0).withHeight (26).withTrimmedTop (3).withTrimmedBottom (1);
        top.removeFromLeft (230);
        clearLane.setBounds (top.removeFromRight (64));
        top.removeFromRight (10);
        padSteps.setBounds (top.removeFromRight (96));
        top.removeFromRight (10);
        if (barsPerView == 1) barPager.setBounds (top.removeFromRight (juce::jmin (320, top.getWidth() / 2)));
        else layoutPages (pages, top.removeFromRight (juce::jmin (260, top.getWidth() / 2)));
        refreshStepView();
        top.removeFromRight (10);
        editMode.setBounds (top.removeFromRight (juce::jmin (480, top.getWidth())));
        inner.removeFromTop (6);
        cells.setBounds (inner);
    }

    // middle: FX bus and groove
    auto fxRow = r.removeFromBottom (juce::jlimit (112, 150, r.getHeight() * 26 / 100));
    r.removeFromBottom (gap);
    {
        const int unit = (fxRow.getWidth() - 2 * gap) / 11;
        auto wd = fxRow.removeFromLeft (unit * 3);
        fxRow.removeFromLeft (gap);
        auto flt = fxRow.removeFromLeft (unit * 3);
        fxRow.removeFromLeft (gap);
        {
            auto inner = addSection (wd, "Wave Designer");
            auto a = inner.removeFromLeft (inner.getWidth() / 2);
            wdAttack.setBounds (a.withSizeKeepingCentre (juce::jmin (a.getWidth(), 100), juce::jmin (a.getHeight(), 110)));
            wdSustain.setBounds (inner.withSizeKeepingCentre (juce::jmin (inner.getWidth(), 100), juce::jmin (inner.getHeight(), 110)));
        }
        {
            auto inner = addSection (flt, "Filter");
            fltOn.setBounds (flt.getRight() - 10 - 50, flt.getY() + 4, 50, 20);
            fltType.setBounds (flt.getRight() - 10 - 50 - 8 - 80, flt.getY() + 4, 80, 20);
            fltAuto.setBounds (fltType.getX() - 8 - 50, flt.getY() + 4, 50, 20);
            auto a = inner.removeFromLeft (inner.getWidth() / 2);
            cutoff.setBounds (a.withSizeKeepingCentre (juce::jmin (a.getWidth(), 100), juce::jmin (a.getHeight(), 110)));
            reso.setBounds (inner.withSizeKeepingCentre (juce::jmin (inner.getWidth(), 100), juce::jmin (inner.getHeight(), 110)));
        }
        auto inner = addSection (fxRow, "Groove");
        groove.setBounds (inner.withSizeKeepingCentre (inner.getWidth(), juce::jmin (inner.getHeight(), 52)));
    }

    // top: the voices
    {
        auto inner = addSection (r, "Voices");
        machine.setBounds (r.getRight() - 10 - 160, r.getY() + 4, 160, 20);
        midiMap.setBounds (machine.getX() - 8 - 188, r.getY() + 4, 188, 20);
        const int n = (int) cols.size();
        const int w = inner.getWidth() / n;
        int maxKnobs = 0;
        for (auto& col : cols) maxKnobs = juce::jmax (maxKnobs, (int) col->knobs.size(), (int) col->hKnobs.size());
        constexpr int knobTextH = 34, minKnobDial = 40;     // a ParamKnob's label and value rows; the smallest dial we want
        for (int c = 0; c < n; ++c)
        {
            auto& col = *cols[(size_t) c];
            auto a = c == n - 1 ? inner : inner.removeFromLeft (w);
            col.area = a;
            a = a.reduced (3, 0);
            // mute and solo sit at the top of each channel, above the voice name
            auto ms = a.removeFromTop (22);
            col.mute.setBounds (ms.removeFromLeft (ms.getWidth() / 2).reduced (1, 0));
            col.solo.setBounds (ms.reduced (1, 0));
            a.removeFromTop (4);
            col.name.setBounds (a.removeFromTop (26));
            a.removeFromTop (4);
            if (col.send != nullptr) col.send->setBounds (a.removeFromBottom (22));
            a.removeFromBottom (4);
            auto altArea = a.removeFromBottom (22);
            if (col.alt != nullptr) col.alt->setBounds (altArea);
            a.removeFromBottom (4);
            // the knobs in a column, on rows that line up across the voices. Where the column is
            // too short for that (the touch layout), two to a row, so each knob keeps a usable size.
            const int slots = juce::jmax (4, maxKnobs);
            const int perRow = a.getHeight() / slots - knobTextH < minKnobDial && a.getWidth() >= 2 * minKnobDial ? 2 : 1;
            const int rows = (slots + perRow - 1) / perRow;
            const int kh = juce::jmin (a.getHeight() / rows, 96);
            const int kw = a.getWidth() / perRow;
            auto place = [&] (std::vector<std::unique_ptr<ParamKnob>>& knobs)
            {
                for (size_t i = 0; i < knobs.size(); ++i)
                    knobs[i]->setBounds (a.getX() + (int) (i % (size_t) perRow) * kw,
                                         a.getY() + (int) (i / (size_t) perRow) * kh, kw, kh);
            };
            place (col.knobs);
            place (col.hKnobs);
        }
    }
}

void DrumView::paint (juce::Graphics& g)
{
    for (const auto& sec : sections)
    {
        g.setColour (theme::header);
        g.fillRoundedRectangle (sec.area.toFloat(), theme::corner (5.0f));
        g.setColour (theme::divider);
        g.drawRoundedRectangle (sec.area.toFloat().reduced (0.5f), theme::corner (5.0f), 1.0f);
        g.setColour (theme::textSoft);
        g.setFont (theme::font (14.0f, true));
        g.drawText (sec.title.toUpperCase(), sec.area.reduced (10, 0).withHeight (26), juce::Justification::centredLeft);
    }

    // step row title: whose steps these are
    const auto& col = *cols[(size_t) selected];
    g.setColour (theme::textSoft);
    g.setFont (theme::font (14.0f, true));
    g.drawText ((EditMode) editMode.getSelected() == EditMode::cutoff
                    ? juce::String ("STEPS  ") + juce::String::fromUTF8 ("\xc2\xb7  ") + "FILTER AUTOMATION"
                    : "STEPS  " + juce::String::fromUTF8 ("\xc2\xb7  ") + col.name.getButtonText().toUpperCase(),
                stepTitleArea.reduced (10, 0), juce::Justification::centredLeft);

    // voice column dividers and hit lights
    for (int c = 0; c < (int) cols.size(); ++c)
    {
        const auto& cl = *cols[(size_t) c];
        if (c > 0)
        {
            g.setColour (theme::divider);
            g.drawVerticalLine (cl.area.getX(), (float) cl.area.getY(), (float) cl.area.getBottom());
        }
        if (cl.voice >= 0)
        {
            const auto led = juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ (float) cl.area.getRight() - 9.0f, (float) cl.area.getY() - 13.0f });
            g.setColour (cl.flash > 0 ? theme::marker : theme::control);
            g.fillEllipse (led);
        }
    }
}

//==============================================================================
SequencerView::Row::Row (SequencerView& o, int l) : owner (o), lane (l), cells (o.proc), length ({})
{
    name.setTooltip (owner.showsPatternSlots() ? "Touch to select this lane (Pad steps programs it); touch again to change its sound, clear it or remove it"
                                               : "Click to change the sound, clear the steps or remove the lane");
    name.setColour (juce::TextButton::buttonOnColourId, theme::pale);
    name.setColour (juce::TextButton::textColourOnId, theme::paleText);
    name.onClick = [this]
    {
        if (owner.showsPatternSlots() && owner.selectedLane != lane) owner.selectLane (lane);
        else owner.showLaneMenu (lane);
    };
    styleSmall (mute, theme::orange);
    styleSmall (solo, theme::marker);
    mute.setTooltip ("Mute this lane");
    solo.setTooltip ("Solo this lane (only soloed lanes play)");
    mute.onClick = [this] { owner.proc.editSequencer ([this] (seq::Sequencer& s) { if (lane < (int) s.pattern().lanes.size()) { auto& l = s.pattern().lanes[(size_t) lane]; l.mute = ! l.mute; } }); };
    solo.onClick = [this] { owner.proc.editSequencer ([this] (seq::Sequencer& s) { if (lane < (int) s.pattern().lanes.size()) { auto& l = s.pattern().lanes[(size_t) lane]; l.solo = ! l.solo; } }); };
    cells.mode = [this] { return (EditMode) owner.editMode.getSelected(); };
    cells.laneOf = [this] (seq::Pattern& p, bool) { return lane < (int) p.lanes.size() ? lane : -1; };
    cells.onMovedPattern = [this] (int from, int to) { owner.reportMovedPattern (from, to); };
    length.setRange (0, seq::kMaxSteps, 1);
    length.textFromValue = [] (double v) { return v < 0.5 ? juce::String ("Pat") : juce::String (juce::roundToInt (v)); };
    length.setTooltip ("This lane's own length in steps (Pat = the pattern's). Shorter lanes loop on their own, for polyrhythms.");
    length.onChange = [this]
    {
        owner.proc.editSequencer ([this, v = juce::roundToInt (length.getValue())] (seq::Sequencer& s)
        {
            if (lane < (int) s.pattern().lanes.size()) s.pattern().lanes[(size_t) lane].length = v;
        });
    };
    for (juce::Component* c : { (juce::Component*) &name, (juce::Component*) &mute, (juce::Component*) &solo, (juce::Component*) &cells })
        addAndMakeVisible (c);
    addAndMakeVisible (length);
}

void SequencerView::Row::resized()
{
    auto r = getLocalBounds().reduced (0, 3);
    const auto top = [&] (juce::Rectangle<int> b) { return b.withHeight (rowHeight - 6); };   // the lane's controls stay one row tall
    name.setBounds (top (r.removeFromLeft (nameWidth - 8)));
    r.removeFromLeft (8);
    auto ms = top (r.removeFromLeft (msWidth));
    mute.setBounds (ms.removeFromLeft (msWidth / 2).reduced (1, 0));
    solo.setBounds (ms.reduced (1, 0));
    length.setBounds (top (r.removeFromRight (lengthWidth - 8)));
    r.removeFromRight (8);
    r.removeFromLeft (8);
    cells.setBounds (r);
}

void SequencerView::Row::paint (juce::Graphics& g)
{
    g.setColour (theme::divider.withAlpha (0.5f));
    g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
}

SequencerView::SequencerView (SliceLabProcessor& p) : proc (p), groove (p)
{
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
    addLane.setTooltip ("Add a lane. Choosing a different instrument opens a separate pattern.");
    addLane.onClick = [this]
    {
        juce::PopupMenu m;
        addSoundItems (m);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addLane), [this] (int r) { if (r > 0) applySound (-1, r); });
    };
    addAndMakeVisible (addLane);
    editMode.setTooltip ("What clicking a step does: turn it on/off, accent it, make it play by chance (Prob), "
                         "add a grace hit (Flam), repeat it 2, 4 or 8 times, or make it one of a random pick (Rand: "
                         "of the voices with Rand on a step, one plays, chosen at random each time)");
    editMode.onChange = [this] (int) { for (auto& r : rows) r->cells.repaint(); };
    addAndMakeVisible (editMode);
    const char* pageNames[] { "1-16", "17-32", "33-48", "49-64" };
    for (int i = 0; i < 4; ++i)
    {
        pages[(size_t) i].setButtonText (pageNames[i]);
        pages[(size_t) i].setColour (juce::TextButton::buttonOnColourId, theme::pale);
        pages[(size_t) i].setColour (juce::TextButton::textColourOnId, theme::paleText);
        pages[(size_t) i].onClick = [this, i]
        {
            const auto before = shownPages;
            clickPage (shownPages, i, proc.getSequencer().pattern().length);
            // Pad steps: the pads go with the screen: to the bar just brought into view, or to the
            // first one still shown when theirs was hidden
            if (isStepMode() && showsPatternSlots())
            {
                const auto added = std::find_if (shownPages.begin(), shownPages.end(),
                                                 [&before] (int b) { return std::find (before.begin(), before.end(), b) == before.end(); });
                if (added != shownPages.end()) setPadBar (*added);
                else if (std::find (shownPages.begin(), shownPages.end(), padBar) == shownPages.end()) setPadBar (shownPages.front());
            }
            refresh();
        };
        addAndMakeVisible (pages[(size_t) i]);
    }
    addAndMakeVisible (groove);
    padSteps.setClickingTogglesState (true);
    padSteps.setTooltip ("Pads program steps: pads 1-16 turn the selected lane's steps on and off, "
                         "in one bar: pad banks A-H pick bars 1-8, and the panel's bank keys step through all 16. "
                         "Off: the pads play as usual.");
    padSteps.setColour (juce::TextButton::buttonOnColourId, theme::marker);
    padSteps.setColour (juce::TextButton::textColourOnId, theme::markerText);
    padSteps.onClick = [this] { setStepMode (padSteps.getToggleState()); };
    addChildComponent (padSteps);
}

void SequencerView::showPatternSlots (bool show)
{
    if (show == showsPatternSlots()) return;
    if (show)
    {
        slots = std::make_unique<PatternSlots> (proc);
        slots->onStatus = [this] (const juce::String& m, bool err) { if (onStatus) onStatus (m, err); };
        addAndMakeVisible (*slots);
    }
    else
    {
        slots.reset();
        setStepMode (false);
    }
    padSteps.setVisible (show);
    rows.clear();   // their name buttons' tooltips and clicks depend on it
    rebuildRows();
    resized();
    refresh();
}

void SequencerView::selectLane (int lane)
{
    const int n = (int) proc.getSequencer().pattern().lanes.size();
    selectedLane = juce::jlimit (0, juce::jmax (0, n - 1), lane);
    laneSelectedIn = proc.getSequencer().current.load();
    for (int i = 0; i < (int) rows.size(); ++i)
        rows[(size_t) i]->name.setToggleState (showsPatternSlots() && i == selectedLane, juce::dontSendNotification);
    markPadBar();
    if (showsPatternSlots() && selectedLane < n && onStatus)
        onStatus (seq_ui::laneName (proc, proc.getSequencer().pattern().lanes[(size_t) selectedLane])
                      + (isStepMode() ? ": the pads program its steps" : " selected (Pad steps: the pads program it)"), false);
}

void SequencerView::setStepMode (bool on)
{
    proc.seqStepMode = on;
    proc.takeSeqStepPads();
    lastBank = -1;
    padSteps.setToggleState (on, juce::dontSendNotification);
    if (on && ! shownPages.empty()) padBar = shownPages.front();   // the first bar on show; bank keys pick another
    padBarPastEnd = false;
    markPadBar();
    if (! showsPatternSlots() || onStatus == nullptr) return;
    const auto& lanes = proc.getSequencer().pattern().lanes;
    const auto name = selectedLane < (int) lanes.size() ? seq_ui::laneName (proc, lanes[(size_t) selectedLane]) : juce::String ("the selected lane");
    onStatus (on ? "Pads program steps: pads 1-16 are " + name + "'s steps in bar " + juce::String (padBar + 1) + " (bank keys: another bar)"
                 : juce::String ("Pads play as usual"), false);
}

void SequencerView::movePadBar (int delta) { setPadBar (padBar + delta); }

void SequencerView::showPadBar()
{
    const int length = proc.getSequencer().pattern().length;
    if (padBar * 16 >= length) return;   // past the end: a pad there makes the pattern longer, then it shows
    if ((length + 15) / 16 > 4) shownPages = { padBar };   // one bar at a time
    else if (std::find (shownPages.begin(), shownPages.end(), padBar) == shownPages.end())
    {
        shownPages.push_back (padBar);   // alongside the bars already on show
        std::sort (shownPages.begin(), shownPages.end());
    }
}

void SequencerView::markPadBar()
{
    for (int i = 0; i < (int) rows.size(); ++i)
    {
        const int mark = isStepMode() && showsPatternSlots() && i == selectedLane ? padBar : -1;
        if (rows[(size_t) i]->cells.padPage != mark) { rows[(size_t) i]->cells.padPage = mark; rows[(size_t) i]->cells.repaint(); }
    }
}

void SequencerView::setPadBar (int bar)
{
    padBar = juce::jlimit (0, seq::kMaxSteps / 16 - 1, bar);
    padBarPastEnd = padBar * 16 >= proc.getSequencer().pattern().length;
    showPadBar();
    refresh();
    if (onStatus && isStepMode())
        onStatus ("Pads program bar " + juce::String (padBar + 1) + " (steps " + juce::String (padBar * 16 + 1) + "-"
                  + juce::String (padBar * 16 + 16) + ")", false);
}

void SequencerView::stepPad (int pad)
{
    if (pad < 0 || pad >= 16) return;
    // a bank change not seen by tick() yet: bank A-H is bar 1-8, as there
    if (const int bank = proc.padBank.load(); bank != lastBank && lastBank >= 0) { lastBank = bank; setPadBar (bank); }
    const int step = padBar * 16 + pad;   // any of the 256 steps (16 bars)
    const auto& pat = proc.getSequencer().pattern();
    if (selectedLane >= (int) pat.lanes.size()) return;
    const SliceLabProcessor::HistoryEdit history (proc);
    // a step past the end makes the pattern longer, a page of 16 at a time
    if (step >= pat.length)
        proc.editSequencer ([step] (seq::Sequencer& s) { s.pattern().length = juce::jmax (s.pattern().length, (step / 16 + 1) * 16); });
    padBarPastEnd = false;
    showPadBar();   // the bar on show, with the others shown (or alone, one bar at a time)
    refresh();
    if (selectedLane >= (int) rows.size()) return;
    rows[(size_t) selectedLane]->cells.toggleStep (step);
    // hear a drum voice when its step goes on
    const auto& now = proc.getSequencer().pattern();
    if (selectedLane < (int) now.lanes.size())
        if (const auto& l = now.lanes[(size_t) selectedLane]; l.kind == seq::LaneKind::drum && l.steps[(size_t) step].on)
            proc.drumUiHit (l.index);
}

void SequencerView::addSoundItems (juce::PopupMenu& m)
{
    juce::PopupMenu drums;
    for (int v = 0; v < DrumSynth::numVoices; ++v)
        drums.addItem (100 + v, proc.drumVoiceName (v));
    m.addSubMenu ("Drums", drums);
    m.addItem (50, "Bass (notes for the bass synth)");


    for (int t = 0; t < proc.getNumTracks(); ++t)
    {
        juce::PopupMenu pads;
        const auto& tr = proc.getTrack (t);
        for (int pad = 0; pad < slicelab::Track::numPads; ++pad)
            if (tr.padHasChop (pad))
                pads.addItem (10000 + t * 200 + pad, "Pad " + seq_ui::padName (pad) + "  (chop " + juce::String (tr.padChop[(size_t) pad] + 1) + ")");
        m.addSubMenu ("Track: " + tr.name, pads, pads.getNumItems() > 0);
    }
}

void SequencerView::applySound (int lane, int id)
{
    seq::Lane proto;
    if (id >= 10000)
    {
        const int t = (id - 10000) / 200;
        if (t >= proc.getNumTracks()) return;
        proto.kind = seq::LaneKind::trackPad;
        proto.trackUid = proc.getTrack (t).uid;
        proto.index = (id - 10000) % 200;
    }
    else if (id >= 100)  { proto.kind = seq::LaneKind::drum; proto.index = id - 100; }
    else if (id == 50)   { proto.kind = seq::LaneKind::bass; proto.index = 0; }
    else return;

    bool full = false;
    int from = -1, to = -1;
    proc.editSequencer ([lane, proto, &full, &from, &to] (seq::Sequencer& s)
    {
        const int previous = s.current.load();
        from = previous;
        const auto& existing = s.pattern().lanes;
        if (lane >= (int) existing.size()) return;
        const auto instrument = seq::instrumentOf (proto.kind, proto.trackUid);
        // Look up the lane before choosing a slot, since an empty pattern may lose its default lanes.
        const auto old = lane < 0 ? std::optional<seq::Instrument>{}
                                 : std::optional (seq::instrumentOf (existing[(size_t) lane].kind, existing[(size_t) lane].trackUid));
        full = ! s.selectInstrumentPattern (instrument);
        if (full) return;
        to = s.current.load();
        auto& lanes = s.pattern().lanes;
        if (previous == s.current.load() && old == instrument && lane < (int) lanes.size()
            && seq::instrumentOf (lanes[(size_t) lane].kind, lanes[(size_t) lane].trackUid) == instrument)
            lanes[(size_t) lane].index = proto.index;
        else if (lanes.size() < (size_t) seq::kMaxLanes)
        {
            if (proto.kind == seq::LaneKind::drum && seq_ui::findDrumLane (s.pattern(), proto.index) >= 0) return;
            lanes.push_back (proto);
        }
    });
    if (full && onStatus) onStatus ("Free a pattern slot before adding another instrument.", true);
    else if (to >= 0 && to != from) reportMovedPattern (from, to);
}

void SequencerView::reportMovedPattern (int from, int to)
{
    // one instrument per pattern: say so when an edit had to start a new one, so it's clear which
    // pattern to place on the Grid (the edit isn't in the pattern that was on screen)
    if (onStatus)
        onStatus ("Pattern " + juce::String (from + 1) + " holds another instrument, so this went into a new Pattern "
                  + juce::String (to + 1) + ". Place Pattern " + juce::String (to + 1) + " on its own row in the Grid.", false);
}

void SequencerView::showLaneMenu (int lane)
{
    const auto& lanes = proc.getSequencer().pattern().lanes;
    if (lane >= (int) lanes.size()) return;
    const bool sound = lanes[(size_t) lane].isSound();
    juce::PopupMenu m, change;
    if (sound)
    {
        addSoundItems (change);
        m.addSubMenu ("Change sound", change);
    }
    m.addItem (1, "Clear steps");
    m.addItem (2, "Remove lane");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (rows[(size_t) lane]->name), [this, lane] (int r)
    {
        if (r >= 50) { applySound (lane, r); return; }
        if (r <= 0) return;
        proc.editSequencer ([lane, r] (seq::Sequencer& s)
        {
            auto& lanes = s.pattern().lanes;
            if (lane >= (int) lanes.size()) return;
            if (r == 1) lanes[(size_t) lane].clear();
            else lanes.erase (lanes.begin() + lane);
        });
    });
}

void SequencerView::rebuildRows()
{
    const int n = (int) proc.getSequencer().pattern().lanes.size();
    while ((int) rows.size() > n) rows.pop_back();
    while ((int) rows.size() < n)
    {
        rows.push_back (std::make_unique<Row> (*this, (int) rows.size()));
        content.addAndMakeVisible (*rows.back());
    }
    layoutRows();
}

void SequencerView::layoutRows()
{
    const int w = viewport.getMaximumVisibleWidth();
    // with several pages on, each lane's row grows a row of steps per page
    const int h = rowHeight + ((int) shownPages.size() - 1) * subRowHeight;
    content.setSize (w, (int) rows.size() * h + 4);
    for (int i = 0; i < (int) rows.size(); ++i)
        rows[(size_t) i]->setBounds (0, i * h, w, h);
}

void SequencerView::refresh()
{
    const auto& pat = proc.getSequencer().pattern();
    if (rows.size() != pat.lanes.size()) rebuildRows();
    const auto before = shownPages;
    clampPages (shownPages, pat.length);
    const bool relayout = before.size() != shownPages.size() || rows.empty() || rows.front()->cells.pages.size() != shownPages.size();
    for (int i = 0; i < (int) rows.size(); ++i)
    {
        auto& row = *rows[(size_t) i];
        const auto& l = pat.lanes[(size_t) i];
        row.name.setButtonText (seq_ui::laneName (proc, l));
        row.mute.setToggleState (l.mute, juce::dontSendNotification);
        row.solo.setToggleState (l.solo, juce::dontSendNotification);
        row.solo.setVisible (l.isSound());
        if (! row.length.isDragging()) row.length.setValue (l.length);
        row.cells.pages = shownPages;
        row.cells.repaint();
    }
    if (showsPatternSlots())
    {
        // another pattern: its first sound (not Accent) is selected
        if (const int current = proc.getSequencer().current.load(); current != laneSelectedIn)
        {
            laneSelectedIn = current;
            const auto sound = std::find_if (pat.lanes.begin(), pat.lanes.end(), [] (const seq::Lane& l) { return l.isSound(); });
            selectedLane = sound != pat.lanes.end() ? (int) (sound - pat.lanes.begin()) : 0;
            padBarPastEnd = false;   // its pads program a bar on show
        }
        if (selectedLane >= (int) pat.lanes.size()) selectedLane = juce::jmax (0, (int) pat.lanes.size() - 1);
        for (int i = 0; i < (int) rows.size(); ++i)
            rows[(size_t) i]->name.setToggleState (i == selectedLane, juce::dontSendNotification);
        padSteps.setToggleState (isStepMode(), juce::dontSendNotification);
        // the pads program a bar on show: after another pattern, a shorter one, or bars hidden (only a
        // bank key can pick a bar past the end, to make the pattern longer there)
        if (std::find (shownPages.begin(), shownPages.end(), padBar) == shownPages.end()
            && ! (padBarPastEnd && padBar * 16 >= pat.length))
        {
            padBar = shownPages.front();
            padBarPastEnd = false;
        }
        markPadBar();
    }
    if (relayout) layoutRows();
    addLane.setEnabled (pat.lanes.size() < (size_t) seq::kMaxLanes);
    refreshPages (pages, shownPages, pat.length, pat.stepSize);
    groove.refresh();
    repaint (gridHeader);
}

void SequencerView::tick()
{
    if (const int v = proc.getSequencerVersion(); v != lastVersion || proc.getProgramSwitchCount() != lastProgramSwitch)
    {
        lastVersion = v;
        lastProgramSwitch = proc.getProgramSwitchCount();
        refresh();
    }
    for (auto& r : rows) r->cells.tick();
    if (const double beat = proc.getSequencer().getSongBeat(); std::abs (beat - lastSongBeat) > 1.0e-6)
    {
        lastSongBeat = beat;
        repaint (songStrip);
    }
    if (slots != nullptr)
    {
        slots->tick();
        padSteps.setToggleState (isStepMode(), juce::dontSendNotification);
        if (isStepMode())
        {
            // the steps of the pad bank on show, and the pads pressed
            const int bank = proc.padBank.load();
            if (bank != lastBank && lastBank >= 0) setPadBar (bank);   // bank A-H: bars 1-8
            lastBank = bank;
            if (const uint32_t padsDown = proc.takeSeqStepPads())
                for (int pad = 0; pad < 16; ++pad)
                    if ((padsDown & (1u << pad)) != 0) stepPad (pad);
        }
        else lastBank = -1;
    }
}

void SequencerView::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    bottomArea = r.removeFromBottom (64);
    r.removeFromBottom (8);
    {
        auto b = bottomArea.reduced (10, 6);
        auto top = b;
        editMode.setBounds (top.removeFromLeft (juce::jmin (420, top.getWidth() / 3)).withSizeKeepingCentre (juce::jmin (420, top.getWidth() / 3), 30));
        top.removeFromLeft (12);
        layoutPages (pages, top.removeFromLeft (240).withSizeKeepingCentre (240, 30));
        refreshPages (pages, shownPages, proc.getSequencer().pattern().length, proc.getSequencer().pattern().stepSize);
        top.removeFromLeft (16);
        if (padSteps.isVisible())
        {
            padSteps.setBounds (top.removeFromLeft (96).withSizeKeepingCentre (96, 30));
            top.removeFromLeft (12);
        }
        groove.setBounds (top);
    }
    if (slots != nullptr)
    {
        slotArea = r.removeFromTop (theme::largeText ? 50 : 42);
        slots->setBounds (slotArea);
        r.removeFromTop (8);
    }
    songStrip = r.removeFromTop (18);
    r.removeFromTop (6);
    gridHeader = r.removeFromTop (22);
    auto addRow = r.removeFromBottom (36);
    r.removeFromBottom (4);
    addLane.setBounds (addRow.removeFromLeft (nameWidth - 8).reduced (0, 3));
    viewport.setBounds (r);
    layoutRows();
}

void SequencerView::paintSongStrip (juce::Graphics& g)
{
    const auto& sq = proc.getSequencer();
    const auto& song = sq.song;
    const double beat = sq.getSongBeat();
    auto r = songStrip.toFloat();

    // the position, as bar.beat, where the lane names are
    auto label = r.removeFromLeft ((float) nameWidth).withTrimmedRight (8.0f);
    g.setFont (theme::font (12.0f, true));
    g.setColour (beat >= 0.0 ? theme::text : theme::textDim);
    const juce::String where = beat >= 0.0
        ? "BAR " + juce::String ((int) (beat / seq::kBeatsPerBar) + 1) + "." + juce::String ((int) std::fmod (beat, seq::kBeatsPerBar) + 1)
        : juce::String ("SONG");
    g.drawText (where, label, juce::Justification::centredLeft);

    r.removeFromRight ((float) (lengthWidth + viewport.getScrollBarThickness()));
    if (! rows.empty())
    {
        // lined up with the step cells
        const auto& cells = rows.front()->cells;
        const float x = (float) getLocalPoint (&cells, juce::Point<int> (0, 0)).x;
        r = r.withLeft (x).withWidth ((float) cells.getWidth());
    }
    g.setColour (theme::bar);
    g.fillRoundedRectangle (r, theme::corner (3.0f));
    const int bars = juce::jmax (4, song.lengthBars(), song.loop ? song.loopEnd + 1 : 0,
                                 beat >= 0.0 ? (int) (beat / seq::kBeatsPerBar) + 1 : 0);
    const float bw = r.getWidth() / (float) bars;
    const auto xOf = [&] (double bar) { return r.getX() + (float) bar * bw; };

    if (song.loop)
    {
        g.setColour (theme::pale.withAlpha (0.12f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xOf (song.loopStart), r.getY(), xOf (song.loopEnd + 1), r.getBottom()));
    }
    // blocks: the pattern on screen bright, the rest faint
    const int cur = sq.patternIndex (sq.current.load());
    const bool work = sq.workPattern() != nullptr;
    for (const auto& row : song.rows)
        for (const auto& bk : row.blocks)
        {
            const bool mine = ! work && sq.patternIndex (bk.pattern) == cur;
            g.setColour (mine ? theme::orange.withAlpha (0.8f) : theme::control.brighter (0.15f));
            g.fillRoundedRectangle (juce::Rectangle<float>::leftTopRightBottom (xOf (bk.start) + 1.0f, r.getY() + 4.0f,
                                                                                xOf (bk.end()) - 1.0f, r.getBottom() - 4.0f),
                                    theme::corner (2.0f));
        }
    // bar lines, every 4 bars brighter when there's room
    for (int b = 1; b < bars; ++b)
    {
        if (bw < 6.0f && b % 4 != 0) continue;
        g.setColour (theme::outline.withAlpha (b % 4 == 0 ? 0.9f : 0.4f));
        g.fillRect (xOf (b) - 0.5f, r.getY() + 2.0f, 1.0f, r.getHeight() - 4.0f);
    }
    if (beat >= 0.0)
    {
        g.setColour (theme::red);
        g.fillRect (xOf (beat / seq::kBeatsPerBar) - 1.0f, r.getY(), 2.0f, r.getHeight());
    }
}

void SequencerView::paint (juce::Graphics& g)
{
    g.setColour (theme::bar);
    g.fillRoundedRectangle (bottomArea.toFloat(), theme::corner (5.0f));
    paintSongStrip (g);

    // step numbers above the grid, lined up with the cells
    if (! rows.empty())
    {
        const auto& cells = rows.front()->cells;
        const auto origin = getLocalPoint (&cells, juce::Point<int> (0, 0));
        g.setFont (theme::font (12.0f));
        for (int i = 0; i < 16; ++i)
        {
            auto cr = cells.getLocalBounds().toFloat();
            const float groupGap = 8.0f, gap = 3.0f;
            const float w = (cr.getWidth() - 3 * groupGap - 12 * gap) / 16.0f;
            const float x = (float) origin.x + i * (w + gap) + (i / 4) * (groupGap - gap);
            g.setColour (i % 4 == 0 ? theme::textSoft : theme::textDim);
            g.drawText (juce::String (shownPages.front() * 16 + i + 1), juce::Rectangle<float> (x, (float) gridHeader.getY(), w, (float) gridHeader.getHeight()),
                        juce::Justification::centred);
        }
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.0f, true));
        g.drawText ("LANE", gridHeader.withWidth (nameWidth), juce::Justification::centredLeft);
        g.drawText ("LENGTH", gridHeader.withLeft (gridHeader.getRight() - lengthWidth - viewport.getScrollBarThickness()),
                    juce::Justification::centredLeft);
    }
}
