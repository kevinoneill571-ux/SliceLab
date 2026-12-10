#include "PluginEditor.h"

using namespace slicelab;

SliceLabEditor::SliceLabEditor (SliceLabProcessor& p)
    : AudioProcessorEditor (p), proc (p),
      wave (p), tuneStrip (p), chopPanel (p, wave), trimPanel (p, wave), slicePanel (p), processPanel (p, wave), trackWave (p), trackPanel (p),
      library (p), samplerScreen (p), samplerPanel (p), bassView (p), drumView (p), seqView (p), gridView (p), patternsView (p),
      transport (p), pads (p)
{
    setLookAndFeel (&lnf);

    // ---- header
    viewSwitch.onChange = [this] (int b) { setViewMode (pageOfButton[juce::jlimit (0, numPageButtons - 1, b)]); };
    addAndMakeVisible (viewSwitch);

    sampleBox.onClick = [this] { if (tracksMode()) showTrackMenu(); else openFileChooser(); };
    addAndMakeVisible (sampleBox);

    prevArrow.onClick = [this]
    {
        if (tracksMode()) gotoTrack (proc.currentTrack - 1);
        else              gotoProgram (proc.getCurrentProgramIndex() - 1);
    };
    nextArrow.onClick = [this]
    {
        if (tracksMode()) gotoTrack (proc.currentTrack + 1);
        else              gotoProgram (proc.getCurrentProgramIndex() + 1);
    };
    addAndMakeVisible (prevArrow);
    addAndMakeVisible (nextArrow);

    libraryButton.setClickingTogglesState (true);
    libraryButton.setTooltip ("Show every program in the sample library");
    libraryButton.onClick = [this] { showLibrary (libraryButton.getToggleState()); };
    addAndMakeVisible (libraryButton);

    statusLabel.setFont (theme::font (14.0f));
    statusLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (statusLabel);

    undoButton.setTooltip ("Undo (Cmd+Z)");
    redoButton.setTooltip ("Redo (Cmd+Shift+Z)");
    undoButton.onClick = [this] { proc.undo(); setStatus ("Undo"); };
    redoButton.onClick = [this] { proc.redo(); setStatus ("Redo"); };
    addAndMakeVisible (undoButton);
    addAndMakeVisible (redoButton);

    master.setRange (-48.0, 12.0, 0.1);
    master.setDragScale (0.15);
    master.setWheelStep (0.5);
    master.textFromValue = [] (double v) { return (v > 0 ? "+" : "") + juce::String (v, 1) + " dB"; };
    masterAttachment = std::make_unique<juce::ParameterAttachment> (*proc.apvts.getParameter ("master"),
                                                                    [this] (float v) { master.setValue (v); });
    master.onGestureStart = [this] { masterAttachment->beginGesture(); };
    master.onGestureEnd   = [this] { masterAttachment->endGesture(); };
    master.onChange = [this]
    {
        if (master.isDragging()) masterAttachment->setValueAsPartOfGesture ((float) master.getValue());
        else                     masterAttachment->setValueAsCompleteGesture ((float) master.getValue());
    };
    masterAttachment->sendInitialUpdate();
    addAndMakeVisible (master);

    tempo.setRange (20.0, 300.0, 0.1);
    tempo.setDragScale (0.25);
    tempo.setWheelStep (1.0);
    tempo.textFromValue = [] (double v) { return juce::String (v, 1); };
    tempo.setValue (proc.getOwnTempo());
    tempo.onChange = [this] { proc.setOwnTempo (tempo.getValue()); };
    tempo.setTooltip ("Tempo in BPM, for the sequencer, the Grid song and the bass");
    if (proc.isStandaloneApp()) addAndMakeVisible (tempo);
    exportButton.setTooltip ("Export stems: every sound as its own WAV file, for audio tracks in Live");
    exportButton.onClick = [this] { exportPanel.open(); };
    exportButton.getProperties().set ("redToggle", true);   // red while recording stems
    addAndMakeVisible (exportButton);

    // ---- screen
    addAndMakeVisible (wave);
    addAndMakeVisible (tuneStrip);
    wave.onCueChanged = [this] { chopPanel.refresh(); };
    for (juce::Component* c : { (juce::Component*) &chopPanel, (juce::Component*) &trimPanel, (juce::Component*) &slicePanel,
                                (juce::Component*) &processPanel })
        addChildComponent (c);
    chopPanel.onStatus = trimPanel.onStatus = processPanel.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };

    addChildComponent (samplerScreen);
    addChildComponent (samplerPanel);
    samplerScreen.onThresholdChanged = [this] { samplerPanel.refresh(); };
    samplerPanel.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    samplerPanel.onKept = [this] (int idx)
    {
        setViewMode (0);
        if (proc.getProgramSwitchCount() != lastProgramSwitch) programChanged();
        showTab (Tab::chop);
        chopPanel.loadSettings();
        setStatus ("Take kept as program " + juce::String (idx + 1) + " with "
                   + juce::String (proc.getData().slices.size()) + " slices");
    };
    addChildComponent (bassView);
    addChildComponent (bassView.presetBar);
    addChildComponent (drumView);
    addChildComponent (drumView.channel);
    addChildComponent (seqView);
    addChildComponent (gridView);
    gridView.onOpenPattern = [this] (int pattern)
    {
        proc.editSequencer ([pattern] (seq::Sequencer& s) { s.current = juce::jlimit (0, seq::kNumPatterns - 1, pattern); });
        setViewMode (SliceLabProcessor::kSeqPage);
    };
    addChildComponent (patternsView);
    patternsView.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    addChildComponent (transport);
    bassView.onStatus = [this] (const juce::String& s, bool err)
    {
        setStatus (s, err);
        if (err && statusLabel.getWidth() < 120)   // no room for the status line next to the preset bar
            juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                                              .withTitle ("Bass preset").withMessage (s).withButton ("OK")
                                              .withAssociatedComponent (this), nullptr);
    };
    addChildComponent (trackWave);
    addChildComponent (trackPanel);
    trackWave.onStatus = trackPanel.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    library.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    library.onClose = [this] { showLibrary (false); };
    addChildComponent (library);

    // ---- bottom bar
    chopTab.onClick    = [this] { showTab (Tab::chop); };
    trimTab.onClick    = [this] { showTab (Tab::trim); };
    padTab.onClick     = [this] { showTab (Tab::pad); };
    processTab.onClick = [this] { showTab (Tab::process); };
    for (auto* t : { &chopTab, &trimTab, &padTab, &processTab }) addAndMakeVisible (t);

    zoomOut.onClick = [this] { wave.zoomBy (2.0); };
    zoomIn.onClick  = [this] { wave.zoomBy (0.5); };
    zoomOut.setTooltip ("Zoom out (or use the scroll wheel over the waveform)");
    zoomIn.setTooltip ("Zoom in");

    playButton.setTooltip ("Hold to play the selected slice / pad");
    playButton.onStateChange = [this]
    {
        if (playButton.isDown() && playingIndex < 0)
        {
            if (tracksMode())
            {
                if (proc.currentTrack >= proc.getNumTracks()
                    || ! proc.getTrack (proc.currentTrack).padHasChop (proc.selectedTrackPad)) return;
                playingSource = proc.currentTrack;
                playingIndex = proc.selectedTrackPad;
            }
            else
            {
                if (! proc.getData().hasAudio()) return;
                playingSource = SliceLabProcessor::kEditorSource;
                playingIndex = proc.getSelectedSlice();
            }
            proc.uiNoteOn (playingSource, playingIndex, 0.9f);
        }
        else if (! playButton.isDown())
        {
            stopPlayButton();
        }
    };

    slicePlus.setTooltip ("Split the slice at the cue point (click the waveform to set it)");
    slicePlus.onClick = [this]
    {
        if (! proc.getData().hasAudio()) { setStatus ("Load a sample first", true); return; }
        const int before = (int) proc.getData().slices.size();
        wave.splitAt (wave.getCue());
        if ((int) proc.getData().slices.size() == before)
            setStatus ("Click the waveform inside a slice to set the cue point first", true);
        else
            setStatus ("Added a slice at the cue point");
    };
    for (auto* b : { &zoomOut, &zoomIn, &playButton, &slicePlus }) addAndMakeVisible (b);

    sliceToTrack.getProperties().set ("primary", true);
    sliceToTrack.setTooltip ("Copy the sample and its chops into a new track: chop 1 on pad 1, chop 2 on pad 2...\n"
                             "Each track plays from its own MIDI channel.");
    sliceToTrack.onClick = [this] { doSliceToNewTrack(); };
    addAndMakeVisible (sliceToTrack);

    prevTrack.onClick = [this] { gotoTrack (proc.currentTrack - 1); };
    nextTrack.onClick = [this] { gotoTrack (proc.currentTrack + 1); };
    resetPads.setTooltip ("Put the chops back on the pads in order (chop 1 on pad 1...), with default settings");
    resetPads.onClick = [this]
    {
        if (proc.currentTrack >= proc.getNumTracks()) return;
        proc.resetTrackPads (proc.currentTrack);
        setStatus ("Pads reset: chop 1 on pad 1, chop 2 on pad 2...");
    };
    deleteTake.setTooltip ("Clears the take you just recorded and stays on its pattern, so the next REC records into the same slot. "
                           "During a take it stops it and clears it.");
    deleteTake.onClick = [this] { askDeleteTake(); };
    for (auto* b : { &prevTrack, &nextTrack, &resetPads, &deleteTake }) addChildComponent (b);

    // ---- pads
    addAndMakeVisible (pads);
    pads.onTrackPadSelected = [this] { refreshAll(); };
    pads.onPadPress = [this] (int)
    {
        // Sampler, Slice method: while recording, pads drop slice marks
        if (samplerMode() && proc.sampler.sliceMethod && proc.getRecState() == SliceLabProcessor::RecState::recording)
        {
            proc.addRecordingMark();
            return true;
        }
        return false;
    };

    showTab (Tab::chop);
    addChildComponent (exportPanel);   // last, so it covers everything
    exportPanel.onClose = [this] { grabKeyboardFocus(); };
    setResizable (true, true);
    setResizeLimits (1000, 800, 2200, 1500);
    setSize (1100, 880);
    setWantsKeyboardFocus (true);

    lastAudioRevision = proc.getAudioRevision();
    lastProgramSwitch = proc.getProgramSwitchCount();
    wave.audioChanged();
    wave.zoomToFit();
    setViewMode (proc.viewMode);
    refreshAll();
    startTimerHz (30);
}

