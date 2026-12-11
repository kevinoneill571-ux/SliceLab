#include "ExportPanel.h"

namespace
{
    constexpr double fixedRates[] { 0.0, 44100.0, 48000.0, 88200.0, 96000.0 };   // 0 = same as Live

    juce::String khz (double sr)
    {
        return juce::String (sr / 1000.0, std::abs (sr / 1000.0 - std::round (sr / 1000.0)) < 0.001 ? 0 : 1) + " kHz";
    }

    juce::String noteFor (const SliceLabProcessor& p, int stem)
    {
        if (stem >= SliceLabProcessor::stemDrumVoice0) return "Drums";
        if (stem == SliceLabProcessor::stemDrums) return "Every drum voice";
        if (stem == SliceLabProcessor::stemSampler) return "Program on screen";
        if (stem == SliceLabProcessor::stemBass) return "Bass page";
        if (stem >= SliceLabProcessor::stemTrack0) return "Track " + juce::String (stem - SliceLabProcessor::stemTrack0 + 1);
        juce::ignoreUnused (p);
        return {};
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
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (on ? theme::marker : theme::outline);
    g.drawRoundedRectangle (r, 5.0f, 1.0f);
    g.setFont (theme::font (15.0f, true));
    g.drawText (juce::String::fromUTF8 ("\xe2\xa0\xbf  ") + (on ? "Drag " + juce::String (paths.size()) + (paths.size() == 1 ? " stem" : " stems") + " into Live"
                                                                : juce::String ("Drag stems into Live")),
                getLocalBounds(), juce::Justification::centred);
}

void ExportPanel::DragFiles::mouseDrag (const juce::MouseEvent&)
{
    if (dragging || paths.isEmpty()) return;
    dragging = true;
    juce::DragAndDropContainer::performExternalDragDropOfFiles (paths, false, this, [this] { dragging = false; });
}

//==============================================================================
ExportPanel::ExportPanel (SliceLabProcessor& p) : proc (p)
{
    close.setTooltip ("Close (an export keeps going)");
    close.onClick = [this] { setVisible (false); if (onClose) onClose(); };
    addAndMakeVisible (close);

    mode.onChange = [this] (int) { updateModeControls(); rebuildList(); savePrefs(); };
    addAndMakeVisible (mode);
    blurb.setFont (theme::font (15.0f));
    blurb.setColour (juce::Label::textColourId, theme::textDim);
    addAndMakeVisible (blurb);

    pattern.setTooltip ("Song: the whole song on the Grid page, one file per track. Or one sequencer pattern.");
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
    drums.setTooltip ("Each drum voice as its own stem (Kick, Snare ...), or all the drums in one");
    drums.onChange = [this] { rebuildList(); savePrefs(); };
    format.setChoices ({ "WAV" });
    format.setTooltip ("Stems are WAV files");
    rate.setTooltip ("Same as Live means Live plays the files as they are, with no conversion");
    rate.onChange = [this] { savePrefs(); };
    depth.setChoices ({ "32-bit float", "24-bit" });
    depth.setTooltip ("32-bit float keeps exactly what SliceLab makes and can't clip. 24-bit files are smaller.");
    depth.onChange = [this] { savePrefs(); };
    for (auto* f : { &pattern, &bars, &tempo, &ends, &drums, &format, &rate, &depth }) addAndMakeVisible (f);

    listView.setViewedComponent (&listContent, false);
    listView.setScrollBarsShown (true, false);
    addAndMakeVisible (listView);
    emptyNote.setFont (theme::font (15.0f));
    emptyNote.setColour (juce::Label::textColourId, theme::textDim);
    emptyNote.setJustificationType (juce::Justification::centred);
    listContent.addChildComponent (emptyNote);

    mixToggle.setColour (juce::ToggleButton::tickColourId, theme::marker);
    mixToggle.onClick = [this] { savePrefs(); };
    addAndMakeVisible (mixToggle);

    folderButton.setTooltip ("Where the stems go: each export makes its own folder in here");
    folderButton.onClick = [this] { chooseFolder(); };
    addAndMakeVisible (folderButton);
    goButton.getProperties().set ("primary", true);
    goButton.onClick = [this] { go(); };
    addAndMakeVisible (goButton);
    reveal.onClick = [this] { if (! lastFiles.isEmpty()) lastFiles.getFirst().revealToUser(); };
    addAndMakeVisible (reveal);
    dragFiles.setTooltip ("Drag onto Live. Hold Cmd as you drop to put each stem on its own audio track "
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
    mode.setSelected (proc.stemRecording != nullptr ? 1 : juce::jlimit (0, 1, (int) pr.getProperty ("mode", 0)));
    const auto& sq = proc.getSequencer();
    juce::StringArray pats { "Song" };
    for (int i = 1; i <= sq.patternCount(); ++i) pats.add (juce::String (i).paddedLeft ('0', 2));
    pattern.setChoices (pats);
    pattern.setValue (sq.playsSong() ? 0 : sq.current.load() + 1);
    setDefaultBars();
    tempo.setValue (proc.getHostBpm());
    ends.setValue (juce::jlimit (0, 1, (int) pr.getProperty ("ends", 0)));
    drums.setValue (juce::jlimit (0, 1, (int) pr.getProperty ("drums", 1)));
    format.setValue (0);
    juce::StringArray rates { rateName (0) };
    for (int i = 1; i < (int) std::size (fixedRates); ++i) rates.add (khz (fixedRates[i]));
    rate.setChoices (rates);
    rate.setValue (juce::jlimit (0, (int) std::size (fixedRates) - 1, (int) pr.getProperty ("rate", 0)));
    depth.setValue (juce::jlimit (0, 1, (int) pr.getProperty ("depth", 0)));
    mixToggle.setToggleState (pr.getProperty ("mix", false), juce::dontSendNotification);
    folderButton.setButtonText ("Folder: " + chosenFolder().getFullPathName().replace (
                                    juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName(), "~"));
    updateModeControls();
    rebuildList();
    setVisible (true);
    toFront (true);
    startTimerHz (15);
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
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("SliceLab Stems");
}

void ExportPanel::chooseFolder()
{
    auto start = chosenFolder();
    if (! start.isDirectory()) start = start.getParentDirectory();
    chooser = std::make_unique<juce::FileChooser> ("Choose where stems go", start);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<ExportPanel> (this)] (const juce::FileChooser& fc)
    {
        if (safe == nullptr || fc.getResult() == juce::File()) return;
        safe->proc.exportPrefs.setProperty ("folder", fc.getResult().getFullPathName(), nullptr);
        safe->open();
    });
}

