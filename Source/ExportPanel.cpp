#include "ExportPanel.h"
#include "GridView.h"

#include <map>
#include <set>

namespace
{
    constexpr double fixedRates[] { 0.0, 44100.0, 48000.0, 88200.0, 96000.0 };   // 0 = same as Live
    constexpr int rowH = 40, stemRowH = 30;

    juce::String khz (double sr)
    {
        return juce::String (sr / 1000.0, std::abs (sr / 1000.0 - std::round (sr / 1000.0)) < 0.001 ? 0 : 1) + " kHz";
    }

    juce::String noteFor (int stem)
    {
        if (stem == SliceLabProcessor::stemDrums) return "Every Analog drum voice";
        if (stem == SliceLabProcessor::stemHybridDrums) return "Every Hybrid drum voice";
        if (stem >= SliceLabProcessor::stemHybridVoice0) return "Drums Hybrid";
        if (stem >= SliceLabProcessor::stemDrumVoice0) return "Drums Analog";
        if (stem == SliceLabProcessor::stemSampler) return "Program on screen";
        if (stem == SliceLabProcessor::stemBass) return "Bass page";
        if (stem >= SliceLabProcessor::stemTrack0) return "Track " + juce::String (stem - SliceLabProcessor::stemTrack0 + 1);
        return {};
    }

    juce::String rowKey (const seq::SongRow& r)
    {
        return juce::String ((int) r.kind) + ":" + juce::String (r.kind == seq::RowKind::track ? r.trackUid
                                                                 : r.kind == seq::RowKind::drums ? r.machine : 0)
             + (r.layer > 0 ? ":" + juce::String (r.layer) : juce::String());
    }

    juce::String barsText (int bars) { return juce::String (bars) + (bars == 1 ? " bar" : " bars"); }
}

//==============================================================================
ExportPanel::GridRow::GridRow (ExportPanel& o, int r) : owner (o), row (r)
{
    const auto info = GridView::infoFor (o.proc, r);
    const auto& song = o.proc.getSequencer().song;
    const auto& sr = song.rows[(size_t) r];
    bool anySolo = false;
    for (const auto& x : song.rows) anySolo = anySolo || x.solo;
    name = info.name;
    source = info.source;
    colour = info.colour;
    key = rowKey (sr);
    muted = sr.mute || (anySolo && ! sr.solo);

    tick.setColour (juce::ToggleButton::tickColourId, theme::marker);
    tick.setTooltip ("Export this row (it plays in its instrument's WAV file)");
    const auto it = o.rowTicks.find (key);
    tick.setToggleState (it != o.rowTicks.end() ? it->second : ! muted, juce::dontSendNotification);
    tick.onClick = [this] { owner.rowTicks[key] = tick.getToggleState(); owner.updateControls(); };
    addAndMakeVisible (tick);

    if (sr.kind == seq::RowKind::drums)
    {
        split = std::make_unique<juce::ToggleButton> ("One file per voice");
        split->setColour (juce::ToggleButton::tickColourId, theme::marker);
        split->setTooltip ("Off: one Drums file. On: a file for each drum voice that plays (Kick, Snare ...), all lined up.");
        split->setToggleState (o.drumsSplit, juce::dontSendNotification);
        split->onClick = [this] { owner.setDrumsSplit (split->getToggleState()); };
        addAndMakeVisible (*split);
    }
}

void ExportPanel::GridRow::resized()
{
    tick.setBounds (0, (getHeight() - 24) / 2, 24, 24);
    if (split != nullptr) split->setBounds (getWidth() - owner.rightWidth + 4, (getHeight() - 24) / 2, 160, 24);
}