SliceLabEditor::~SliceLabEditor()
{
    stopTimer();
    stopPlayButton();
    setLookAndFeel (nullptr);
}

//==============================================================================
void SliceLabEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::chassis);

    g.setColour (theme::screen);
    g.fillRoundedRectangle (screenArea.toFloat(), 6.0f);

    if (fullPage())
    {
        g.saveState();
        g.reduceClipRegion (screenArea);
        g.setColour (theme::header);
        g.fillRect (headerArea);
        g.restoreState();
        return;
    }

    g.saveState();
    g.reduceClipRegion (screenArea);
    g.setColour (theme::header);
    g.fillRect (headerArea);
    g.setColour (theme::bar);
    g.fillRect (barArea);
    g.restoreState();

    g.setColour (theme::divider);
    g.drawHorizontalLine (panelArea.getY(), (float) panelArea.getX() + 10, (float) panelArea.getRight() - 10);

    if (samplerMode())
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (14.0f));
        g.drawText ("Takes you keep are added to your library as new programs",
                    barArea.reduced (16, 0), juce::Justification::centredLeft);
    }

    // ZOOM - + group
    if (editMode())
    {
    g.setColour (theme::control);
    g.fillRoundedRectangle (zoomArea.toFloat(), 3.0f);
    g.setColour (theme::outline);
    g.drawRoundedRectangle (zoomArea.toFloat().reduced (0.5f), 3.0f, 1.0f);
    g.setColour (theme::text);
    g.setFont (theme::font (15.0f, true));
    g.drawText ("ZOOM", zoomArea, juce::Justification::centred);
    }

    g.setColour (theme::padPanel);
    g.fillRoundedRectangle (padArea.toFloat(), 6.0f);
}

