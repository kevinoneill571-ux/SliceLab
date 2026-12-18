#include "GridView.h"

namespace
{
    const juce::Colour rowColours[] { juce::Colour (0xfff0997b), juce::Colour (0xff5dcaa5), juce::Colour (0xffafa9ec),
                                      juce::Colour (0xffed93b1), juce::Colour (0xff85b7eb), juce::Colour (0xff97c459),
                                      juce::Colour (0xfffac775), juce::Colour (0xfff09595) };
    // references, so they follow the skin
    const juce::Colour& loopColour = theme::pale;
    const juce::Colour& playhead = theme::red;
    const juce::Colour& selected = theme::orange;

    /** The row drop-downs use the small 11-12px type of the track column. */
    struct SmallCombo : theme::LookAndFeel
    {
        juce::Font getComboBoxFont (juce::ComboBox&) override { return theme::font (12.0f); }
    };

    juce::String patternName (int p) { return "Pattern " + juce::String (p + 1); }

    void styleKey (juce::TextButton& b)
    {
        b.setColour (juce::TextButton::buttonOnColourId, theme::pale);
        b.setColour (juce::TextButton::textColourOnId, theme::paleText);
    }

    /** Where a lane's hit sits up and down in a block (0 = bottom, 1 = top). */
    float laneHeight (const seq::Lane& l, const seq::Step& st)
    {
        switch (l.kind)
        {
            case seq::LaneKind::drum:   return 1.0f - (float) l.index / (float) (DrumSynth::numVoices - 1);
            case seq::LaneKind::bass:   return juce::jlimit (0.0f, 1.0f, (float) (st.note - 24) / 36.0f);
            case seq::LaneKind::chop:
            case seq::LaneKind::trackPad: return (float) (l.index % 16) / 15.0f;
            case seq::LaneKind::accent: break;
        }
        return 0.5f;
    }
}

//==============================================================================
GridView::TrackRow::TrackRow (GridView& o, int r) : owner (o), row (r)
{
    pattern.setTooltip ("Patterns of this track. Pick one, then click an empty bar on the row to place it.");
    pattern.onChange = [this]
    {
        if (pattern.getSelectedId() > 0 && row < (int) owner.chosen.size()) owner.chosen[(size_t) row] = pattern.getSelectedId() - 1;
    };
    pattern.setJustificationType (juce::Justification::centred);
    pattern.setLookAndFeel (owner.comboLook.get());
    addAndMakeVisible (pattern);

    for (auto* b : { &mute, &solo })
    {
        b->setClickingTogglesState (false);
        b->setColour (juce::TextButton::textColourOnId, theme::bright);
        addChildComponent (b);
    }
    mute.setColour (juce::TextButton::buttonOnColourId, theme::red);
    solo.setColour (juce::TextButton::buttonOnColourId, theme::orange);
    mute.setTooltip ("Mute: silence this track in the song");
    solo.setTooltip ("Solo: hear only the soloed tracks");
    for (auto* b : { &addRow, &removeRow })
    {
        styleKey (*b);
        addChildComponent (b);
    }
    removeRow.setTooltip ("Remove this row and the blocks on it (Undo brings it back)");
    addRow.onClick = [this] { owner.addRowUnder (row); };
    removeRow.onClick = [this] { owner.removeAddedRow (row); };
    mute.onClick = [this] { owner.proc.editSequencer ([ri = row] (seq::Sequencer& s) { if (ri < (int) s.song.rows.size()) s.song.rows[(size_t) ri].mute = ! s.song.rows[(size_t) ri].mute; }); };
    solo.onClick = [this] { owner.proc.editSequencer ([ri = row] (seq::Sequencer& s) { if (ri < (int) s.song.rows.size()) s.song.rows[(size_t) ri].solo = ! s.song.rows[(size_t) ri].solo; }); };
    update();
}

void GridView::TrackRow::update()
{
    const auto pats = owner.patternsFor (row);
    pattern.clear (juce::dontSendNotification);
    for (const int p : pats) pattern.addItem (patternName (p), p + 1);
    if (row < (int) owner.chosen.size())
    {
        auto& c = owner.chosen[(size_t) row];
        if (std::find (pats.begin(), pats.end(), c) == pats.end()) c = pats.empty() ? 0 : pats.front();
        pattern.setSelectedId (c + 1, juce::dontSendNotification);
    }
    const auto& song = owner.proc.getSequencer().song;
    const bool bass = row < (int) song.rows.size() && song.rows[(size_t) row].kind == seq::RowKind::bass;
    addRow.setVisible (owner.proc.getSequencer().canAddRow (row));
    addRow.setTooltip (bass ? "Add a Bass 2 row: it plays on a second bass synth, so two basslines can sound at once"
                            : "Add another Drums row for this machine, to play a second drum pattern at the same time");
    removeRow.setVisible (row < (int) song.rows.size() && song.rows[(size_t) row].layer > 0);
    if (row < (int) song.rows.size())
    {
        mute.setToggleState (song.rows[(size_t) row].mute, juce::dontSendNotification);
        solo.setToggleState (song.rows[(size_t) row].solo, juce::dontSendNotification);
    }
    mute.setVisible (owner.showMuteSolo);
    solo.setVisible (owner.showMuteSolo);
    resized();
    repaint();
}