void ExportPanel::setDefaultBars()
{
    const bool song = songChosen();
    bars.setEnabled (! song);
    ends.setEnabled (! song);
    if (song)
    {
        bars.setRange (1, seq::kMaxSongBars, 1);
        bars.setValue (juce::jmax (1, proc.getSequencer().song.lengthBars()));
        ends.setValue (1);   // a song ends with its tails
        return;
    }
    bars.setRange (1, 64, 1);
    ends.setValue (juce::jlimit (0, 1, (int) proc.exportPrefs.getProperty ("ends", 0)));
    const auto& pat = proc.getSequencer().patterns[(size_t) (juce::roundToInt (pattern.getValue()) - 1)];
    const double beats = pat.length * seq::stepBeats (pat.stepSize);
    bars.setValue (juce::jlimit (1, 64, (int) std::ceil (beats / 4.0 - 1.0e-9)));
}

void ExportPanel::savePrefs()
{
    auto& pr = proc.exportPrefs;
    pr.setProperty ("mode", mode.getSelected(), nullptr);
    if (! songChosen()) pr.setProperty ("ends", juce::roundToInt (ends.getValue()), nullptr);
    pr.setProperty ("drums", juce::roundToInt (drums.getValue()), nullptr);
    pr.setProperty ("rate", juce::roundToInt (rate.getValue()), nullptr);
    pr.setProperty ("depth", juce::roundToInt (depth.getValue()), nullptr);
    pr.setProperty ("mix", mixToggle.getToggleState(), nullptr);
}

void ExportPanel::updateModeControls()
{
    const bool rec = recordMode();
    blurb.setText (rec ? "Records each sound while Live plays: arm it, then press play in Live. It stops when Live stops."
                       : "Renders the song on the Grid page, or one pattern, offline. Live doesn't need to play.",
                   juce::dontSendNotification);
    for (auto* f : { &pattern, &bars, &tempo, &ends }) f->setVisible (! rec);
    rate.setEnabled (! rec);
    if (rec) rate.setValue (0);
    const bool busy = proc.stemRecording != nullptr;
    mode.setEnabled (! busy && job == nullptr);
    goButton.setButtonText (rec ? (busy ? "Stop" : "Arm") : (job != nullptr ? "Cancel" : "Render"));
    resized();
}