void ExportPanel::GridRow::paint (juce::Graphics& g)
{
    g.setColour (theme::divider);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);

    auto r = getLocalBounds().withTrimmedLeft (30);
    auto nameArea = r.removeFromLeft (150).reduced (0, 6);
    g.setColour (colour);
    g.fillRect (nameArea.removeFromLeft (4));
    nameArea.removeFromLeft (8);
    const bool on = tick.getToggleState();
    g.setColour (on ? theme::text : theme::textDim);
    g.setFont (theme::font (16.0f, true));
    g.drawText (name, nameArea.removeFromTop (nameArea.getHeight() / 2 + 2), juce::Justification::bottomLeft, true);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    g.drawText (muted ? source + dot + "muted on the Grid"
                      : on && ! sharesFileWith.isEmpty() ? "one file with " + sharesFileWith.joinIntoString (", ")
                                                         : source,
                nameArea, juce::Justification::topLeft, true);

    // the track's blocks, over the bars being exported
    auto right = r.removeFromRight (owner.rightWidth);
    const auto barsRange = owner.exportBars();
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    g.drawText (barsText (barsRange.getLength()), right.removeFromRight (76), juce::Justification::centredRight);
    auto lane = r.reduced (8, 10).toFloat();
    g.setColour (theme::control);
    g.fillRoundedRectangle (lane, theme::corner (2.0f));
    const auto& song = owner.proc.getSequencer().song;
    if (row >= (int) song.rows.size() || barsRange.isEmpty()) return;
    const float barW = lane.getWidth() / (float) barsRange.getLength();
    for (const auto& b : song.rows[(size_t) row].blocks)
    {
        const int a = juce::jmax (b.start, barsRange.getStart()), e = juce::jmin (b.end(), barsRange.getEnd());
        if (e <= a) continue;
        const auto rect = juce::Rectangle<float> (lane.getX() + (float) (a - barsRange.getStart()) * barW, lane.getY(),
                                                  (float) (e - a) * barW, lane.getHeight()).reduced (0.5f, 0.0f);
        g.setColour (colour.withAlpha (on ? 0.85f : 0.3f));
        g.fillRoundedRectangle (rect, theme::corner (2.0f));
    }
}

//==============================================================================
ExportPanel::StemRow::StemRow (int s, const juce::String& name, const juce::String& n, bool available)
    : stem (s), note (n)
{
    tick.setButtonText (name);
    tick.setColour (juce::ToggleButton::tickColourId, theme::marker);
    tick.setColour (juce::ToggleButton::tickDisabledColourId, theme::outline);
    tick.setColour (juce::ToggleButton::textColourId, available ? theme::text : theme::textDim);
    tick.setEnabled (available);
    addAndMakeVisible (tick);
}

void ExportPanel::StemRow::resized()
{
    tick.setBounds (getLocalBounds().withTrimmedRight (juce::jmin (getWidth() / 2, 360)));
}

void ExportPanel::StemRow::paint (juce::Graphics& g)
{
    g.setColour (theme::divider);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
    g.setColour (theme::textDim);
    g.setFont (theme::font (14.0f));
    g.drawText (note, getLocalBounds().withTrimmedRight (6), juce::Justification::centredRight);
}

void ExportPanel::DragFiles::paint (juce::Graphics& g)
{
    const bool on = ! paths.isEmpty();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (theme::control);
    g.fillRoundedRectangle (r, theme::corner (5.0f));
    g.setColour (on ? theme::marker : theme::outline);
    g.drawRoundedRectangle (r, theme::corner (5.0f), 1.0f);
    g.setColour (on ? theme::text : theme::textDim);
    g.setFont (theme::font (15.0f, true));
    g.drawText (juce::String::fromUTF8 ("\xe2\xa0\xbf  ") + (on ? "Drag " + juce::String (paths.size()) + (paths.size() == 1 ? " file" : " files") + " into Live"
                                                                : juce::String ("Drag the files into Live")),
                getLocalBounds(), juce::Justification::centred);
}

void ExportPanel::DragFiles::mouseDrag (const juce::MouseEvent&)
{
    if (dragging || paths.isEmpty()) return;
    dragging = true;
    juce::DragAndDropContainer::performExternalDragDropOfFiles (paths, false, this, [this] { dragging = false; });
}