void GridView::TrackRow::resized()
{
    auto r = getLocalBounds().reduced (0, 1).withTrimmedRight (10);
    if (owner.showMuteSolo)
    {
        auto ms = r.removeFromRight (40);
        solo.setBounds (ms.removeFromRight (18).withSizeKeepingCentre (18, 18));
        mute.setBounds (ms.removeFromRight (18).withSizeKeepingCentre (18, 18));
        r.removeFromRight (8);
    }
    pattern.setBounds (r.removeFromRight (86).withSizeKeepingCentre (86, 22));
    r.removeFromRight (4);
    addRow.setBounds (r.removeFromRight (18).withSizeKeepingCentre (18, 18));
    r.removeFromRight (2);
    removeRow.setBounds (r.removeFromRight (18).withSizeKeepingCentre (18, 18));
}

void GridView::TrackRow::paint (juce::Graphics& g)
{
    const auto info = owner.infoFor (row);
    auto r = getLocalBounds();
    g.setColour (theme::screen);
    g.fillRect (r);
    g.setColour (theme::chassis);
    g.fillRect (r.removeFromBottom (1));
    g.setColour (info.colour);
    g.fillRect (r.removeFromLeft (5));
    r.removeFromLeft (8);
    g.setColour (theme::textDim);
    g.setFont (theme::font (11.0f));
    g.drawText (juce::String (row + 1), r.removeFromLeft (14), juce::Justification::centred);
    r.removeFromLeft (8);
    r.setRight ((removeRow.isVisible() ? removeRow.getX() : addRow.isVisible() ? addRow.getX() : pattern.getX()) - 6);
    auto top = r.withTrimmedBottom (r.getHeight() / 2).withTrimmedTop (r.getHeight() / 2 - 15);
    auto bottom = r.withTrimmedTop (r.getHeight() / 2 + 1).withHeight (15);
    g.setColour (theme::text);
    g.setFont (theme::font (11.0f, true));
    g.drawFittedText (info.name, top, juce::Justification::centredBottom, 1, 0.8f);
    g.setColour (theme::textDim);
    g.setFont (theme::font (11.0f));
    g.drawFittedText (info.source, bottom, juce::Justification::centredTop, 1, 0.8f);
}

//==============================================================================
GridView::TrackRow::~TrackRow() { pattern.setLookAndFeel (nullptr); }

GridView::GridView (SliceLabProcessor& p) : proc (p), comboLook (std::make_unique<SmallCombo>())
{
    setWantsKeyboardFocus (true);
    addAndMakeVisible (trackColumn);
    addAndMakeVisible (canvas);
    hscroll.setAutoHide (false);
    hscroll.setColour (juce::ScrollBar::thumbColourId, theme::outline);
    hscroll.setColour (juce::ScrollBar::trackColourId, theme::bar);
    hscroll.addListener (this);
    addAndMakeVisible (hscroll);
    vscroll.setAutoHide (true);   // only when there are more rows than fit
    vscroll.setColour (juce::ScrollBar::thumbColourId, theme::outline);
    vscroll.setColour (juce::ScrollBar::trackColourId, theme::bar);
    vscroll.addListener (this);
    addAndMakeVisible (vscroll);

    for (auto* b : { &loopBtn, &msBtn, &copyBtn, &pasteBtn, &deleteBtn, &zoomOut, &zoomIn })
    {
        styleKey (*b);
        addAndMakeVisible (b);
    }
    loopBtn.setTooltip ("Loop the bars marked on the ruler (drag across the bar numbers to mark them), whether SliceLab plays by itself or with Live");
    msBtn.setTooltip ("Show or hide each track's Mute and Solo buttons");
    copyBtn.setTooltip ("Copy the selected block");
    pasteBtn.setTooltip ("Paste: click free bars on the copied block's track to drop copies there. Click Paste again to stop.");
    deleteBtn.setTooltip ("Delete the selected block (or press Delete)");

    loopBtn.onClick = [this] { proc.editSequencer ([] (seq::Sequencer& s) { s.song.loop = ! s.song.loop; }); refresh(); };
    msBtn.onClick = [this] { showMuteSolo = ! showMuteSolo; layoutRows(); refresh(); };
    copyBtn.onClick = [this] { copySelected(); };
    pasteBtn.onClick = [this]
    {
        if (clip.row < 0) { setHint ("Copy a block first."); return; }
        pasting = ! pasting;
        ghostBar = -1;
        setHint (pasting ? "Click free bars on " + infoFor (clip.row).name + " to paste. Click Paste again to stop." : juce::String());
        refresh();
    };
    deleteBtn.onClick = [this] { deleteSelected(); };
    zoomOut.onClick = [this] { zoom (1.0f / 1.5f); };
    zoomIn.onClick = [this] { zoom (1.5f); };

    hint.setFont (theme::font (12.0f));
    hint.setColour (juce::Label::textColourId, theme::textDim);
    hint.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (hint);
    emptyNote.setFont (theme::font (15.0f));
    emptyNote.setColour (juce::Label::textColourId, theme::textDim);
    emptyNote.setJustificationType (juce::Justification::centred);
    emptyNote.setText ("No tracks with patterns yet. Make a pattern on the Drums or Sequencer page (or press Rec there and\n"
                       "play the pads), and its track shows up here, ready to place along the song.", juce::dontSendNotification);
    addChildComponent (emptyNote);
    rebuildRows();
    refresh();
}