void SliceLabEditor::resized()
{
    auto r = getLocalBounds().reduced (10);
    const int padH = juce::jlimit (280, 480, (int) (getHeight() * 0.42));
    if (fullPage()) padArea = {};   // the Bass, Drums and Sequencer pages have the whole window
    else
    {
        padArea = r.removeFromBottom (padH);
        r.removeFromBottom (10);
    }
    screenArea = r;

    auto s = screenArea;
    headerArea = s.removeFromTop (58);
    bassView.setBounds (s);
    drumView.setBounds (s);
    seqView.setBounds (s);
    gridView.setBounds (s);
    patternsView.setBounds (s);
    barArea = s.removeFromBottom (46);
    panelArea = s.removeFromBottom (132);
    trackWave.setBounds (s);
    samplerScreen.setBounds (s);
    library.setBounds (s);
    tuneStrip.setBounds (s.removeFromBottom (76));
    wave.setBounds (s);

    exportPanel.setBounds (getLocalBounds());

    // header
    auto h = headerArea.reduced (10, 7);
    // Master, with the standalone app's Tempo to its left
    auto placeMaster = [&]
    {
        master.setBounds (h.removeFromRight (104));
        if (proc.isStandaloneApp())
        {
            h.removeFromRight (10);
            tempo.setBounds (h.removeFromRight (84));
        }
    };
    viewSwitch.setBounds (h.removeFromLeft (500).reduced (0, 4));
    h.removeFromLeft (10);
    exportButton.setBounds (h.removeFromRight (76).reduced (0, 7));
    h.removeFromRight (10);
    if (gridMode() || patternsMode())
    {
        placeMaster();
        h.removeFromRight (10);
        statusLabel.setBounds (h);
        return;
    }
    if (drumMode() || seqMode())
    {
        placeMaster();
        h.removeFromRight (10);
        if (drumMode())
        {
            drumView.channel.setBounds (h.removeFromRight (90));
            h.removeFromRight (10);
        }
        transport.setBounds (h.removeFromLeft (juce::jmin (h.getWidth(), 400)));
        h.removeFromLeft (14);
        statusLabel.setBounds (h);
        return;
    }
    if (bassMode())
    {
        placeMaster();
        h.removeFromRight (14);
        const int statusW = juce::jmax (0, h.getWidth() - 640);
        statusLabel.setBounds (h.removeFromRight (statusW));
        bassView.presetBar.setBounds (h);
        return;
    }
    prevArrow.setBounds (h.removeFromLeft (34).reduced (0, 6));
    h.removeFromLeft (4);
    // leave the status text at least ~220 px next to the undo / master controls
    const int rightSide = 104 + (proc.isStandaloneApp() ? 94 : 0) + 10 + (editMode() ? 60 + 6 + 60 : 0) + 14 + 160;
    const int besideBox = 4 + 34 + (editMode() ? 10 + 90 : 0);
    sampleBox.setBounds (h.removeFromLeft (juce::jlimit (200, 400, h.getWidth() - rightSide - besideBox)));
    h.removeFromLeft (4);
    nextArrow.setBounds (h.removeFromLeft (34).reduced (0, 6));
    if (editMode())
    {
        h.removeFromLeft (10);
        libraryButton.setBounds (h.removeFromLeft (90).reduced (0, 6));
    }

    placeMaster();
    h.removeFromRight (10);
    if (editMode())
    {
        redoButton.setBounds (h.removeFromRight (60).reduced (0, 7));
        h.removeFromRight (6);
        undoButton.setBounds (h.removeFromRight (60).reduced (0, 7));
    }
    h.removeFromRight (14);
    statusLabel.setBounds (h);

    for (auto* panel : { (juce::Component*) &chopPanel, (juce::Component*) &trimPanel, (juce::Component*) &slicePanel,
                         (juce::Component*) &processPanel, (juce::Component*) &trackPanel, (juce::Component*) &samplerPanel })
        panel->setBounds (panelArea);

    // bottom bar
    auto b = barArea.reduced (10, 6);
    if (tracksMode())
    {
        prevTrack.setBounds (b.removeFromLeft (120));
        b.removeFromLeft (6);
        nextTrack.setBounds (b.removeFromLeft (120));
        b.removeFromLeft (6);
        resetPads.setBounds (b.removeFromLeft (120));
        playButton.setBounds (b.removeFromRight (140));
        // record what you play on the pads into a pattern, as on the Drums and Sequencer pages
        b.removeFromLeft (24);
        transport.setBounds (b.removeFromLeft (juce::jmin (b.getWidth(), 400)));
        b.removeFromLeft (8);
        b.removeFromRight (8);   // a gap before Play
        deleteTake.setBounds (b.removeFromLeft (juce::jmin (b.getWidth(), 120)));
    }
    else if (editMode())
    {
        for (auto* t : { &chopTab, &trimTab, &padTab, &processTab })
        {
            t->setBounds (b.removeFromLeft (94).withTrimmedTop (-6));
            b.removeFromLeft (4);
        }
        b.removeFromLeft (12);
        sliceToTrack.setBounds (b.removeFromRight (180));
        b.removeFromRight (8);
        slicePlus.setBounds (b.removeFromRight (90));
        b.removeFromRight (8);
        playButton.setBounds (b.removeFromRight (90));
        b.removeFromRight (8);
        zoomArea = b;
        zoomOut.setBounds (zoomArea.withWidth (50).reduced (3));
        zoomIn.setBounds (zoomArea.withTrimmedLeft (zoomArea.getWidth() - 50).reduced (3));
    }

    pads.setBounds (padArea);
}