//==============================================================================
ExportPanel::ExportPanel (SliceLabProcessor& p, SliceLabHostOptions hostOptions) : proc (p), host (std::move (hostOptions))
{
    whatField.setChoices ({ "Stems", "Main mix", "Stems and mix" });
    whatField.setTooltip ("Stems: each ticked track as its own file. Main mix: the ticked tracks mixed into one file, "
                          "as you hear them. Or both.");
    whatField.onChange = [this] { updateControls(); savePrefs(); };
    addChildComponent (whatField);

    close.setTooltip ("Close (an export keeps going)");
    close.onClick = [this] { setVisible (false); if (onClose) onClose(); };
    addAndMakeVisible (close);
    back.onClick = [this] { setView (gridView); };
    back.setTooltip ("Back to exporting the Grid's tracks");
    addChildComponent (back);
    more.setTooltip ("Other ways to export: one pattern on its own, or recording each sound while Live plays");
    more.onClick = [this] { showMoreMenu(); };
    addAndMakeVisible (more);
    allButton.onClick = [this] { selectAll (true); };
    noneButton.onClick = [this] { selectAll (false); };
    for (auto* b : { &allButton, &noneButton }) addAndMakeVisible (b);

    length.setTooltip ("The whole arrangement, from bar 1 to the end of the last block, or just the bars of the Grid's loop.");
    length.onChange = [this] { listContent.repaint(); updateControls(); savePrefs(); };
    gridEnds.setChoices ({ "Ring out", "Cut at the end", "Loop-ready" });
    gridEnds.setTooltip ("Ring out: the last notes ring on past the end (every file gets the same tail).\n"
                         "Cut at the end: files stop exactly at the last bar.\n"
                         "Loop-ready: exactly the bars, with what rings past the end already sounding at the start, "
                         "so the files loop without a gap.");
    gridEnds.onChange = [this] { savePrefs(); };

    pattern.setTooltip ("Which pattern to render");
    pattern.onChange = [this] { setDefaultBars(); rebuildList(); };
    bars.setRange (1, 64, 1);
    bars.setTooltip ("How many bars (of 4 beats) to render. Shorter patterns repeat to fill them.");
    tempo.setRange (20.0, 300.0, 0.01);
    tempo.setDragScale (0.25);
    tempo.textFromValue = [] (double v) { return juce::String (v, std::abs (v - std::round (v)) < 0.005 ? 0 : 2) + " BPM"; };
    tempo.setTooltip ("Tempo to render at (starts at Live's tempo)");
    ends.setChoices ({ "Loop-ready", "With tail" });
    ends.setTooltip ("Loop-ready: files are exactly the bars, with tails that ring past the end mixed back onto the start, "
                     "so they loop without a gap. With tail: sounds ring out past the last bar.");
    ends.onChange = [this] { savePrefs(); };
    drums.setChoices ({ "Each voice", "One stem" });
    drums.setTooltip ("Each drum voice as its own file (Kick, Snare ...), or all the drums in one");
    drums.onChange = [this] { rebuildList(); savePrefs(); };
    rate.setTooltip ("Same as Live means Live plays the files as they are, with no conversion");
    rate.onChange = [this] { savePrefs(); };
    depth.setChoices ({ "32-bit float", "24-bit" });
    depth.setTooltip ("32-bit float keeps exactly what SliceLab makes and can't clip. 24-bit files are smaller.");
    depth.onChange = [this] { savePrefs(); };
    for (auto* f : { &length, &gridEnds, &pattern, &bars, &tempo, &ends, &drums }) addChildComponent (f);
    for (auto* f : { &rate, &depth }) addAndMakeVisible (f);

    listView.setViewedComponent (&listContent, false);
    listView.setScrollBarsShown (true, false);
    addAndMakeVisible (listView);
    emptyNote.setFont (theme::font (15.0f));
    emptyNote.setColour (juce::Label::textColourId, theme::textDim);
    emptyNote.setJustificationType (juce::Justification::centred);
    listContent.addChildComponent (emptyNote);

    mixToggle.setColour (juce::ToggleButton::tickColourId, theme::marker);
    mixToggle.onClick = [this] { savePrefs(); };
    addChildComponent (mixToggle);

    folderButton.setTooltip ("Where the files go: each export makes its own folder in here");
    folderButton.onClick = [this] { chooseFolder(); };
    addAndMakeVisible (folderButton);
    goButton.getProperties().set ("primary", true);
    goButton.onClick = [this] { go(); };
    addAndMakeVisible (goButton);
    reveal.onClick = [this] { if (! lastFiles.isEmpty()) lastFiles.getFirst().revealToUser(); };
    addAndMakeVisible (reveal);
    dragFiles.setTooltip ("Drag onto Live. Hold Cmd as you drop to put each file on its own audio track "
                          "(without it, Live stacks them on one track).");
    addAndMakeVisible (dragFiles);
    status.setFont (theme::font (15.0f));
    status.setColour (juce::Label::textColourId, theme::textSoft);
    addAndMakeVisible (status);

    lastResults = proc.stemRecordingResults;
}

ExportPanel::~ExportPanel()
{
    stopTimer();
    job.reset();
}