GridView::~GridView() { hscroll.removeListener (this); vscroll.removeListener (this); }

GridView::RowInfo GridView::infoFor (const SliceLabProcessor& proc, int row)
{
    RowInfo i;
    i.colour = rowColours[(size_t) (juce::jmax (0, row) % (int) std::size (rowColours))];
    const auto& song = proc.getSequencer().song;
    if (row < 0 || row >= (int) song.rows.size()) return i;
    const auto& r = song.rows[(size_t) row];
    switch (r.kind)
    {
        case seq::RowKind::drums:
            i.name = r.machine == 1 ? "Drums Hybrid" : "Drums Analog";
            if (r.layer > 0) i.name << " " << (r.layer + 1);
            i.source = r.machine == 1 ? "Hybrid drum synth" : "Analog drum synth";
            break;
        case seq::RowKind::bass:
            i.name = r.layer > 0 ? "Bass 2" : "Bass";
            i.source = r.layer > 0 ? "Second bass synth" : "Bass synth";
            break;
        case seq::RowKind::chops:
        {
            const auto n = proc.getProgramInfo (proc.getCurrentProgramIndex()).name;
            i.name = n.isNotEmpty() ? n : juce::String ("Chops");
            i.source = "Sampler";
            break;
        }
        case seq::RowKind::track:
        {
            const int t = proc.trackIndexForUid (r.trackUid);
            i.name = t >= 0 ? proc.getTrack (t).name : juce::String ("(removed)");
            i.source = "Sampler";
            break;
        }
    }
    return i;
}

std::vector<int> GridView::patternsFor (int row) const
{
    std::vector<int> out;
    const auto& s = proc.getSequencer();
    if (row < 0 || row >= (int) s.song.rows.size()) return out;
    for (int p = 0; p < s.patternCount(); ++p)
        if (seq::patternHasRow (s.patterns[(size_t) p], s.song.rows[(size_t) row])) out.push_back (p);
    return out;
}

void GridView::rebuildRows()
{
    const int n = (int) proc.getSequencer().song.rows.size();
    chosen.resize ((size_t) n, 0);
    if ((int) rows.size() != n)
    {
        rows.clear();
        for (int i = 0; i < n; ++i)
        {
            rows.push_back (std::make_unique<TrackRow> (*this, i));
            trackColumn.addAndMakeVisible (*rows.back());
        }
    }
    for (auto& r : rows) r->update();
    if (selRow >= n) selRow = selBlock = -1;
    if (clip.row >= n) { clip = {}; pasting = false; }
    layoutRows();
}

void GridView::layoutRows()
{
    resized();
    for (auto& r : rows) r->update();
}

void GridView::refresh()
{
    const auto& s = proc.getSequencer();
    loopBtn.setToggleState (s.song.loop, juce::dontSendNotification);
    msBtn.setToggleState (showMuteSolo, juce::dontSendNotification);
    pasteBtn.setToggleState (pasting, juce::dontSendNotification);
    emptyNote.setVisible (s.song.rows.empty());
    updateScrollBar();
    canvas.repaint();
    trackColumn.repaint();
}