void SliceLabEditor::askDeleteTake()
{
    const auto& s = proc.getSequencer();
    const int idx = s.lastTake.load();
    if (idx < 0) return;
    auto doIt = [this]
    {
        const int i = proc.deleteLastTake();
        if (i >= 0) setStatus ("Take deleted: Pattern " + juce::String (i + 1) + " is empty, so REC records into it again");
        transport.refresh();
    };
    if (! s.patternInSong (idx)) { doIt(); return; }
    juce::Component::SafePointer<SliceLabEditor> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete the take in pattern " + juce::String (idx + 1) + "?",
                                        "The Grid's song uses this pattern. Deleting the take also removes its blocks from the song.",
                                        "Delete", "Cancel", this,
                                        juce::ModalCallbackFunction::create ([safe, doIt] (int r) { if (safe != nullptr && r == 1) doIt(); }));
}

void SliceLabEditor::setViewMode (int mode)
{
    stopPlayButton();
    proc.viewMode = juce::jlimit (0, (int) SliceLabProcessor::kLastPage, mode);
    const bool ed = editMode(), tr = tracksMode(), sm = samplerMode(), bm = bassMode(), dm = drumMode(), qm = seqMode(), gm = gridMode();
    // the Grid page plays the song; the Drums and Sequencer pages play the pattern you're editing
    if (gm || dm || qm || tr || patternsMode()) proc.getSequencerUnlocked().songMode = gm;   // the Patterns page plays one pattern
    const bool full = fullPage();
    for (int b = 0; b < numPageButtons; ++b)
        if (pageOfButton[b] == proc.viewMode) viewSwitch.setSelected (b);

    for (juce::Component* c : { (juce::Component*) &wave, (juce::Component*) &tuneStrip, (juce::Component*) &chopTab,
                                (juce::Component*) &trimTab, (juce::Component*) &padTab,
                                (juce::Component*) &processTab, (juce::Component*) &zoomOut, (juce::Component*) &zoomIn,
                                (juce::Component*) &slicePlus, (juce::Component*) &sliceToTrack,
                                (juce::Component*) &undoButton, (juce::Component*) &redoButton,
                                (juce::Component*) &libraryButton })
        c->setVisible (ed);
    library.setVisible (ed && libraryButton.getToggleState());
    for (juce::Component* c : { (juce::Component*) &trackWave, (juce::Component*) &trackPanel,
                                (juce::Component*) &prevTrack, (juce::Component*) &nextTrack,
                                (juce::Component*) &resetPads, (juce::Component*) &deleteTake })
        c->setVisible (tr);
    for (juce::Component* c : { (juce::Component*) &samplerScreen, (juce::Component*) &samplerPanel })
        c->setVisible (sm);
    for (juce::Component* c : { (juce::Component*) &sampleBox, (juce::Component*) &prevArrow, (juce::Component*) &nextArrow })
        c->setVisible (! sm && ! full);
    playButton.setVisible (! sm && ! full);
    playButton.setButtonText (tr ? "Play slice" : "Play");
    playButton.setTooltip (tr ? "Hold to play the selected pad's slice (pad A01, chop 1, to start with). Click a pad to choose another."
                              : "Hold to play the selected slice");
    bassView.setVisible (bm);
    bassView.presetBar.setVisible (bm);
    drumView.setVisible (dm);
    drumView.channel.setVisible (dm);
    seqView.setVisible (qm);
    gridView.setVisible (gm);
    patternsView.setVisible (patternsMode());
    transport.setVisible (dm || qm || tr);
    pads.setVisible (! full);
    if (bm) bassView.refresh();
    if (dm) drumView.refresh();
    if (qm) seqView.refresh();
    if (gm) { gridView.refresh(); gridView.grabKeyboardFocus(); }
    if (patternsMode()) patternsView.refresh();
    if (dm || qm || tr) transport.refresh();

    if (ed)
    {
        showTab (currentTab);
    }
    else
    {
        for (juce::Component* c : { (juce::Component*) &chopPanel, (juce::Component*) &trimPanel,
                                    (juce::Component*) &slicePanel, (juce::Component*) &processPanel })
            c->setVisible (false);
    }
    if (sm) samplerPanel.refresh();

    pads.setSource (tr ? proc.currentTrack.load() : SliceLabProcessor::kEditorSource);
    resized();
    refreshAll();
    repaint();
}