void ExportPanel::open()
{
    const auto& pr = proc.exportPrefs;
    const auto& sq = proc.getSequencer();
    view = proc.stemRecording != nullptr ? (int) liveView : (int) gridView;

    const auto& song = sq.song;
    const int a = juce::jlimit (0, seq::kMaxSongBars - 1, song.loopStart), b = juce::jlimit (a, seq::kMaxSongBars - 1, song.loopEnd);
    length.setChoices ({ "Whole arrangement (" + barsText (juce::jmax (0, song.lengthBars())) + ")",
                         "Grid loop (bars " + juce::String (a + 1) + juce::String::fromUTF8 ("\xe2\x80\x93") + juce::String (b + 1) + ")" });
    length.setValue (song.loop ? 1 : 0);
    gridEnds.setValue (juce::jlimit (0, 2, (int) pr.getProperty ("gridEnds", song.loop ? 2 : 0)));
    drumsSplit = pr.getProperty ("drumsSplit", false);

    juce::StringArray pats;
    for (int i = 1; i <= sq.patternCount(); ++i) pats.add (juce::String (i).paddedLeft ('0', 2));
    pattern.setChoices (pats);
    pattern.setValue (sq.current.load());
    setDefaultBars();
    tempo.setValue (proc.getHostBpm());
    ends.setValue (juce::jlimit (0, 1, (int) pr.getProperty ("ends", 0)));
    drums.setValue (juce::jlimit (0, 1, (int) pr.getProperty ("drums", 1)));
    juce::StringArray rates { rateName (0) };
    for (int i = 1; i < (int) std::size (fixedRates); ++i) rates.add (khz (fixedRates[i]));
    rate.setChoices (rates);
    rate.setValue (juce::jlimit (0, (int) std::size (fixedRates) - 1, (int) pr.getProperty ("rate", 0)));
    depth.setValue (juce::jlimit (0, 1, (int) pr.getProperty ("depth", 0)));
    mixToggle.setToggleState (pr.getProperty ("mix", false), juce::dontSendNotification);
    whatField.setValue (juce::jlimit (0, 2, (int) pr.getProperty ("what", 0)));
    showFolder();
    rebuildList();
    setVisible (true);
    toFront (true);
    startTimerHz (15);
}

void ExportPanel::setView (int v)
{
    if (job != nullptr || proc.stemRecording != nullptr) return;   // finish (or stop) the export first
    view = juce::jlimit (0, 2, v);
    if (view == patternView) setDefaultBars();
    rebuildList();
}

void ExportPanel::showMoreMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "Export one pattern...", view != patternView);
    m.addItem (2, "Record from Live...", view != liveView);
    if (view != gridView) m.addItem (3, "Export Grid tracks");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (more),
                     [safe = juce::Component::SafePointer<ExportPanel> (this)] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        safe->setView (r == 1 ? patternView : r == 2 ? liveView : gridView);
    });
}

void ExportPanel::selectAll (bool on)
{
    for (auto& r : gridRows)
    {
        r->tick.setToggleState (on, juce::dontSendNotification);
        rowTicks[r->key] = on;
    }
    listContent.repaint();
    updateControls();
}

int ExportPanel::tickedRows() const
{
    int n = 0;
    for (const auto& r : gridRows) n += r->tick.getToggleState() ? 1 : 0;
    return n;
}

void ExportPanel::setDrumsSplit (bool on)
{
    // one setting for every Drums row (each has the toggle), and the count follows at once
    drumsSplit = on;
    for (auto& r : gridRows)
        if (r->split != nullptr) r->split->setToggleState (on, juce::dontSendNotification);
    savePrefs();
    updateControls();
}

int ExportPanel::tickedFiles()
{
    std::map<int, juce::StringArray> files;   // the instrument's file (its first stem) -> the ticked rows in it
    for (const auto& r : gridRows)
    {
        r->sharesFileWith.clear();
        if (! r->tick.getToggleState()) continue;
        const auto st = stems::rowStems (proc, r->row, false);
        if (! st.empty()) files[st.front()].add (r->name);
    }
    for (const auto& r : gridRows)
    {
        if (! r->tick.getToggleState()) continue;
        const auto st = stems::rowStems (proc, r->row, false);
        if (st.empty()) continue;
        for (const auto& other : files[st.front()])
            if (other != r->name) r->sharesFileWith.add (other);
        r->repaint();
    }

    // the files: one per instrument; with the drums split, one per drum voice that has steps in the
    // bars exported. Only the render knows for sure (a voice that stays silent is left out), so that
    // count is an estimate.
    std::set<int> out;
    filesEstimated = false;
    const auto& sq = proc.getSequencer();
    const auto range = exportBars();
    for (const auto& r : gridRows)
    {
        if (! r->tick.getToggleState() || r->row >= (int) sq.song.rows.size()) continue;
        const auto& sr = sq.song.rows[(size_t) r->row];
        if (! drumsSplit || sr.kind != seq::RowKind::drums)
        {
            for (const int k : stems::rowStems (proc, r->row, false)) out.insert (k);
            continue;
        }
        filesEstimated = true;
        const int first = sr.machine == 1 ? SliceLabProcessor::stemHybridVoice0 : SliceLabProcessor::stemDrumVoice0;
        for (const auto& b : sr.blocks)
        {
            if (b.start >= range.getEnd() || b.end() <= range.getStart()) continue;
            const auto& pat = sq.patterns[(size_t) sq.patternIndex (b.pattern)];
            for (const auto& l : pat.lanes)
            {
                if (l.kind != seq::LaneKind::drum || ! juce::isPositiveAndBelow (l.index, DrumSynth::numVoices)) continue;
                for (int i = 0; i < juce::jlimit (0, seq::kMaxSteps, pat.length); ++i)
                    if (l.steps[(size_t) i].on) { out.insert (first + l.index); break; }
            }
        }
    }
    return (int) out.size();
}