void GridView::tick()
{
    const auto& s = proc.getSequencer();
    if (proc.getSequencerVersion() != lastVersion || proc.getDataVersion() != lastDataVersion)
    {
        lastVersion = proc.getSequencerVersion();
        lastDataVersion = proc.getDataVersion();
        rebuildRows();
        refresh();
    }
    const double beat = s.getSongBeat();
    if (std::abs (beat - lastBeat) > 1.0e-6)
    {
        lastBeat = beat;
        if (beat >= 0.0)
        {
            // keep the playhead on screen
            const double bar = beat / seq::kBeatsPerBar;
            const double shown = canvas.getWidth() / barWidth;
            if (bar < firstBar || bar > firstBar + shown * 0.95)
            {
                firstBar = juce::jmax (0.0, std::floor (bar) - 1.0);
                updateScrollBar();
            }
        }
        canvas.repaint();
    }
}

//==============================================================================
void GridView::resized()
{
    auto r = getLocalBounds().reduced (10);
    auto keys = r.removeFromBottom (32);
    softKeys = keys;
    std::array<juce::TextButton*, 7> ks { &loopBtn, &msBtn, &copyBtn, &pasteBtn, &deleteBtn, &zoomOut, &zoomIn };
    const int kw = (keys.getWidth() - 6 * ((int) ks.size() - 1)) / (int) ks.size();
    for (auto* k : ks) { k->setBounds (keys.removeFromLeft (kw)); keys.removeFromLeft (6); }
    r.removeFromBottom (4);
    hint.setBounds (r.removeFromBottom (18));
    r.removeFromBottom (6);

    const int colW = columnWidth + (showMuteSolo ? msExtra : 0);
    auto column = r.removeFromLeft (colW);
    columnHeader = column.removeFromTop (rulerHeight);
    trackColumn.setBounds (column);
    hscroll.setBounds (r.removeFromBottom (10));
    // the rows' scroll bar, beside them (wide enough for a finger), under the ruler
    vscroll.setBounds (r.removeFromRight (14).withTrimmedTop (rulerHeight));
    canvas.setBounds (r);
    emptyNote.setBounds (canvas.getBounds().withTrimmedTop (rulerHeight));
    if (canvas.getWidth() > 0 && barWidth * 4 > canvas.getWidth()) barWidth = juce::jmax (16.0, canvas.getWidth() / 4.0);
    updateScrollBar();   // (keeps the row scroll in range)
    layoutRowColumn();
}

void GridView::paint (juce::Graphics& g)
{
    g.fillAll (theme::chassis);
    g.setColour (theme::header);
    g.fillRect (columnHeader);
    g.setColour (theme::outline);
    g.fillRect (columnHeader.removeFromBottom (1));
    g.setColour (theme::divider);
    g.fillRect (trackColumn.getRight(), columnHeader.getY(), 1, trackColumn.getBottom() - columnHeader.getY());

    g.setColour (theme::textDim);
    g.setFont (theme::font (11.0f));
    auto h = columnHeader.withTrimmedLeft (35).withTrimmedRight (10 + (showMuteSolo ? msExtra : 0));
    g.drawText ("Pattern", h.removeFromRight (86), juce::Justification::centred);
    h.removeFromRight (8);
    g.drawText ("Track", h, juce::Justification::centred);
}

void GridView::updateScrollBar()
{
    const double shown = canvas.getWidth() / juce::jmax (1.0, barWidth);
    const double total = juce::jmax ((double) proc.getSequencer().song.lengthBars() + 8.0, firstBar + shown, 16.0);
    hscroll.setRangeLimits (0.0, total, juce::dontSendNotification);
    hscroll.setCurrentRange (firstBar, shown, juce::dontSendNotification);
    // rows: all of them, and the part that fits under the ruler
    const int visible = juce::jmax (1, canvas.getHeight() - rulerHeight);
    const int content = (int) rows.size() * rowHeight;
    firstRowPx = juce::jlimit (0, maxRowScroll(), firstRowPx);
    vscroll.setRangeLimits (0.0, (double) juce::jmax (content, visible), juce::dontSendNotification);
    vscroll.setCurrentRange ((double) firstRowPx, (double) visible, juce::dontSendNotification);
}

int GridView::maxRowScroll() const noexcept
{
    return juce::jmax (0, (int) rows.size() * rowHeight - juce::jmax (1, canvas.getHeight() - rulerHeight));
}

void GridView::layoutRowColumn()
{
    const int colW = trackColumn.getWidth() + 1;
    for (int i = 0; i < (int) rows.size(); ++i)
        rows[(size_t) i]->setBounds (0, i * rowHeight - firstRowPx, colW - 1, rowHeight);
}

void GridView::scrollRowsTo (int px)
{
    const int to = juce::jlimit (0, maxRowScroll(), px);
    if (to == firstRowPx) return;
    firstRowPx = to;
    layoutRowColumn();
    updateScrollBar();
    canvas.repaint();
}

void GridView::showRow (int row)
{
    if (row < 0 || row >= (int) rows.size()) return;
    const int visible = juce::jmax (rowHeight, canvas.getHeight() - rulerHeight);
    const int top = row * rowHeight;
    if (top < firstRowPx) scrollRowsTo (top);
    else if (top + rowHeight > firstRowPx + visible) scrollRowsTo (top + rowHeight - visible);
}