void SliceLabEditor::gotoTrack (int index)
{
    if (proc.getNumTracks() == 0) return;
    stopPlayButton();
    proc.currentTrack = juce::jlimit (0, proc.getNumTracks() - 1, index);
    proc.selectedTrackPad = 0;   // each track starts on its first pad (chop 1)
    pads.setSource (proc.currentTrack);
    refreshAll();
}

void SliceLabEditor::gotoProgram (int index)
{
    const int n = proc.getNumLibraryPrograms();
    if (n == 0) return;
    proc.selectProgram (juce::jlimit (0, n - 1, index));
    if (proc.getProgramSwitchCount() != lastProgramSwitch) programChanged();
}

void SliceLabEditor::programChanged()
{
    // another program is on screen (from here, the library, MIDI program change or a deletion)
    lastProgramSwitch = proc.getProgramSwitchCount();
    statusTicks = 0;   // the last message was about the other program
    if (playingSource == SliceLabProcessor::kEditorSource) stopPlayButton();
    wave.clearRange();
    wave.setCue (0);
    wave.audioChanged();
    wave.zoomToFit();
    lastAudioRevision = proc.getAudioRevision();
    chopPanel.loadSettings();
    refreshAll();
}

void SliceLabEditor::showLibrary (bool show)
{
    libraryButton.setToggleState (show, juce::dontSendNotification);
    library.setVisible (show && editMode());
    if (library.isVisible())
    {
        library.toFront (false);
        library.refresh();
    }
    repaint();
}

void SliceLabEditor::showTrackMenu()
{
    juce::PopupMenu m;
    for (int i = 0; i < proc.getNumTracks(); ++i)
    {
        const auto& t = proc.getTrack (i);
        m.addItem (i + 1, "Track " + juce::String (i + 1) + "  -  " + t.name + "  (MIDI ch " + juce::String (t.midiChannel) + ")",
                   true, i == proc.currentTrack);
    }
    if (proc.getNumTracks() > 0) m.addSeparator();
    m.addItem (1000, "Rename track...", proc.getNumTracks() > 0);
    m.addItem (1001, "Load track file...", proc.getNumTracks() < SliceLabProcessor::kMaxTracks);

    juce::Component::SafePointer<SliceLabEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&sampleBox), [safe] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        if (r == 1000) safe->trackPanel.renameCurrent();
        else if (r == 1001) safe->trackPanel.loadTrack();
        else safe->gotoTrack (r - 1);
    });
}

void SliceLabEditor::doSliceToNewTrack()
{
    juce::String error;
    const int idx = proc.sliceToNewTrack (error);
    if (idx < 0) { setStatus (error, true); return; }
    const auto& t = proc.getTrack (idx);
    setViewMode (1);
    pads.setSource (idx);
    setStatus ("Track " + juce::String (idx + 1) + ": " + juce::String (t.sample.slices.size())
               + " chops on pads, MIDI channel " + juce::String (t.midiChannel));
}

void SliceLabEditor::stopPlayButton()
{
    if (playingIndex >= 0) proc.uiNoteOff (playingSource, playingIndex);
    playingIndex = -1;
}