juce::Range<int> ExportPanel::exportBars() const
{
    const auto& song = proc.getSequencer().song;
    if (juce::roundToInt (length.getValue()) == 1)
    {
        const int a = juce::jlimit (0, seq::kMaxSongBars - 1, song.loopStart);
        return { a, juce::jlimit (a, seq::kMaxSongBars - 1, song.loopEnd) + 1 };
    }
    return { 0, juce::jmax (0, song.lengthBars()) };
}

juce::String ExportPanel::rateName (int index) const
{
    if (index == 0) return "Same as Live (" + khz (proc.getHostSampleRate()) + ")";
    return khz (fixedRates[index]);
}

double ExportPanel::chosenRate() const
{
    const int i = juce::jlimit (0, (int) std::size (fixedRates) - 1, juce::roundToInt (rate.getValue()));
    if (recordMode() || i == 0) return proc.getHostSampleRate() > 0.0 ? proc.getHostSampleRate() : 48000.0;
    return fixedRates[i];
}

juce::File ExportPanel::chosenFolder() const
{
    const juce::String saved = proc.exportPrefs.getProperty ("folder", "");
    if (saved.isNotEmpty() && juce::File::isAbsolutePath (saved)) return juce::File (saved);
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("SliceLab Exports");
}

void ExportPanel::showFolder()
{
    folderButton.setButtonText ("Folder: " + chosenFolder().getFullPathName().replace (
                                    juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName(), "~"));
}

int ExportPanel::what() const noexcept
{
    return host.exportMainMix ? juce::jlimit (0, 2, juce::roundToInt (whatField.getValue())) : (int) whatStems;
}

void ExportPanel::chooseFolder()
{
    if (host.chooseExportFolder)
    {
        host.chooseExportFolder ([safe = juce::Component::SafePointer<ExportPanel> (this)] (const juce::File& folder)
        {
            if (safe == nullptr || folder == juce::File()) return;
            const auto settingsLock = safe->proc.lockSettings();
            safe->proc.exportPrefs.setProperty ("folder", folder.getFullPathName(), nullptr);
            safe->showFolder();
        });
        return;
    }
    auto start = chosenFolder();
    if (! start.isDirectory()) start = start.getParentDirectory();
    chooser = std::make_unique<juce::FileChooser> ("Choose where exports go", start);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<ExportPanel> (this)] (const juce::FileChooser& fc)
    {
        if (safe == nullptr || fc.getResult() == juce::File()) return;
        const auto settingsLock = safe->proc.lockSettings();
        safe->proc.exportPrefs.setProperty ("folder", fc.getResult().getFullPathName(), nullptr);
        safe->showFolder();
    });
}

void ExportPanel::setDefaultBars()
{
    const auto& sq = proc.getSequencer();
    const auto& pat = sq.patterns[(size_t) sq.patternIndex (juce::roundToInt (pattern.getValue()))];
    const double beats = pat.length * seq::stepBeats (pat.stepSize);
    bars.setValue (juce::jlimit (1, 64, (int) std::ceil (beats / 4.0 - 1.0e-9)));
}

void ExportPanel::savePrefs()
{
    const auto settingsLock = proc.lockSettings();
    auto& pr = proc.exportPrefs;
    pr.setProperty ("ends", juce::roundToInt (ends.getValue()), nullptr);
    pr.setProperty ("gridEnds", juce::roundToInt (gridEnds.getValue()), nullptr);
    pr.setProperty ("drumsSplit", drumsSplit, nullptr);
    pr.setProperty ("drums", juce::roundToInt (drums.getValue()), nullptr);
    pr.setProperty ("rate", juce::roundToInt (rate.getValue()), nullptr);
    pr.setProperty ("depth", juce::roundToInt (depth.getValue()), nullptr);
    pr.setProperty ("mix", mixToggle.getToggleState(), nullptr);
    if (host.exportMainMix) pr.setProperty ("what", juce::roundToInt (whatField.getValue()), nullptr);
}