void ExportPanel::rebuildList()
{
    const bool perVoice = juce::roundToInt (drums.getValue()) == 0;
    auto list = recordMode() ? stems::liveStems (proc, perVoice)
              : songChosen() ? stems::songStems (proc, perVoice)
                             : stems::patternStems (proc, juce::roundToInt (pattern.getValue()) - 1, perVoice);
    rows.clear();
    for (const int s : list)
    {
        auto row = std::make_unique<StemRow> (s, proc.getStemName (s), noteFor (proc, s), true);
        row->tick.setToggleState (! skip[(size_t) s], juce::dontSendNotification);
        row->tick.onClick = [this, s, t = &row->tick] { skip[(size_t) s] = ! t->getToggleState(); };
        listContent.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    if (! recordMode() && std::find (list.begin(), list.end(), (int) SliceLabProcessor::stemBass) == list.end())
    {
        auto row = std::make_unique<StemRow> (SliceLabProcessor::stemBass, "Bass",
                                              "No bass notes here: add a Bass lane on the Sequencer page, or use Record from Live", false);
        listContent.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    emptyNote.setText (recordMode() ? juce::String()
                       : songChosen() ? "The song is empty: place patterns on the Grid page."
                                      : "This pattern has no steps yet: add some on the Drums or Sequencer page.",
                       juce::dontSendNotification);
    emptyNote.setVisible (list.empty() && ! recordMode());
    resized();
}

stems::Settings ExportPanel::makeSettings() const
{
    stems::Settings s;
    s.song = songChosen();
    s.pattern = juce::jmax (0, juce::roundToInt (pattern.getValue()) - 1);
    s.bars = juce::roundToInt (bars.getValue());
    s.bpm = tempo.getValue();
    s.loopReady = juce::roundToInt (ends.getValue()) == 0;
    s.drumsPerVoice = juce::roundToInt (drums.getValue()) == 0;
    s.mix = mixToggle.getToggleState();
    s.sampleRate = chosenRate();
    s.bitDepth = juce::roundToInt (depth.getValue()) == 1 ? 24 : 32;
    s.folder = chosenFolder();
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
            updateModeControls();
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
        updateModeControls();
        return;
    }

    if (job != nullptr)
    {
        job.reset();
        setStatus ("Cancelled.");
        updateModeControls();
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
        updateModeControls();
    });
    updateModeControls();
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
    juce::String text = juce::String (r.files.size()) + (r.files.size() == 1 ? " stem" : " stems") + " in \"" + r.folder.getFileName() + "\"";
    if (r.files.size() > 1) text << ". Hold Cmd as you drop them on Live for a track each";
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
        updateModeControls();
    }
}

//==============================================================================
void ExportPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.6f));
    g.setColour (theme::screen);
    g.fillRoundedRectangle (box.toFloat(), 8.0f);
    g.setColour (theme::header);
    g.fillRoundedRectangle (titleArea.toFloat(), 8.0f);
    g.fillRect (titleArea.withTrimmedTop (titleArea.getHeight() / 2));
    g.setColour (theme::bar);
    g.fillRect (bottomArea);
    g.setColour (theme::outline);
    g.drawRoundedRectangle (box.toFloat().reduced (0.5f), 8.0f, 1.0f);

    g.setColour (theme::text);
    g.setFont (theme::font (20.0f, true));
    g.drawText ("Export stems", titleArea.withTrimmedLeft (16), juce::Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (theme::font (14.0f));
    g.drawText ("Stems (only ones that make sound are written)", listTitleArea, juce::Justification::centredLeft);
}

void ExportPanel::resized()
{
    box = getLocalBounds().withSizeKeepingCentre (juce::jmin (getWidth() - 40, 820), juce::jmin (getHeight() - 40, 640));
    auto r = box;
    titleArea = r.removeFromTop (44);
    close.setBounds (titleArea.withTrimmedLeft (titleArea.getWidth() - 44).reduced (8));
    r = r.reduced (16, 0);

    auto modeRow = r.removeFromTop (52).withTrimmedTop (10);
    mode.setBounds (modeRow.removeFromLeft (320).reduced (0, 4));
    modeRow.removeFromLeft (14);
    blurb.setBounds (modeRow);

    auto fields = r.removeFromTop (60).withTrimmedTop (8);
    const int fw = 132;
    if (! recordMode())
        for (auto* f : { &pattern, &bars, &tempo, &ends })
        {
            f->setBounds (fields.removeFromLeft (fw).reduced (0, 2));
            fields.removeFromLeft (10);
        }
    drums.setBounds (fields.removeFromLeft (fw).reduced (0, 2));

    auto results = r.removeFromBottom (54);
    auto bottom = r.removeFromBottom (72);
    bottomArea = bottom.withX (box.getX()).withWidth (box.getWidth());

    listTitleArea = r.removeFromTop (28).withTrimmedTop (6);
    mixToggle.setBounds (r.removeFromBottom (34).withTrimmedTop (4));
    listView.setBounds (r);
    const int rowH = 30;
    listContent.setSize (juce::jmax (1, listView.getWidth() - listView.getScrollBarThickness()),
                         juce::jmax (rowH * 2, rowH * (int) rows.size()));
    for (size_t i = 0; i < rows.size(); ++i)
        rows[i]->setBounds (0, (int) i * rowH, listContent.getWidth(), rowH);
    emptyNote.setBounds (listContent.getLocalBounds().withHeight (rowH * 2));

    bottom = bottom.reduced (0, 9);
    format.setBounds (bottom.removeFromLeft (80));
    bottom.removeFromLeft (10);
    rate.setBounds (bottom.removeFromLeft (200));
    bottom.removeFromLeft (10);
    depth.setBounds (bottom.removeFromLeft (130));
    bottom.removeFromLeft (10);
    goButton.setBounds (bottom.removeFromRight (120).reduced (0, 6));
    bottom.removeFromRight (10);
    folderButton.setBounds (bottom.reduced (0, 6));

    results = results.reduced (0, 10);
    dragFiles.setBounds (results.removeFromLeft (230));
    results.removeFromLeft (10);
    reveal.setBounds (results.removeFromLeft (130));
    results.removeFromLeft (14);
    status.setBounds (results);
}