void SliceLabEditor::showTab (Tab t)
{
    const bool wasTrim = currentTab == Tab::trim;
    currentTab = t;
    chopTab.setToggleState (t == Tab::chop, juce::dontSendNotification);
    trimTab.setToggleState (t == Tab::trim, juce::dontSendNotification);
    padTab.setToggleState (t == Tab::pad, juce::dontSendNotification);
    processTab.setToggleState (t == Tab::process, juce::dontSendNotification);
    chopPanel.setVisible (t == Tab::chop);
    trimPanel.setVisible (t == Tab::trim);
    slicePanel.setVisible (t == Tab::pad);
    processPanel.setVisible (t == Tab::process);

    // Trim works on one slice: zoom to it (and back out when leaving)
    wave.setTrimMode (t == Tab::trim);
    if (t == Tab::trim && ! wasTrim)
    {
        lastTrimSlice = proc.getSelectedSlice();
        wave.zoomToSlice (lastTrimSlice);
        trimPanel.refresh();
    }
    else if (t != Tab::trim && wasTrim)
    {
        wave.zoomToFit();
    }
}

//==============================================================================
void SliceLabEditor::setStatus (const juce::String& text, bool isError)
{
    statusLabel.setColour (juce::Label::textColourId, isError ? theme::orange : theme::text);
    statusLabel.setText (text, juce::dontSendNotification);
    statusTicks = 30 * 4;
}

void SliceLabEditor::refreshAll()
{
    const auto& d = proc.getData();
    const int numTracks = proc.getNumTracks();

    if (tracksMode())
    {
        if (proc.currentTrack >= numTracks) proc.currentTrack = juce::jmax (0, numTracks - 1);
        if (pads.getSource() != proc.currentTrack) pads.setSource (proc.currentTrack);

        if (numTracks > 0)
        {
            const auto& t = proc.getTrack (proc.currentTrack);
            sampleBox.setCaption ("Track " + juce::String (proc.currentTrack + 1) + " of " + juce::String (numTracks)
                                  + "  -  MIDI ch " + juce::String (t.midiChannel));
            sampleBox.setSampleName (t.name);
        }
        else
        {
            sampleBox.setCaption ("Track");
            sampleBox.setSampleName ({});
        }
        sampleBox.setPlaceholder ("No tracks yet");
        sampleBox.setTooltip ("Click to pick a track");
        prevArrow.setTooltip ("Previous track (Left arrow key)");
        nextArrow.setTooltip ("Next track (Right arrow key)");
        prevArrow.setEnabled (proc.currentTrack > 0);
        nextArrow.setEnabled (proc.currentTrack < numTracks - 1);
        prevTrack.setEnabled (proc.currentTrack > 0);
        nextTrack.setEnabled (proc.currentTrack < numTracks - 1);
        resetPads.setEnabled (numTracks > 0);

        if (statusTicks == 0)
        {
            statusLabel.setColour (juce::Label::textColourId, theme::textDim);
            statusLabel.setText (numTracks > 0 ? juce::String (numTracks) + (numTracks == 1 ? " track" : " tracks")
                                               : juce::String(),
                                 juce::dontSendNotification);
        }
        trackPanel.refresh();
        trackWave.repaint();
    }
    else if (drumMode() || seqMode())
    {
        if (statusTicks == 0)
        {
            statusLabel.setColour (juce::Label::textColourId, theme::textDim);
            statusLabel.setText (seqMode() ? "Lanes play drums, chops and track pads" : juce::String(), juce::dontSendNotification);
        }
        transport.refresh();
    }
    else if (bassMode())
    {
        if (statusTicks == 0)
        {
            statusLabel.setColour (juce::Label::textColourId, theme::textDim);
            const int ch = proc.bassChannel.load();
            statusLabel.setText (ch > 0 ? "Also on MIDI ch " + juce::String (ch) : juce::String(), juce::dontSendNotification);
        }
        bassView.refresh();
    }
    else if (samplerMode())
    {
        if (statusTicks == 0)
        {
            statusLabel.setColour (juce::Label::textColourId, theme::textDim);
            const int np = proc.getNumLibraryPrograms();
            statusLabel.setText (juce::String (np) + (np == 1 ? " program" : " programs") + " in the library", juce::dontSendNotification);
        }
        samplerPanel.refresh();
    }
    else
    {
        const int prog = proc.getCurrentProgramIndex(), numProgs = proc.getNumLibraryPrograms();
        const auto info = proc.getProgramInfo (prog);
        sampleBox.setCaption ("Program " + juce::String (prog + 1) + " of " + juce::String (numProgs));
        sampleBox.setPlaceholder ("Click to load, or drag a sample here");
        sampleBox.setTooltip ("Click to load a sample into this program, or drag one onto the plugin.\n"
                              "Drag several at once to add them all to the library.");
        sampleBox.setSampleName (d.hasAudio() ? info.name : juce::String());
        prevArrow.setTooltip ("Previous program (Left arrow key)");
        nextArrow.setTooltip ("Next program (Right arrow key)");
        prevArrow.setEnabled (prog > 0);
        nextArrow.setEnabled (prog < numProgs - 1);
        if (library.isVisible()) library.refresh();

        if (statusTicks == 0)
        {
            statusLabel.setColour (juce::Label::textColourId, theme::textDim);
            statusLabel.setText (d.hasAudio() ? juce::String (d.numSamples() / d.sampleRate, 2) + " s  -  "
                                                    + juce::String (d.slices.size()) + " slices"
                                              : juce::String(),
                                 juce::dontSendNotification);
        }
        sliceToTrack.setEnabled (d.hasAudio() && ! d.slices.empty() && numTracks < SliceLabProcessor::kMaxTracks);
    }

    undoButton.setEnabled (proc.canUndo());
    redoButton.setEnabled (proc.canRedo());
    chopPanel.refresh();
    trimPanel.refresh();
    slicePanel.refresh();
    if (currentTab == Tab::trim && editMode() && proc.getSelectedSlice() != lastTrimSlice)
    {
        lastTrimSlice = proc.getSelectedSlice();
        wave.zoomToSlice (lastTrimSlice);
    }
    tuneStrip.refresh();
    pads.refresh();
    pads.repaint();
    wave.repaint();
}