void ExportPanel::updateControls()
{
    const bool grid = view == gridView, rec = recordMode();
    blurb = grid ? "Each ticked instrument becomes one WAV file that plays its patterns in order, exactly as arranged on the Grid. "
                   "Rows added with + (Drums 2, Bass 2 ...) play in their instrument's file. "
                   "All files start at the first bar and are the same length, so they line up in Live."
          : rec  ? "Records each sound while Live plays (so it catches anything Live's MIDI plays): arm it, then press play in Live. It stops when Live stops."
                 : "Renders one pattern on its own, offline, as one file per sound. Live doesn't need to play.";
    for (auto* f : { &length, &gridEnds }) f->setVisible (grid);
    for (auto* f : { &pattern, &bars, &ends, &drums }) f->setVisible (view == patternView);
    drums.setVisible (! grid);
    tempo.setVisible (! rec);
    mixToggle.setVisible (! grid);
    whatField.setVisible (grid && host.exportMainMix);
    dragFiles.setVisible (! host.exportMainMix);
    reveal.setVisible (! host.exportMainMix);
    for (auto* b : { &allButton, &noneButton }) b->setVisible (grid && ! gridRows.empty());
    back.setVisible (! grid);
    rate.setEnabled (! rec);
    if (rec) rate.setValue (0);
    const bool busy = proc.stemRecording != nullptr;
    more.setEnabled (! busy && job == nullptr);
    back.setEnabled (! busy && job == nullptr);
    if (grid)
    {
        const int n = tickedRows();
        const int files = tickedFiles();   // fewer than the rows when layered rows share their instrument's file
        goButton.setButtonText (job != nullptr ? juce::String ("Cancel")
                                : n == 0 || (files == 0 && what() != whatMix) ? juce::String ("Export")
                                : what() == whatMix ? juce::String ("Export the mix")
                                : "Export " + juce::String (filesEstimated ? "about " : "") + juce::String (files)
                                    + (files == 1 ? " file" : " files") + (what() == whatBoth ? " + mix" : ""));
        goButton.setTooltip (job == nullptr && filesEstimated && what() != whatMix
                                 ? "A file for each drum voice with steps in these bars (one that stays silent is left out), "
                                   "and one for each other instrument"
                                 : juce::String());
        goButton.setEnabled (job != nullptr || n > 0);
    }
    else
    {
        goButton.setButtonText (rec ? (busy ? "Stop" : "Arm") : (job != nullptr ? "Cancel" : "Render"));
        goButton.setEnabled (true);
    }
    resized();
    repaint();
}

void ExportPanel::rebuildList()
{
    rows.clear();
    gridRows.clear();
    if (view == gridView)
    {
        const auto& song = proc.getSequencer().song;
        rightWidth = 80;
        for (const auto& sr : song.rows)
            if (sr.kind == seq::RowKind::drums && ! sr.blocks.empty()) rightWidth = 250;   // room for the Drums row's split toggle
        for (int i = 0; i < (int) song.rows.size(); ++i)
        {
            if (song.rows[(size_t) i].blocks.empty()) continue;   // nothing arranged on it
            auto row = std::make_unique<GridRow> (*this, i);
            listContent.addAndMakeVisible (*row);
            gridRows.push_back (std::move (row));
        }
        emptyNote.setText ("The Grid is empty: place patterns on the Grid page, then export them here.", juce::dontSendNotification);
        emptyNote.setVisible (gridRows.empty());
    }
    else
    {
        const bool perVoice = juce::roundToInt (drums.getValue()) == 0;
        auto list = recordMode() ? stems::liveStems (proc, perVoice)
                                 : stems::patternStems (proc, juce::roundToInt (pattern.getValue()), perVoice);
        for (const int s : list)
        {
            auto row = std::make_unique<StemRow> (s, proc.getStemName (s), noteFor (s), true);
            row->tick.setToggleState (! skip[(size_t) s], juce::dontSendNotification);
            row->tick.onClick = [this, s, t = &row->tick] { skip[(size_t) s] = ! t->getToggleState(); };
            listContent.addAndMakeVisible (*row);
            rows.push_back (std::move (row));
        }
        emptyNote.setText (recordMode() ? juce::String() : "This pattern has no steps yet: add some on the Drums or Sequencer page.",
                           juce::dontSendNotification);
        emptyNote.setVisible (list.empty() && ! recordMode());
    }
    updateControls();
}

stems::Settings ExportPanel::makeSettings() const
{
    stems::Settings s;
    s.bpm = tempo.getValue();
    s.sampleRate = chosenRate();
    s.bitDepth = juce::roundToInt (depth.getValue()) == 1 ? 24 : 32;
    s.folder = chosenFolder();
    if (view == gridView)
    {
        s.song = true;
        const auto range = exportBars();
        s.songStartBar = range.getStart();
        s.songBars = juce::jmax (1, range.getLength());
        s.songEnds = juce::jlimit (0, 2, juce::roundToInt (gridEnds.getValue()));
        s.drumsPerVoice = drumsSplit;
        s.mix = what() != whatStems;
        s.skip.fill (true);
        for (const auto& r : gridRows)
        {
            if (! r->tick.getToggleState()) continue;
            s.songRows.push_back (r->row);
            if (what() != whatMix)   // the main mix alone: the ticked tracks play, only the mix is written
                for (const int k : stems::rowStems (proc, r->row, drumsSplit)) s.skip[(size_t) k] = false;
        }
        return s;
    }
    s.pattern = juce::jmax (0, juce::roundToInt (pattern.getValue()));
    s.bars = juce::roundToInt (bars.getValue());
    s.loopReady = juce::roundToInt (ends.getValue()) == 0;
    s.drumsPerVoice = juce::roundToInt (drums.getValue()) == 0;
    s.mix = mixToggle.getToggleState();
    s.skip = skip;
    return s;
}