juce::Range<int> GridView::rowsOnScreen() const noexcept
{
    const int visible = juce::jmax (0, canvas.getHeight() - rulerHeight);
    const int first = (firstRowPx + rowHeight - 1) / rowHeight;
    const int last = juce::jmin ((int) rows.size(), (firstRowPx + visible) / rowHeight);
    return { first, juce::jmax (first, last) };
}

void GridView::scrollBarMoved (juce::ScrollBar* bar, double start)
{
    if (bar == &vscroll) { scrollRowsTo (juce::roundToInt (start)); return; }
    firstBar = juce::jmax (0.0, start);
    canvas.repaint();
}

void GridView::zoom (float factor)
{
    const double centre = firstBar + canvas.getWidth() / barWidth * 0.5;
    barWidth = juce::jlimit (16.0, 480.0, barWidth * factor);
    firstBar = juce::jmax (0.0, centre - canvas.getWidth() / barWidth * 0.5);
    updateScrollBar();
    canvas.repaint();
}

void GridView::setHint (const juce::String& t) { hint.setText (t, juce::dontSendNotification); }

bool GridView::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { deleteSelected(); return true; }
    if (k == juce::KeyPress ('c', juce::ModifierKeys::commandModifier, 0)) { copySelected(); return true; }
    if (k == juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0)) { if (clip.row >= 0) pasteBtn.triggerClick(); return true; }
    if (k == juce::KeyPress::escapeKey && pasting) { pasteBtn.triggerClick(); return true; }
    return false;
}

int GridView::rowAt (float y) const noexcept
{
    if (y < rulerHeight) return -1;
    const int r = (int) ((y - (float) (rulerHeight - firstRowPx)) / (float) rowHeight);
    return r < (int) proc.getSequencer().song.rows.size() ? r : -2;
}

//==============================================================================
void GridView::place (int row, int bar)
{
    const auto pats = patternsFor (row);
    if (pats.empty() || row >= (int) chosen.size()) return;
    const int p = chosen[(size_t) row];
    bool placed = false;
    proc.editSequencer ([&] (seq::Sequencer& s)
    {
        if (row >= (int) s.song.rows.size()) return;
        auto& r = s.song.rows[(size_t) row];
        const int bars = seq::patternBars (s.patterns[(size_t) p]);
        if (! r.fits (bar, bars)) return;
        r.blocks.push_back ({ p, bar, bars });
        selBlock = (int) r.blocks.size() - 1;
        placed = true;
    });
    if (placed) { selRow = row; setHint ({}); }
    else setHint ("No room there for " + patternName (p) + ".");
    canvas.repaint();
}

void GridView::moveSelected (int row, int toBar)
{
    if (row != selRow || selBlock < 0) return;
    proc.editSequencer ([&] (seq::Sequencer& s)
    {
        if (row >= (int) s.song.rows.size() || selBlock >= (int) s.song.rows[(size_t) row].blocks.size()) return;
        auto& r = s.song.rows[(size_t) row];
        auto& b = r.blocks[(size_t) selBlock];
        if (toBar != b.start && r.fits (toBar, b.bars, selBlock)) b.start = toBar;
    });
    canvas.repaint();
}

void GridView::deleteSelected()
{
    if (selRow < 0 || selBlock < 0) { setHint ("Select a block first."); return; }
    proc.editSequencer ([r = selRow, b = selBlock] (seq::Sequencer& s)
    {
        if (r < (int) s.song.rows.size() && b < (int) s.song.rows[(size_t) r].blocks.size())
            s.song.rows[(size_t) r].blocks.erase (s.song.rows[(size_t) r].blocks.begin() + b);
    });
    selRow = selBlock = -1;
    canvas.repaint();
}

void GridView::copySelected()
{
    const auto& song = proc.getSequencer().song;
    if (selRow < 0 || selBlock < 0 || selRow >= (int) song.rows.size() || selBlock >= (int) song.rows[(size_t) selRow].blocks.size())
    {
        setHint ("Select a block first.");
        return;
    }
    const auto& b = song.rows[(size_t) selRow].blocks[(size_t) selBlock];
    clip = { selRow, b.pattern, b.bars };
    setHint ("Copied " + patternName (b.pattern) + " from " + infoFor (selRow).name + ". Click Paste, then click where it goes.");
}