void SliceLabEditor::timerCallback()
{
    if (proc.isStandaloneApp() && ! tempo.isDragging() && std::abs (tempo.getValue() - proc.getOwnTempo()) > 1e-6)
        tempo.setValue (proc.getOwnTempo());   // a loaded set's tempo
    {
        // the Export button turns red while stems are being recorded from Live
        const bool rec = proc.stemRecording != nullptr;
        if (exportButton.getToggleState() != rec)
        {
            exportButton.setToggleState (rec, juce::dontSendNotification);
            exportButton.setButtonText (rec ? "Rec..." : "Export");
        }
    }
    if (proc.getProgramSwitchCount() != lastProgramSwitch)
        programChanged();

    if (const int rev = proc.getAudioRevision(); rev != lastAudioRevision)
    {
        lastAudioRevision = rev;
        wave.audioChanged();
    }

    if (const int v = proc.getDataVersion(); v != lastVersion)
    {
        lastVersion = v;
        refreshAll();
    }

    pads.tick();
    if (bassMode()) bassView.tick();
    else if (drumMode()) { drumView.tick(); transport.tick(); }
    else if (seqMode()) { seqView.tick(); transport.tick(); }
    else if (gridMode()) gridView.tick();
    else if (patternsMode()) patternsView.tick();
    else if (tracksMode())
    {
        trackWave.repaint();
        transport.tick();
        // Delete take: only once there's a take, and while there's something to delete
        const auto& s = proc.getSequencer();
        const int lt = s.lastTake.load();
        deleteTake.setEnabled (lt >= 0 && (s.getTakeState() != seq::TakeState::idle || ! seq::partsOf (s.patterns[(size_t) lt]).empty()));
    }
    else if (samplerMode())
    {
        samplerScreen.tick();
        samplerPanel.tick();
        if (const int st = (int) proc.getRecState(); st != lastRecState) { lastRecState = st; samplerPanel.refresh(); }
    }
    else wave.repaint();

    if (statusTicks > 0 && --statusTicks == 0)
        refreshAll();
}

bool SliceLabEditor::keyPressed (const juce::KeyPress& key)
{
    if (exportPanel.isVisible())
    {
        if (key == juce::KeyPress::escapeKey) { exportPanel.setVisible (false); return true; }
        return false;
    }
    if (tracksMode())
    {
        if (key == juce::KeyPress::leftKey)  { gotoTrack (proc.currentTrack - 1); return true; }
        if (key == juce::KeyPress::rightKey) { gotoTrack (proc.currentTrack + 1); return true; }
        return false;
    }
    if (samplerMode()) return false;
    if (drumMode() || seqMode())
    {
        if (key == juce::KeyPress::leftKey)  { transport.stepPattern (-1); return true; }
        if (key == juce::KeyPress::rightKey) { transport.stepPattern (1); return true; }
        return false;
    }
    if (bassMode())
    {
        if (key == juce::KeyPress::leftKey)  { bassView.presetBar.step (-1); return true; }
        if (key == juce::KeyPress::rightKey) { bassView.presetBar.step (1); return true; }
        return false;
    }
    if (key == juce::KeyPress::leftKey)  { gotoProgram (proc.getCurrentProgramIndex() - 1); return true; }
    if (key == juce::KeyPress::rightKey) { gotoProgram (proc.getCurrentProgramIndex() + 1); return true; }
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { proc.undo(); return true; }
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0))
    { proc.redo(); return true; }
    return false;
}

//==============================================================================
void SliceLabEditor::openFileChooser()
{
    auto start = lastFolder.isDirectory() ? lastFolder
                                          : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Load a sample", start, proc.getAudioWildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto f = fc.getResult();
                              if (f.existsAsFile()) loadFile (f);
                          });
}