void ExportPanel::go()
{
    if (recordMode())
    {
        if (proc.stemRecording != nullptr)
        {
            proc.stemRecordingResult = std::make_unique<stems::Result> (proc.stemRecording->finish());
            proc.stemRecording.reset();
            ++proc.stemRecordingResults;
            updateControls();
            return;   // the timer shows the result
        }
        auto rec = std::make_unique<stems::LiveRecording> (proc, makeSettings());
        if (! rec->isOk())
        {
            setStatus (rec->getError(), true);
            return;
        }
        proc.stemRecording = std::move (rec);
        lastFiles.clear();
        dragFiles.paths.clear();
        dragFiles.repaint();
        setStatus ("Armed: press play in Live.");
        updateControls();
        return;
    }

    if (job != nullptr)
    {
        job.reset();
        setStatus ("Cancelled.");
        updateControls();
        return;
    }
    lastFiles.clear();
    dragFiles.paths.clear();
    dragFiles.repaint();
    setStatus ("Rendering...");
    job = std::make_unique<stems::RenderJob> (proc, makeSettings(), [this] (const stems::Result& r)
    {
        job.reset();
        showResult (r);
        updateControls();
    });
    updateControls();
}

void ExportPanel::showResult (const stems::Result& r)
{
    lastFiles = r.files;
    dragFiles.paths.clear();
    for (const auto& f : r.files) dragFiles.paths.add (f.getFullPathName());
    dragFiles.repaint();
    if (r.files.isEmpty())
    {
        setStatus (r.error.isNotEmpty() ? r.error : "Nothing was exported.", true);
        return;
    }
    juce::String text = juce::String (r.files.size()) + (r.files.size() == 1 ? " file" : " files") + " in \"" + r.folder.getFileName() + "\"";
    if (r.files.size() > 1 && ! host.exportMainMix) text << ". Hold Cmd as you drop them on Live for a track each";
    if (host.exportWritten) host.exportWritten (r.folder);
    if (r.clipped) text << ". Some went over 0 dB and clipped in 24-bit: turn Master down or use 32-bit float.";
    if (r.error.isNotEmpty()) text << ". " << r.error;
    setStatus (text, r.clipped || r.error.isNotEmpty());
}

void ExportPanel::setStatus (const juce::String& text, bool error)
{
    status.setColour (juce::Label::textColourId, error ? theme::orange : theme::textSoft);
    status.setText (text, juce::dontSendNotification);
}

void ExportPanel::timerCallback()
{
    if (! isVisible()) { stopTimer(); return; }
    if (job != nullptr)
        setStatus ("Rendering... " + juce::String (juce::roundToInt (job->getProgress() * 100.0f)) + "%");
    if (auto* rec = proc.stemRecording.get())
    {
        const int st = rec->getState();
        if (st == SliceLabProcessor::StemCapture::armed) setStatus ("Armed: press play in Live.");
        else if (st == SliceLabProcessor::StemCapture::recording)
        {
            const int secs = (int) rec->getSeconds();
            setStatus ("Recording " + juce::String (secs / 60) + ":" + juce::String (secs % 60).paddedLeft ('0', 2)
                       + (rec->hadOverflow() ? " (some audio lost: the disk can't keep up)" : "") + ". Stops when Live stops.");
        }
    }
    if (proc.stemRecordingResults != lastResults)
    {
        lastResults = proc.stemRecordingResults;
        if (proc.stemRecordingResult != nullptr) showResult (*proc.stemRecordingResult);
        updateControls();
    }
}