void GridView::pasteAt (int row, int bar)
{
    if (row != clip.row) { setHint ("Paste it on " + infoFor (clip.row).name + ": a track's patterns stay on that track."); return; }
    bool placed = false;
    proc.editSequencer ([&] (seq::Sequencer& s)
    {
        if (row >= (int) s.song.rows.size()) return;
        auto& r = s.song.rows[(size_t) row];
        if (! r.fits (bar, clip.bars)) return;
        r.blocks.push_back ({ clip.pattern, bar, clip.bars });
        selBlock = (int) r.blocks.size() - 1;
        placed = true;
    });
    if (placed) { selRow = row; setHint ("Pasted at bar " + juce::String (bar + 1) + ". Click more free bars, or click Paste to stop."); }
    else setHint ("No room there. Pick free bars.");
    canvas.repaint();
}

void GridView::addRowUnder (int row)
{
    int added = -1;
    proc.editSequencer ([&] (seq::Sequencer& s) { added = s.addRow (row); });
    if (added < 0) return;
    if (row < (int) chosen.size())
        chosen.insert (chosen.begin() + juce::jmin (added, (int) chosen.size()), chosen[(size_t) row]);   // the same pattern, ready to place
    selRow = selBlock = -1;
    clip = {};
    pasting = false;
    rebuildRows();
    refresh();
    setHint ("Added " + infoFor (added).name + ": place a pattern on it to play along with the row above.");
}

void GridView::removeAddedRow (int row)
{
    const auto name = infoFor (row).name;
    bool removed = false;
    proc.editSequencer ([&] (seq::Sequencer& s) { removed = s.removeAddedRow (row); });
    if (! removed) return;
    if (row < (int) chosen.size()) chosen.erase (chosen.begin() + row);
    selRow = selBlock = -1;
    clip = {};
    pasting = false;
    rebuildRows();
    refresh();
    setHint ("Removed " + name + ". Undo brings it back.");
}

void GridView::setLoop (int a, int b)
{
    proc.editSequencer ([a, b] (seq::Sequencer& s)
    {
        s.song.loopStart = juce::jmin (a, b);
        s.song.loopEnd = juce::jmax (a, b);
    });
}