void SliceLabEditor::loadFile (const juce::File& f, int attempt)
{
    juce::String error;
    if (f.hasFileExtension (SliceLabProcessor::kTrackFileExtension))
    {
        const int idx = proc.loadTrackFromFile (f, error);
        if (idx < 0) { setStatus (error, true); return; }
        setViewMode (1);
        setStatus ("Loaded " + f.getFileName() + " as track " + juce::String (idx + 1) + " on MIDI channel "
                   + juce::String (proc.getTrack (idx).midiChannel));
        return;
    }

    juce::MouseCursor::showWaitCursor();
    const bool ok = f.existsAsFile() && proc.loadFile (f, error);
    juce::MouseCursor::hideWaitCursor();

    if (! ok)
    {
        // Sample browsers like Splice may still be finishing the download when the drop lands:
        // if the file is brand new (or not there yet), give it a few more tries.
        const bool fresh = ! f.existsAsFile()
                           || f.getLastModificationTime() > juce::Time::getCurrentTime() - juce::RelativeTime::seconds (10);
        if (fresh && attempt < 12)
        {
            setStatus ("Waiting for " + f.getFileName() + "...");
            juce::Component::SafePointer<SliceLabEditor> safe (this);
            juce::Timer::callAfterDelay (400, [safe, f, attempt]
            {
                if (safe != nullptr) safe->loadFile (f, attempt + 1);
            });
            return;
        }
        setStatus (error.isNotEmpty() ? error : "Couldn't load " + f.getFileName(), true);
        return;
    }

    lastFolder = f.getParentDirectory();
    if (! editMode()) setViewMode (0);
    wave.clearRange();
    wave.setCue (0);
    wave.audioChanged();
    wave.zoomToFit();
    lastAudioRevision = proc.getAudioRevision();
    setStatus ("Loaded " + f.getFileName());
    refreshAll();
}

void SliceLabEditor::loadFirstAudioFile (const juce::StringArray& paths)
{
    // Prefer files with a known audio extension, otherwise try whatever was dropped.
    for (const auto& p : paths)
        if (proc.isAudioFileExtension (juce::File (p))
            || juce::File (p).hasFileExtension (SliceLabProcessor::kTrackFileExtension)) { loadFile (juce::File (p)); return; }
    for (const auto& p : paths)
        if (! juce::File (p).isDirectory()) { loadFile (juce::File (p)); return; }
    setStatus ("That isn't an audio file", true);
}

juce::StringArray SliceLabEditor::pathsFromText (const juce::String& text)
{
    juce::StringArray result;
    for (auto line : juce::StringArray::fromLines (text))
    {
        line = line.trim().unquoted();
        if (line.startsWithIgnoreCase ("file://"))
            result.add (juce::URL (line).getLocalFile().getFullPathName());
        else if (juce::File::isAbsolutePath (line))
            result.add (line);
    }
    return result;
}

void SliceLabEditor::setDragHover (bool h)
{
    if (dragHover != h) { dragHover = h; repaint(); }
}

void SliceLabEditor::paintOverChildren (juce::Graphics& g)
{
    if (! dragHover) return;
    const bool toLibrary = library.isVisible();
    const auto area = (tracksMode() ? trackWave.getBounds() : samplerMode() ? samplerScreen.getBounds()
                       : toLibrary ? library.getBounds() : wave.getBounds()).toFloat();
    g.setColour (theme::red.withAlpha (0.18f));
    g.fillRect (area);
    g.setColour (theme::red);
    g.drawRect (area, 3.0f);
    g.setFont (theme::font (26.0f, true));
    g.setColour (juce::Colours::white);
    g.drawText (toLibrary ? "DROP TO ADD TO THE LIBRARY" : "DROP TO LOAD", area, juce::Justification::centred);
}

bool SliceLabEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (! juce::File (f).isDirectory()) return true;
    return false;
}

void SliceLabEditor::filesDropped (const juce::StringArray& files, int, int)
{
    setDragHover (false);
    handleDroppedPaths (files);
}

bool SliceLabEditor::isInterestedInTextDrag (const juce::String& text)
{
    return ! pathsFromText (text).isEmpty();
}

void SliceLabEditor::textDropped (const juce::String& text, int, int)
{
    setDragHover (false);
    handleDroppedPaths (pathsFromText (text));
}

void SliceLabEditor::handleDroppedPaths (const juce::StringArray& paths)
{
    juce::Array<juce::File> audio;
    for (const auto& p : paths)
    {
        const juce::File f (p);
        if (f.hasFileExtension (SliceLabProcessor::kLibraryFileExtension))
        {
            juce::String error;
            const int n = proc.loadLibraryFromFile (f, error);
            if (n > 0) setStatus ("Added " + juce::String (n) + (n == 1 ? " program" : " programs") + " from " + f.getFileName());
            else setStatus (error, true);
            return;
        }
        if (proc.isAudioFileExtension (f)) audio.add (f);
    }

    // several samples, or any dropped on the open library: each becomes a program
    if (editMode() && (audio.size() > 1 || (library.isVisible() && ! audio.isEmpty())))
    {
        library.addFiles (audio);
        return;
    }
    loadFirstAudioFile (paths);
}