//==============================================================================
void ExportPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.6f));
    g.setColour (theme::screen);
    g.fillRoundedRectangle (box.toFloat(), theme::corner (8.0f));
    g.setColour (theme::header);
    g.fillRoundedRectangle (titleArea.toFloat(), theme::corner (8.0f));
    g.fillRect (titleArea.withTrimmedTop (titleArea.getHeight() / 2));
    g.setColour (theme::bar);
    g.fillRect (bottomArea);
    g.setColour (theme::outline);
    g.drawRoundedRectangle (box.toFloat().reduced (0.5f), theme::corner (8.0f), 1.0f);

    g.setColour (theme::text);
    g.setFont (theme::font (20.0f, true));
    const juce::String title = view == gridView ? "Export Grid tracks" : view == patternView ? "Export one pattern" : "Record from Live";
    g.drawText (title, titleArea.withTrimmedLeft (back.isVisible() ? back.getRight() - box.getX() + 12 : 16), juce::Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (theme::font (15.0f));
    g.drawFittedText (blurb, blurbArea, juce::Justification::centredLeft, 2);

    // bar numbers above the Grid tracks' pictures
    if (view == gridView && ! gridRows.empty() && ! rulerArea.isEmpty())
    {
        const auto range = exportBars();
        const int n = juce::jmax (1, range.getLength());
        const float barW = (float) rulerArea.getWidth() / (float) n;
        const int every = n <= 16 ? 1 : n <= 32 ? 4 : 8;
        g.setFont (theme::font (12.0f));
        for (int i = 0; i < n; i += every)
            g.drawText (juce::String (range.getStart() + i + 1),
                        juce::Rectangle<float> ((float) rulerArea.getX() + (float) i * barW, (float) rulerArea.getY(), 40.0f, (float) rulerArea.getHeight()),
                        juce::Justification::centredLeft);
    }
}

void ExportPanel::resized()
{
    box = getLocalBounds().withSizeKeepingCentre (juce::jmin (getWidth() - 40, 860), juce::jmin (getHeight() - 40, 640));
    auto r = box;
    titleArea = r.removeFromTop (44);
    auto tr = titleArea;
    close.setBounds (tr.removeFromRight (44).reduced (8));
    tr.removeFromRight (4);
    more.setBounds (tr.removeFromRight (110).reduced (0, 8));
    back.setBounds (tr.withTrimmedLeft (8).removeFromLeft (130).reduced (0, 8));
    r = r.reduced (16, 0);

    blurbArea = r.removeFromTop (54).withTrimmedTop (8);

    auto results = r.removeFromBottom (54);
    auto bottom = r.removeFromBottom (72);
    bottomArea = bottom.withX (box.getX()).withWidth (box.getWidth());

    // the settings row
    auto fields = r.removeFromBottom (64).withTrimmedTop (8);
    auto place = [&fields] (DataField& f, int w) { if (f.isVisible()) { f.setBounds (fields.removeFromLeft (w).reduced (0, 2)); fields.removeFromLeft (12); } };
    if (view == gridView)
    {
        place (whatField, 170);
        place (length, 230);
        place (tempo, 110);
        place (gridEnds, 150);
    }
    else
    {
        place (pattern, 90);
        place (bars, 80);
        place (tempo, 110);
        place (ends, 130);
        place (drums, 130);
    }

    if (view == gridView)
    {
        auto sel = r.removeFromBottom (34).withTrimmedTop (6);
        allButton.setBounds (sel.removeFromLeft (100));
        sel.removeFromLeft (8);
        noneButton.setBounds (sel.removeFromLeft (110));
        rulerArea = r.removeFromTop (gridRows.empty() ? 0 : 18).withTrimmedLeft (30 + 150 + 8)
                        .withTrimmedRight (rightWidth + 8 + listView.getScrollBarThickness());
    }
    else
    {
        mixToggle.setBounds (r.removeFromBottom (34).withTrimmedTop (4));
        rulerArea = {};
    }
    listView.setBounds (r);
    const int h = view == gridView ? rowH : stemRowH;
    const int count = view == gridView ? (int) gridRows.size() : (int) rows.size();
    listContent.setSize (juce::jmax (1, listView.getWidth() - listView.getScrollBarThickness()), juce::jmax (h * 2, h * count));
    for (size_t i = 0; i < gridRows.size(); ++i) gridRows[i]->setBounds (0, (int) i * h, listContent.getWidth(), h);
    for (size_t i = 0; i < rows.size(); ++i) rows[i]->setBounds (0, (int) i * h, listContent.getWidth(), h);
    emptyNote.setBounds (listContent.getLocalBounds().withHeight (h * 2));

    bottom = bottom.reduced (0, 9);
    rate.setBounds (bottom.removeFromLeft (200));
    bottom.removeFromLeft (10);
    depth.setBounds (bottom.removeFromLeft (130));
    bottom.removeFromLeft (10);
    goButton.setBounds (bottom.removeFromRight (170).reduced (0, 6));
    bottom.removeFromRight (10);
    folderButton.setBounds (bottom.reduced (0, 6));

    results = results.reduced (0, 10);
    if (dragFiles.isVisible())
    {
        dragFiles.setBounds (results.removeFromLeft (230));
        results.removeFromLeft (10);
        reveal.setBounds (results.removeFromLeft (130));
        results.removeFromLeft (14);
    }
    status.setBounds (results);
}