//==============================================================================
void GridView::Canvas::paint (juce::Graphics& g)
{
    auto& o = owner;
    const auto& sq = o.proc.getSequencer();
    const auto& song = sq.song;
    const float w = (float) getWidth(), h = (float) getHeight();
    const int nRows = (int) song.rows.size();
    const float gridBottom = juce::jmin (h, o.rowY (nRows));

    g.fillAll (theme::screen);
    const double first = o.firstBar, last = o.barAt (w);
    const int loopA = song.loopStart, loopB = song.loopEnd;
    {
    // the rows scroll under the ruler: clipped to below it
    const juce::Graphics::ScopedSaveState underRuler (g);
    g.reduceClipRegion (o.rowsArea());
    for (int r = 0; r < nRows; ++r)
    {
        g.setColour (r % 2 ? theme::screen.contrasting (0.025f) : theme::screen);
        g.fillRect (0.0f, o.rowY (r), w, (float) rowHeight);
        if (o.pasting && r == o.clip.row)
        {
            g.setColour (theme::pale.withAlpha (0.04f));
            g.fillRect (0.0f, o.rowY (r), w, (float) rowHeight);
        }
    }

    if (song.loop)
    {
        g.setColour (loopColour.withAlpha (0.07f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (o.barX (loopA), (float) rulerHeight, o.barX (loopB + 1), gridBottom));
    }

    // grid lines: 16ths (when there's room), beats, bars
    const double sixteenth = 1.0 / 16.0;
    const bool show16 = o.barWidth / 16.0 >= 7.0, showBeats = o.barWidth / 4.0 >= 5.0;
    for (int64_t i = (int64_t) std::floor (first * 16.0); i <= (int64_t) std::ceil (last * 16.0); ++i)
    {
        const bool bar = i % 16 == 0, beat = i % 4 == 0;
        if (! bar && ! (beat && showBeats) && ! show16) continue;
        const float x = std::round (o.barX ((double) i * sixteenth)) + 0.5f;
        g.setColour (bar ? theme::outline.contrasting (0.15f) : beat ? theme::divider : theme::screen.contrasting (0.05f));
        g.drawVerticalLine ((int) x, (float) rulerHeight, gridBottom);
    }
    g.setColour (theme::chassis);
    for (int r = 0; r <= nRows; ++r) g.drawHorizontalLine ((int) o.rowY (r), 0.0f, w);
    }
    g.setColour (theme::header);
    g.fillRect (0.0f, 0.0f, w, (float) rulerHeight);

    // ruler: bar numbers (and beats when zoomed in), the loop range
    {
        const float lx0 = o.barX (loopA), lx1 = o.barX (loopB + 1);
        const auto lr = juce::Rectangle<float>::leftTopRightBottom (lx0 + 1.0f, 3.0f, lx1 - 1.0f, rulerHeight - 3.0f);
        g.setColour ((song.loop ? loopColour : theme::textDim).withAlpha (song.loop ? 0.28f : 0.35f));
        g.fillRect (lr);
        g.setColour (song.loop ? loopColour : theme::textDim);
        g.drawRect (lr, 2.0f);
    }
    g.setFont (theme::font (11.0f));
    const int step = o.barWidth >= 24.0 ? 1 : o.barWidth >= 12.0 ? 2 : 4;
    for (int b = (int) std::floor (first); b <= (int) std::ceil (last); ++b)
    {
        if (b < 0) continue;
        if (b % step == 0)
        {
            g.setColour (theme::text);
            g.drawText (juce::String (b + 1), juce::Rectangle<float> (o.barX (b), 0.0f, (float) o.barWidth, (float) rulerHeight),
                        o.barWidth >= 140.0 ? juce::Justification::centredLeft : juce::Justification::centred);
        }
        if (o.barWidth >= 140.0)
            for (int q = 1; q < 4; ++q)
            {
                g.setColour (theme::textDim);
                g.drawText (juce::String (b + 1) + "." + juce::String (q + 1),
                            juce::Rectangle<float> (o.barX (b + q * 0.25), 0.0f, (float) o.barWidth / 4.0f, (float) rulerHeight),
                            juce::Justification::centredLeft);
            }
    }

    // blocks (under the ruler, as the rows)
    const juce::Graphics::ScopedSaveState blocksUnderRuler (g);
    g.reduceClipRegion (o.rowsArea());
    bool anySolo = false;
    for (const auto& r : song.rows) anySolo = anySolo || r.solo;
    for (int ri = 0; ri < nRows; ++ri)
    {
        const auto& row = song.rows[(size_t) ri];
        const auto colour = o.infoFor (ri).colour;
        const float alpha = (row.mute || (anySolo && ! row.solo)) ? 0.25f : 1.0f;
        const float y0 = o.rowY (ri);
        for (int bi = 0; bi < (int) row.blocks.size(); ++bi)
        {
            const auto& b = row.blocks[(size_t) bi];
            if (b.end() < first || b.start > last) continue;
            const auto box = juce::Rectangle<float>::leftTopRightBottom (o.barX (b.start) + 1.0f, y0 + 2.0f, o.barX (b.end()) - 1.0f, y0 + rowHeight - 2.0f);
            g.setColour (colour.withAlpha (0.18f * alpha));
            g.fillRect (box);
            g.setColour (colour.withAlpha (alpha));
            g.fillRect (box.withHeight (12.0f));
            const bool isSel = ri == o.selRow && bi == o.selBlock;
            g.setColour (isSel ? selected : colour.withAlpha (alpha));
            g.drawRect (box, isSel ? 2.0f : 1.0f);
            g.setColour (juce::Colour (0xff10171a));
            g.setFont (theme::font (11.0f));
            g.drawText (patternName (b.pattern), box.withHeight (12.0f).reduced (3.0f, 0.0f), juce::Justification::centred, true);

            // the pattern's notes for this instrument, repeating to fill the block
            const auto& pat = sq.patterns[(size_t) sq.patternIndex (b.pattern)];
            const double sb = seq::stepBeats (pat.stepSize);
            const double stepBars = sb / seq::kBeatsPerBar;
            const float stepPx = (float) (stepBars * o.barWidth);
            const int patLen = juce::jlimit (1, seq::kMaxSteps, pat.length);
            const int total = (int) std::floor (b.bars / stepBars + 1.0e-9);
            const float noteTop = y0 + 17.0f, noteRange = (float) rowHeight - 28.0f;
            g.setColour (colour.withAlpha (alpha));
            for (const auto& l : pat.lanes)
            {
                if (! row.owns (l) || l.mute) continue;
                const int len = juce::jlimit (1, seq::kMaxSteps, l.lengthIn (patLen));
                for (int n = 0; n < total; ++n)
                {
                    const auto& st = l.steps[(size_t) (n % len)];
                    if (! st.on) continue;
                    const double at = b.start + n * stepBars;
                    if (at > last || at + stepBars < first) continue;
                    const float nw = l.kind == seq::LaneKind::bass ? stepPx * st.ties : stepPx;
                    const float x = o.barX (at) + 1.0f;
                    const float wNote = juce::jmin (juce::jmax (nw - 1.5f, 1.5f), box.getRight() - x);
                    g.fillRect (x, noteTop + (1.0f - laneHeight (l, st)) * noteRange, wNote, 4.0f);
                }
            }
        }
    }

    // where a paste would land
    if (o.pasting && o.clip.row >= 0 && o.ghostBar >= 0 && o.clip.row < nRows)
    {
        const bool ok = song.rows[(size_t) o.clip.row].fits (o.ghostBar, o.clip.bars);
        const float y0 = o.rowY (o.clip.row);
        const auto box = juce::Rectangle<float>::leftTopRightBottom (o.barX (o.ghostBar) + 1.0f, y0 + 2.0f, o.barX (o.ghostBar + o.clip.bars) - 1.0f, y0 + rowHeight - 2.0f);
        g.setColour ((ok ? theme::pale : theme::red).withAlpha (0.15f));
        g.fillRect (box);
        juce::Path p;
        p.addRectangle (box);
        juce::PathStrokeType stroke (1.5f);
        const float dash[] { 4.0f, 3.0f };
        juce::Path dashed;
        stroke.createDashedStroke (dashed, p, dash, 2);
        g.setColour (ok ? theme::pale : theme::red);
        g.fillPath (dashed);
    }

    // playhead
    const double beat = sq.getSongBeat();
    if (beat >= 0.0)
    {
        const float x = o.barX (beat / seq::kBeatsPerBar);
        g.setColour (playhead);
        g.fillRect (x - 1.0f, 0.0f, 2.0f, gridBottom);
    }
}

void GridView::Canvas::mouseDown (const juce::MouseEvent& e)
{
    auto& o = owner;
    o.proc.beginHistoryEdit();
    o.grabKeyboardFocus();
    const int bar = juce::jmax (0, (int) std::floor (o.barAt ((float) e.x)));
    const int row = o.rowAt ((float) e.y);
    if (row == -1)
    {
        o.drag = Drag::loop;
        o.loopAnchor = bar;
        o.setLoop (bar, bar);
        repaint();
        return;
    }
    if (row < 0) return;
    if (o.pasting) { o.pasteAt (row, bar); return; }
    const auto& r = o.proc.getSequencer().song.rows[(size_t) row];
    if (const int bi = r.blockAt (bar); bi >= 0)
    {
        o.selRow = row;
        o.selBlock = bi;
        o.drag = Drag::move;
        o.dragOffset = bar - r.blocks[(size_t) bi].start;
        o.setHint ({});
        repaint();
        return;
    }
    o.place (row, bar);
}

void GridView::Canvas::mouseDrag (const juce::MouseEvent& e)
{
    auto& o = owner;
    const int bar = juce::jmax (0, (int) std::floor (o.barAt ((float) e.x)));
    if (o.drag == Drag::loop) { o.setLoop (o.loopAnchor, bar); repaint(); }
    else if (o.drag == Drag::move) o.moveSelected (o.selRow, juce::jmax (0, bar - o.dragOffset));
}

void GridView::Canvas::mouseUp (const juce::MouseEvent&)
{
    owner.drag = Drag::none;
    owner.proc.endHistoryEdit();
}

void GridView::Canvas::mouseMove (const juce::MouseEvent& e)
{
    auto& o = owner;
    const int row = o.rowAt ((float) e.y);
    const int bar = juce::jmax (0, (int) std::floor (o.barAt ((float) e.x)));
    if (o.pasting)
    {
        const int g = row == o.clip.row ? bar : -1;
        if (g != o.ghostBar) { o.ghostBar = g; repaint(); }
        setMouseCursor (juce::MouseCursor::CopyingCursor);
        return;
    }
    if (row == -1) setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    else if (row >= 0 && o.proc.getSequencer().song.rows[(size_t) row].blockAt (bar) >= 0) setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    else setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void GridView::Canvas::mouseExit (const juce::MouseEvent&)
{
    if (owner.ghostBar >= 0) { owner.ghostBar = -1; repaint(); }
}

void GridView::Canvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    auto& o = owner;
    const int row = o.rowAt ((float) e.y);
    if (row < 0 || o.pasting) return;
    const auto& r = o.proc.getSequencer().song.rows[(size_t) row];
    if (const int bi = r.blockAt ((int) std::floor (o.barAt ((float) e.x))); bi >= 0 && o.onOpenPattern)
        o.onOpenPattern (r.blocks[(size_t) bi].pattern);
}

void GridView::Canvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    auto& o = owner;
    if (e.mods.isCommandDown()) { o.zoom (w.deltaY > 0 ? 1.25f : 0.8f); return; }
    // more rows than fit: the wheel (up and down) scrolls the rows, sideways or Shift the bars
    if (o.maxRowScroll() > 0 && ! e.mods.isShiftDown() && std::abs (w.deltaY) > std::abs (w.deltaX))
    {
        o.scrollRowsTo (o.firstRowPx - juce::roundToInt (w.deltaY * 4.0f * rowHeight));
        return;
    }
    const float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
    o.firstBar = juce::jmax (0.0, o.firstBar - d * 8.0);
    o.updateScrollBar();
    repaint();
}
