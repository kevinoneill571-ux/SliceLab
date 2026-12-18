#include "PluginEditor.h"
#include "BuildInfo.h"

using namespace slicelab;

SliceLabEditor::SliceLabEditor (SliceLabProcessor& p, SliceLabHostOptions hostOptions)
    : AudioProcessorEditor (p), proc (p), host (std::move (hostOptions)),
      wave (p), tuneStrip (p), chopPanel (p, wave), trimPanel (p, wave), slicePanel (p), processPanel (p, wave), trackWave (p), trackPanel (p),
      library (p), samplerScreen (p), samplerPanel (p), bassView (p), drumView (p), seqView (p), gridView (p),
      transport (p), pads (p)
{
    lnf.minimumMenuItemHeight = host.minimumMenuItemHeight;
    setLookAndFeel (&lnf);

    // ---- header
    viewSwitch.onChange = [this] (int b) { setViewMode (pageOfButton[(size_t) juce::jlimit (0, numPageButtons() - 1, b)]); };
    if (host.seqPageWithPatterns)
    {
        // the Seq page, named short, with the pattern slots
        juce::StringArray names;
        for (int page : pageOfButton)
            names.add (page == SliceLabProcessor::kSeqPage ? "Seq" : page == 0 ? "Edit" : page == 1 ? "Tracks" : page == 3 ? "Bass"
                       : page == 4 ? "Drums" : page == 6 ? "Grid" : "Dig");
        viewSwitch.setItems (names);
        seqView.showPatternSlots (true);
    }
    addAndMakeVisible (viewSwitch);
   #if SLICELAB_WITH_DIG
    addChildComponent (digPage);
    digPage.onSample = [this] (const juce::File& folder) { return loadDigSample (folder); };
   #endif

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
    crateDigger.setTooltip ("Receive a Crate-Digger sample and choose how to audition or chop it.");
    crateDigger.onClick = [this] { showCrateDiggerMenu(); };
    addAndMakeVisible (crateDigger);

    statusLabel.setFont (theme::font (14.0f));
    statusLabel.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (statusLabel);

    undoButton.setTooltip ("Undo the last edit (Cmd+Z)");
    redoButton.setTooltip ("Redo the last edit (Cmd+Shift+Z)");
    undoButton.onClick = [this] { applyHistoryEdit (false); };
    redoButton.onClick = [this] { applyHistoryEdit (true); };
    addAndMakeVisible (undoButton);
    addAndMakeVisible (redoButton);
    addChildComponent (skinPicker);
    skinPicker.setVisible (host.showSkinPicker);

    toolbarPlay.onClick = [this] { toolbarPlayback (true); };
    toolbarStop.onClick = [this] { toolbarPlayback (false); };
    toolbarRecord.onClick = [this] { toggleToolbarRecord(); };
    transport.onOverdub = [this] { recordPagePattern (true); };
    transport.onSaveWork = [this] { if (tracksMode()) saveTrackPattern(); else if (bassMode()) saveBassPattern(); else saveDrumPattern(); };
    toolbarRecord.getProperties().set ("masterRed", true);
    toolbarPlay.getProperties().set ("masterGreen", true);
    toolbarRecord.setTitle ("Record pattern");
    toolbarRecordSetup.onClick = [this] { showToolbarRecordSetup(); };
    toolbarRecordSetup.setTitle ("Recording setup");
    toolbarRecordSetup.setTooltip ("Set the count-in, take length, recording click and click level");
    toolbarQuantize.onClick = [this] { showQuantizeMenu(); };
    toolbarQuantize.setTitle ("Quantize grid");
    toolbarQuantize.setTooltip ("The note value Quantize snaps to: Quantize in the pattern bar's menu, and recorded hits "
                                "while Quantize is on (Drums and Sequencer pages).");
    addAndMakeVisible (toolbarQuantize);
    toolbarTarget.setFont (theme::font (13.0f));
    toolbarTarget.setColour (juce::Label::textColourId, theme::textDim);
    toolbarTarget.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (toolbarTarget);
    addAndMakeVisible (toolbarPlay);
    addAndMakeVisible (toolbarStop);
    addAndMakeVisible (toolbarRecord);
    addAndMakeVisible (toolbarRecordSetup);

    master.knob.setTooltip ("Master: the output level, from Off to 0 dB. Double-click for -12 dB.");
    masterAttachment = std::make_unique<juce::ParameterAttachment> (*proc.apvts.getParameter ("master"),
                                                                    [this] (float v) { master.knob.setValue (v); master.repaint(); });
    master.knob.onGestureStart = [this] { proc.beginHistoryEdit ("master"); masterAttachment->beginGesture(); };
    master.knob.onGestureEnd   = [this] { masterAttachment->endGesture(); proc.endHistoryEdit(); };
    master.knob.onChange = [this]
    {
        master.repaint();
        if (master.knob.isDragging()) masterAttachment->setValueAsPartOfGesture ((float) master.knob.getValue());
        else
        {
            const SliceLabProcessor::HistoryEdit history (proc);
            masterAttachment->setValueAsCompleteGesture ((float) master.knob.getValue());
        }
    };
    masterAttachment->sendInitialUpdate();
    limitAttachment = std::make_unique<juce::ParameterAttachment> (*proc.apvts.getParameter ("master_limit"),
                                                                   [this] (float v) { master.setLimiter (v >= 0.5f, master.limiting); });
    master.onLimitClick = [this]
    {
        const SliceLabProcessor::HistoryEdit history (proc);
        limitAttachment->setValueAsCompleteGesture (master.limiterOn ? 0.0f : 1.0f);
    };
    master.setTooltip ("LIMIT: the output's safety limiter (keeps a loud mix under -1 dB). Click to switch it off "
                       "and compare; it lights while it's limiting. Stems, exports and resampling are never limited.");
    limitAttachment->sendInitialUpdate();
    addAndMakeVisible (master);

    tempo.setRange (20.0, 300.0, 1.0);
    tempo.setDragScale (0.25);
    tempo.setWheelStep (1.0);
    tempo.textFromValue = [] (double v) { return juce::String (juce::roundToInt (v)); };
    tempo.setValue (proc.getOwnTempo());
    tempo.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.chooseOwnTempo (tempo.getValue()); };
    tempo.onGestureStart = [this] { proc.beginHistoryEdit(); };
    tempo.onGestureEnd = [this] { proc.endHistoryEdit(); };
    addAndMakeVisible (tempo);
    exportButton.setTooltip ("Export stems: every sound as its own WAV file, for audio tracks in Live");
    exportButton.onClick = [this] { exportPanel.open(); };
    exportButton.getProperties().set ("redToggle", true);   // red while recording stems
    addChildComponent (exportButton);
    exportButton.setVisible (host.showExport);
    importButton.setTooltip ("Add samples from an SD card or USB drive: each becomes a program");
    importButton.onClick = [this] { importSamples(); };
    addChildComponent (importButton);
    importButton.setVisible (host.importSamples != nullptr);
    projectButton.setTooltip ("New, open or save a project");
    projectButton.onClick = [this] { if (host.projectMenu) host.projectMenu (projectButton); };
    addChildComponent (projectButton);
    projectButton.setVisible (host.projectMenu != nullptr);
    effectsButton.setTooltip ("Effects on each instrument's sound");
    effectsButton.onClick = [this] { if (host.showEffects) host.showEffects(); };
    addChildComponent (effectsButton);
    effectsButton.setVisible (host.showEffects != nullptr);

    // ---- screen
    addAndMakeVisible (wave);
    addAndMakeVisible (tuneStrip);
    wave.onCueChanged = [this] { chopPanel.refresh(); };
    for (juce::Component* c : { (juce::Component*) &chopPanel, (juce::Component*) &trimPanel, (juce::Component*) &slicePanel,
                                (juce::Component*) &processPanel })
        addChildComponent (c);
    chopPanel.onStatus = trimPanel.onStatus = processPanel.onStatus = [this] (const juce::String& text, bool isError)
    {
        setStatus (text, isError);
        refreshHistoryButtons();
    };

    addChildComponent (samplerScreen);
    addChildComponent (samplerPanel);
    samplerPanel.setAudioSettingsName (host.audioSettingsName);
    samplerScreen.audioSettingsName = host.audioSettingsName;
    samplerScreen.onThresholdChanged = [this] { samplerPanel.refresh(); };
    samplerPanel.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    samplerPanel.onImport = [this] { importSamples(); };
    samplerPanel.onLibrary = [this]
    {
        // the library lies over the waveform, on the Chop tab
        openTab (Tab::chop);
        showLibrary (true);
    };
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
    drumView.onStatus = seqView.onStatus = [this] (const juce::String& message, bool error) { setStatus (message, error); };
    addChildComponent (gridView);
    gridView.onOpenPattern = [this] (int pattern) { openPatternPage (pattern); };
    addChildComponent (transport);
    transport.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    bassView.onStatus = [this] (const juce::String& s, bool err)
    {
        setStatus (s, err);
        if (err && statusLabel.getWidth() < 120)   // no room for the status line next to the preset bar
            juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                                              .withTitle ("Bass").withMessage (s).withButton ("OK")
                                              .withAssociatedComponent (this), nullptr);
    };
    addChildComponent (trackWave);
    addChildComponent (trackPanel);
    trackWave.onStatus = trackPanel.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    library.onStatus = [this] (const juce::String& s, bool err) { setStatus (s, err); };
    library.onClose = [this] { showLibrary (false); };
    addChildComponent (library);

    // ---- bottom bar
    sampleTab.onClick  = [this] { openSampleTab(); };
    chopTab.onClick    = [this] { openTab (Tab::chop); };
    trimTab.onClick    = [this] { openTab (Tab::trim); };
    padTab.onClick     = [this] { openTab (Tab::pad); };
    processTab.onClick = [this] { openTab (Tab::process); };
    sampleTab.setTooltip ("Get a sample in: Import, the Library, or record one");
    for (auto* t : { &sampleTab, &trimTab, &processTab, &chopTab, &padTab }) addAndMakeVisible (t);

    zoomOut.onClick = [this] { wave.zoomBy (2.0); };
    zoomIn.onClick  = [this] { wave.zoomBy (0.5); };
    zoomOut.setTooltip ("Zoom out (or use the scroll wheel over the waveform)");
    zoomIn.setTooltip ("Zoom in");

    playButton.setButtonText ("Play slice");
    playButton.setTooltip ("Hold to audition the selected slice on the Edit page");
    playButton.onStateChange = [this]
    {
        if (playButton.isDown() && playingIndex < 0 && proc.getData().hasAudio())
        {
            playingSource = SliceLabProcessor::kEditorSource;
            playingIndex = proc.getSelectedSlice();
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

    // Trim tab only: cut the sample down to the selected slice's Start and End markers
    trimSample.setTooltip ("Cut the sample down to this slice's Start and End markers.\n"
                           "The trimmed sample replaces the untrimmed one (Undo brings it back).");
    trimSample.onClick = [this] { doTrimSample(); };
    addChildComponent (trimSample);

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
    // wide enough for the sample screen (as before) with the pads at its right
    setResizeLimits (1340, 800, 2400, 1500);
    setSize (1440, 880);
    setWantsKeyboardFocus (true);

    lastAudioRevision = proc.getAudioRevision();
    lastProgramSwitch = proc.getProgramSwitchCount();
    wave.audioChanged();
    wave.zoomToFit();
    setViewMode (proc.viewMode);
    refreshAll();
    // Which build is running, so a test after an install can be checked against the commit
    const juce::String build = juce::String ("SliceLab " SLICELAB_VERSION ", build ") + slicelab::buildStamp;
    setStatus (build);
    statusTicks = 30 * 10;   // ten seconds, longer than other messages; hover the status line any time to see it
    statusLabel.setTooltip (build);
    startTimerHz (30);
}

SliceLabEditor::~SliceLabEditor()
{
    stopTimer();
    releaseTypingPads (true);
    proc.finishHistoryEdit();
    stopPlayButton();
    setLookAndFeel (nullptr);
}

//==============================================================================
SliceLabEditor::MasterKnob::MasterKnob()
{
    knob.setName ("Master");   // the panel's knob 7 (field:Master) finds it by name
    knob.setTitle ("Master");
    knob.setSweepFromMinimum (true);
    knob.setRange (SliceLabProcessor::kMasterMinDb, SliceLabProcessor::kMasterDefaultDb, 0.0, 0.5);
    knob.setValue (SliceLabProcessor::kMasterDefaultDb);
    addAndMakeVisible (knob);
}

juce::String SliceLabEditor::MasterKnob::text (double db)
{
    return db <= SliceLabProcessor::kMasterMinDb ? juce::String ("Off") : juce::String (db, 1) + " dB";
}

void SliceLabEditor::MasterKnob::setLimiter (bool on, bool active)
{
    active = on && active;
    if (on == limiterOn && active == limiting) return;
    limiterOn = on;
    limiting = active;
    repaint (limitArea);
}

void SliceLabEditor::MasterKnob::mouseUp (const juce::MouseEvent& e)
{
    if (limitArea.contains (e.getPosition()) && onLimitClick) onLimitClick();
}

void SliceLabEditor::MasterKnob::resized()
{
    auto r = getLocalBounds();
    const int size = juce::jmin (r.getHeight(), 50);
    knob.setBounds (r.removeFromRight (size).withSizeKeepingCentre (size, size));
    // the readout: MASTER, the level, then the LIMIT switch
    r.removeFromRight (4);
    r = r.withSizeKeepingCentre (r.getWidth(), juce::jmin (r.getHeight(), 48));
    limitArea = r.removeFromBottom (15).withTrimmedLeft (juce::jmax (0, r.getWidth() - 48));
}

void SliceLabEditor::MasterKnob::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().withTrimmedRight (knob.getWidth() + 4).toFloat();
    r = r.withSizeKeepingCentre (r.getWidth(), juce::jmin (r.getHeight(), 48.0f));
    r.removeFromBottom (17.0f);   // the LIMIT switch and a gap
    g.setFont (theme::font (12.0f));
    g.setColour (theme::textDim);
    g.drawText ("MASTER", r.removeFromTop (13.0f), juce::Justification::centredRight, false);
    g.setFont (theme::font (16.0f));
    g.setColour (theme::bright);
    g.drawFittedText (text (knob.getValue()), r.toNearestInt(), juce::Justification::centredRight, 1, 0.7f);

    // LIMIT: filled while limiting, outlined when on, dim when off
    const auto pill = limitArea.toFloat().reduced (0.5f);
    const auto accent = theme::orange;
    if (limiting)
    {
        g.setColour (accent);
        g.fillRoundedRectangle (pill, theme::corner (3.0f));
    }
    g.setColour (limiterOn ? accent : theme::outline);
    g.drawRoundedRectangle (pill, theme::corner (3.0f), 1.0f);
    g.setFont (theme::font (10.5f));
    g.setColour (limiting ? theme::chassis : limiterOn ? accent : theme::textDim);
    g.drawText ("LIMIT", limitArea, juce::Justification::centred, false);
}

void SliceLabEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::chassis);

    g.setColour (theme::screen);
    g.fillRoundedRectangle (screenArea.toFloat(), theme::corner (6.0f));

    g.saveState();
    g.reduceClipRegion (screenArea);
    g.setColour (theme::header);
    g.fillRect (headerArea);
    g.setColour (theme::bar);
    g.fillRect (historyArea);
    if (! fullPage()) g.fillRect (barArea);
    g.restoreState();

    if (fullPage()) return;

    g.setColour (theme::divider);
    g.drawHorizontalLine (panelArea.getY(), (float) panelArea.getX() + 10, (float) panelArea.getRight() - 10);

    // ZOOM - + group
    if (editMode())
    {
    g.setColour (theme::control);
    g.fillRoundedRectangle (zoomArea.toFloat(), theme::corner (3.0f));
    g.setColour (theme::outline);
    g.drawRoundedRectangle (zoomArea.toFloat().reduced (0.5f), theme::corner (3.0f), 1.0f);
    g.setColour (theme::text);
    g.setFont (theme::font (13.0f, true));
    g.drawText ("ZOOM", zoomArea, juce::Justification::centred);
    }

    g.setColour (theme::padPanel);
    g.fillRoundedRectangle (padArea.toFloat(), theme::corner (6.0f));
}

void SliceLabEditor::setTouchLayout (bool on)
{
    if (std::exchange (touchLayout, on) == on) return;
    pads.setBankBar (on ? &bankBar : nullptr);
    // one bar of big steps for fingers, picked the same way on the Drums and Bass pages
    drumView.setBarsPerView (on ? 1 : 8);
    bassView.setOneBarSteps (on);
    transport.moveOverdubTo (on ? this : nullptr);   // Overdub joins Rec, Stop and Play in the toolbar
    // larger text too, so it reads on the small screen
    theme::largeText = on;
    theme::refreshLabelFonts (*this);
    resized();
    sendLookAndFeelChange();    // repaints everything, menus and lists included
}

void SliceLabEditor::resized()
{
    auto r = getLocalBounds().reduced (10);
    screenArea = r;

    // Row heights. The touch layout takes about 150 units from the sample display (it keeps about
    // 40% of the height on the Pi's screen) and gives them to the rows you press.
    const int headerH  = touchLayout ? 76 : 58;
    const int historyH = touchLayout ? 58 : 46;
    const int barH     = touchLayout ? 78 : 46;
    const int panelH   = touchLayout ? 208 : 132;
    const int tuneH    = touchLayout ? 100 : 76;

    auto s = screenArea;
    headerArea = s.removeFromTop (headerH);
    historyArea = s.removeFromTop (historyH);
    auto historyControls = historyArea.reduced (10, 6);
    // the touch layout's buttons are wider (and taller, with the row)
    const auto tw = [this] (int desktop, int touch) { return touchLayout ? touch : desktop; };
    redoButton.setBounds (historyControls.removeFromRight (tw (57, 74)));
    historyControls.removeFromRight (6);
    undoButton.setBounds (historyControls.removeFromRight (tw (57, 74)));
    historyControls.removeFromRight (14);
    toolbarRecordSetup.setBounds (historyControls.removeFromRight (tw (28, 36)));
    historyControls.removeFromRight (3);
    toolbarRecord.setBounds (historyControls.removeFromRight (tw (58, 78)));
    historyControls.removeFromRight (8);
    toolbarStop.setBounds (historyControls.removeFromRight (tw (62, 78)));
    historyControls.removeFromRight (6);
    toolbarPlay.setBounds (historyControls.removeFromRight (tw (62, 78)));
    historyControls.removeFromRight (touchLayout ? 6 : 14);
    if (touchLayout)
    {
        // the touch layout: Overdub beside Play (on the Drums, Bass and Tracks pages)
        auto& overdub = transport.overdubButton();
        if (drumMode() || bassMode() || tracksMode())
        {
            overdub.setButtonText ("Overdub");
            overdub.setBounds (historyControls.removeFromRight (96));
            historyControls.removeFromRight (14);
        }
        else overdub.setBounds ({});
    }
    toolbarQuantize.setBounds (historyControls.removeFromRight (tw (124, 140)));
    historyControls.removeFromRight (8);
    // on the Edit page the status gives a little room to Library, which sits here so the header has room for Tempo
    // on the Tracks, Drums, Bass and Seq pages it gives room to the pattern bar, which shares this row
    // (in the touch layout the pad banks sit under the pads, so the row has room there too)
    const bool workStripInRow = tracksMode() || drumMode() || bassMode() || seqMode();
    toolbarTarget.setBounds (historyControls.removeFromRight (editMode() ? tw (260, 170) : workStripInRow ? tw (200, 190) : tw (260, 210)));
    historyControls.removeFromRight (14);
    if (workStripInRow)
    {
        // the pattern bar (the working pattern, or on Seq the pattern arrows) and its Play, left of the status
        transport.setBounds (historyControls.removeFromRight (juce::jmin (historyControls.getWidth(), tw (340, 400)))
                                 .withY (historyArea.getY()).withHeight (historyArea.getHeight()));
        historyControls.removeFromRight (14);
    }
    if (editMode())
    {
        libraryButton.setBounds (historyControls.removeFromRight (90));
        historyControls.removeFromRight (10);
    }
    if (skinPicker.isVisible())
    {
        // where the pattern bar leaves too little room, it steps aside rather than squeeze
        const int skinW = juce::jmin (230, juce::jmax (0, historyControls.getWidth() - 10));
        skinPicker.setBounds (skinW >= 170 ? historyControls.removeFromLeft (skinW) : juce::Rectangle<int>());
        historyControls.removeFromLeft (14);
    }

   #if SLICELAB_WITH_DIG
    digPage.setBounds (s);
   #endif
    bassView.setBounds (s);
    drumView.setBounds (s);
    seqView.setBounds (s);
    gridView.setBounds (s);
    barArea = s.removeFromBottom (barH);
    // the pads in a column at the right (the Bass, Drums, Sequencer ... pages have the whole window)
    if (fullPage()) padArea = {};
    else
    {
        padArea = s.removeFromRight (juce::jlimit (340, 440, (int) (getWidth() * 0.3))).reduced (0, 8).withTrimmedRight (8);
        s.removeFromRight (2);
    }
    panelArea = s.removeFromBottom (panelH);
    trackWave.setBounds (s);
    samplerScreen.setBounds (s);
    library.setBounds (s);
    tuneStrip.setBounds (s.removeFromBottom (tuneH));
    wave.setBounds (s);

    exportPanel.setBounds (getLocalBounds());

    // header
    auto h = headerArea.reduced (10, 7);
    // Master, with the standalone app's Tempo to its left
    auto placeMaster = [&]
    {
        master.setBounds (h.removeFromRight (112));
        h.removeFromRight (10);
        tempo.setBounds (h.removeFromRight (84));
    };
    viewSwitch.setBounds (h.removeFromLeft (tw (500, 600)).reduced (0, 4));
    h.removeFromLeft (10);
    if (showingDig)
    {
        statusLabel.setBounds (h);
        return;
    }
    if (exportButton.isVisible())
    {
        exportButton.setBounds (h.removeFromRight (76).reduced (0, 7));
        h.removeFromRight (10);
    }
    if (importButton.isVisible())
    {
        importButton.setBounds (h.removeFromRight (76).reduced (0, 7));
        h.removeFromRight (10);
    }
    if (projectButton.isVisible())
    {
        projectButton.setBounds (h.removeFromRight (84).reduced (0, 7));
        h.removeFromRight (10);
    }
    if (effectsButton.isVisible())
    {
        effectsButton.setBounds (h.removeFromRight (56).reduced (0, 7));
        h.removeFromRight (10);
    }
    if (gridMode())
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
    // Master first, so a narrow window squeezes the sample box rather than the Master knob
    master.setBounds (h.removeFromRight (112));
    h.removeFromRight (10);
    prevArrow.setBounds (h.removeFromLeft (34).reduced (0, 6));
    h.removeFromLeft (4);
    const int rightSide = 94 + 14 + 160;   // Tempo, then the status
    const int besideBox = 4 + 34;
    sampleBox.setBounds (h.removeFromLeft (juce::jlimit (142, 400, h.getWidth() - rightSide - besideBox)));
    h.removeFromLeft (4);
    nextArrow.setBounds (h.removeFromLeft (34).reduced (0, 6));

    tempo.setBounds (h.removeFromRight (juce::jmin (84, juce::jmax (0, h.getWidth() - 10))));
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
        // the working pattern bar is up in the Play/Stop/Rec row, as on the other pattern pages
        b.removeFromLeft (24);
        deleteTake.setBounds (b.removeFromLeft (juce::jmin (b.getWidth(), 120)));
    }
    else if (editPage())
    {
        for (auto* t : { &sampleTab, &trimTab, &processTab, &chopTab, &padTab })
        {
            t->setBounds (b.removeFromLeft (76).withTrimmedTop (-6));
            b.removeFromLeft (4);
        }
        b.removeFromLeft (8);
    }
    if (editMode())
    {
        if (crateDigger.isVisible())
        {
            crateDigger.setBounds (b.removeFromLeft (98));
            b.removeFromLeft (8);
        }

        sliceToTrack.setBounds (b.removeFromRight (150));
        b.removeFromRight (8);
        if (currentTab == Tab::trim)
        {
            trimSample.setBounds (b.removeFromRight (110));
            b.removeFromRight (8);
        }
        slicePlus.setBounds (b.removeFromRight (70));
        b.removeFromRight (8);
        playButton.setBounds (b.removeFromRight (82));
        b.removeFromRight (8);
        zoomArea = b;
        const int zoomButtonWidth = juce::jlimit (20, 42, (b.getWidth() - 42) / 2);
        zoomOut.setBounds (b.removeFromLeft (zoomButtonWidth).reduced (2, 3));
        zoomIn.setBounds (b.removeFromRight (zoomButtonWidth).reduced (2, 3));
    }

    pads.setBounds (padArea);
}

void SliceLabEditor::doTrimSample()
{
    const auto& d = proc.getData();
    if (! d.hasAudio()) { setStatus ("Load a sample first", true); return; }
    if (! proc.trimToSlice (proc.getSelectedSlice()))
    {
        setStatus ("Move the Start or End marker in first: the slice already covers the whole sample", true);
        return;
    }
    wave.clearRange();
    wave.setCue (0);
    wave.audioChanged();
    lastTrimSlice = proc.getSelectedSlice();
    wave.zoomToSlice (lastTrimSlice);
    trimPanel.refresh();
    const auto& t = proc.getData();
    setStatus ("Trimmed to " + juce::String (t.numSamples() / t.sampleRate, 2) + " s");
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
    if (mode != page()) releaseTypingPads (true);
    stopPlayButton();
    const bool wasGrid = gridMode();
   #if SLICELAB_WITH_DIG
    if (showingDig && mode != kDigPage) digPage.pausePreview();
    showingDig = mode == kDigPage;
   #endif
    if (mode == SliceLabProcessor::kPatternsPage) mode = SliceLabProcessor::kSeqPage;   // there's no Patterns page any more
    if (! showingDig) proc.viewMode = juce::jlimit (0, (int) SliceLabProcessor::kLastPage, mode);
   #if SLICELAB_WITH_DIG
    digPage.setVisible (showingDig);
   #endif
    exportButton.setVisible (host.showExport && ! showingDig);
    importButton.setVisible (host.importSamples != nullptr && ! showingDig);
    projectButton.setVisible (host.projectMenu != nullptr && ! showingDig);
    effectsButton.setVisible (host.showEffects != nullptr && ! showingDig);
    master.setVisible (! showingDig);
    tempo.setVisible (! showingDig);
   #if SLICELAB_WITH_DIG
    if (showingDig) digPage.open();
   #endif
    const bool ed = editMode(), tr = tracksMode(), sm = samplerMode(), bm = bassMode(), dm = drumMode(), qm = seqMode(), gm = gridMode();
    // the Grid page plays the song; the Drums and Sequencer pages play the pattern you're editing
    if (wasGrid != gm) proc.getSequencerUnlocked().clearToolbarStop();
    {
        // once the Grid plays it keeps playing on every page, until playback stops
        auto& sq = proc.getSequencerUnlocked();
        sq.songMode = gm || (sq.songMode.load() && sq.isRunning() && sq.playsSong());
    }
    proc.setDrumWorkMode (dm);   // the Drums page edits and plays its working pattern
    proc.setBassWorkMode (bm);   // and the Bass page its own
    proc.setTrackWorkMode (tr);  // and the Tracks page one for each track
    const bool full = fullPage();
    for (int b = 0; b < numPageButtons(); ++b)
        if (pageOfButton[(size_t) b] == (sm ? 0 : page())) viewSwitch.setSelected (b);   // the Sample tab is on Edit

    for (juce::Component* c : { (juce::Component*) &sampleTab, (juce::Component*) &chopTab, (juce::Component*) &trimTab,
                                (juce::Component*) &padTab, (juce::Component*) &processTab })
        c->setVisible (ed || sm);
    for (juce::Component* c : { (juce::Component*) &wave, (juce::Component*) &tuneStrip,
                                (juce::Component*) &zoomOut, (juce::Component*) &zoomIn,
                                (juce::Component*) &slicePlus, (juce::Component*) &sliceToTrack,
                                (juce::Component*) &libraryButton, (juce::Component*) &crateDigger })
        c->setVisible (ed);
    crateDigger.setVisible (ed && host.showCrateDigger);
    trimSample.setVisible (ed && currentTab == Tab::trim);
    library.setVisible (ed && libraryButton.getToggleState());
    for (juce::Component* c : { (juce::Component*) &trackWave, (juce::Component*) &trackPanel,
                                (juce::Component*) &prevTrack, (juce::Component*) &nextTrack,
                                (juce::Component*) &resetPads })
        c->setVisible (tr);
    deleteTake.setVisible (false);   // the working pattern's menu clears a take instead
    for (juce::Component* c : { (juce::Component*) &samplerScreen, (juce::Component*) &samplerPanel })
        c->setVisible (sm);
    for (juce::Component* c : { (juce::Component*) &sampleBox, (juce::Component*) &prevArrow, (juce::Component*) &nextArrow })
        c->setVisible (! sm && ! full);
    playButton.setVisible (ed);
    bassView.setVisible (bm);
    bassView.presetBar.setVisible (bm);
    drumView.setVisible (dm);
    drumView.channel.setVisible (dm);
    seqView.setVisible (qm);
    gridView.setVisible (gm);
    transport.setShowPatternPlay (dm || qm || bm || tr);
    transport.setVisible (dm || qm || tr || bm);
    pads.setVisible (! full);
    if (bm) bassView.refresh();
    if (dm) drumView.refresh();
    if (qm) seqView.refresh();
    if (gm) { gridView.refresh(); gridView.grabKeyboardFocus(); }
    if (dm || qm || tr || bm) transport.refresh();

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
    refreshTabToggles();

    refreshPadSource();
    resized();
    refreshAll();
    repaint();
}

void SliceLabEditor::gotoTrack (int index)
{
    if (proc.getNumTracks() == 0) return;
    releaseTypingPads (true);
    stopPlayButton();
    proc.currentTrack = juce::jlimit (0, proc.getNumTracks() - 1, index);
    proc.selectedTrackPad = 0;   // each track starts on its first pad (chop 1)
    refreshPadSource();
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
    releaseTypingPads (true);
    processPanel.cancelCrop();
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
        m.addItem (i + 1, "Track " + juce::String (i + 1) + "  -  " + t.name + "  (" + proc.trackChannelText (i) + ")",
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
               + " chops on pads, " + (t.midiChannel > 0 ? proc.trackChannelText (idx)
                                                          : "no MIDI channel left for it (it plays from its pads and patterns)"));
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
    refreshTabToggles();
    chopPanel.setVisible (t == Tab::chop);
    trimPanel.setVisible (t == Tab::trim);
    slicePanel.setVisible (t == Tab::pad);
    processPanel.setVisible (t == Tab::process);
    trimSample.setVisible (editMode() && t == Tab::trim);
    resized();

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

void SliceLabEditor::refreshTabToggles()
{
    const bool ed = editMode();
    sampleTab.setToggleState (samplerMode(), juce::dontSendNotification);
    chopTab.setToggleState (ed && currentTab == Tab::chop, juce::dontSendNotification);
    trimTab.setToggleState (ed && currentTab == Tab::trim, juce::dontSendNotification);
    padTab.setToggleState (ed && currentTab == Tab::pad, juce::dontSendNotification);
    processTab.setToggleState (ed && currentTab == Tab::process, juce::dontSendNotification);
}

void SliceLabEditor::openTab (Tab t)
{
    if (! editMode()) setViewMode (0);
    showTab (t);
}

void SliceLabEditor::openSampleTab()
{
    if (! samplerMode()) setViewMode (2);
    refreshTabToggles();
}

void SliceLabEditor::importSamples()
{
    juce::Component::SafePointer<SliceLabEditor> safe (this);
    if (host.importSamples)
    {
        host.importSamples ([safe] (const juce::Array<juce::File>& files) { if (safe != nullptr) safe->addImportedSamples (files); });
        return;
    }
    auto start = lastFolder.isDirectory() ? lastFolder : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Import samples", start, proc.getAudioWildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              juce::Array<juce::File> files;
                              for (const auto& f : fc.getResults())
                                  if (f.existsAsFile()) files.add (f);
                              if (files.isEmpty()) return;
                              safe->lastFolder = files.getFirst().getParentDirectory();
                              safe->addImportedSamples (files);
                          });
}

//==============================================================================
void SliceLabEditor::setStatus (const juce::String& text, bool isError)
{
    statusLabel.setColour (juce::Label::textColourId, isError ? theme::orange : theme::text);
    statusLabel.setText (text, juce::dontSendNotification);
    statusTicks = 30 * 4;
}

void SliceLabEditor::refreshHistoryButtons()
{
    undoButton.setEnabled (proc.canUndo());
    redoButton.setEnabled (proc.canRedo());
}

void SliceLabEditor::refreshPadSource()
{
    int source = tracksMode() && proc.getNumTracks() > 0 ? proc.currentTrack.load() : SliceLabProcessor::kEditorSource;
    if (const auto take = proc.getSequencer().getRecordingSource(); take && take->kind == seq::LaneKind::trackPad)
        for (int i = 0; i < proc.getNumTracks(); ++i)
            if (proc.getTrack (i).uid == take->trackUid)
            {
                source = i;
                break;
            }
    if (source != pads.getSource()) releaseTypingPads (true);
    pads.setSource (source);
}

void SliceLabEditor::refreshToolbarPlayback()
{
    // The master transport: Play plays the Grid arrangement, except on the Drums and Bass pages, where
    // it loops the page's own pattern; Rec records a new pattern for the page you're on (on Drums it
    // records the pads into the working pattern as it loops, and Shift+Rec saves it).
    const auto& s = proc.getSequencer();
    const auto takeState = s.getTakeState();
    const bool taking = takeState != seq::TakeState::idle;
    const int route = s.toolbarTarget();
    const int index = proc.currentTrack.load();
    const auto* track = index >= 0 && index < proc.getNumTracks() ? &proc.getTrack (index) : nullptr;
    const bool gridPlaying = s.isRunning() && s.getSongBeat() >= 0.0;
    const bool anyPlaying = s.isRunning() || s.isInternalPlay();
    const auto separator = juce::String::fromUTF8 (" \xc2\xb7 ");

    int blocks = 0;
    for (const auto& row : s.song.rows) blocks += (int) row.blocks.size();
    juce::String playLine = s.song.empty() ? juce::String ("Play: the Grid is empty")
                          : "Play: Grid arrangement (" + juce::String (blocks) + (blocks == 1 ? " block)" : " blocks)");
    const bool pageLoop = drumMode() || bassMode() || (tracksMode() && track != nullptr);   // Play loops the page's own pattern
    const bool loopPlaying = pageLoop && s.isRunning() && route == 0 && ! gridPlaying;
    // Drums, Tracks and Bass: the pattern itself (see SliceLabProcessor::mirrorWorkLocked)
    const int boundFrom = bassMode() ? s.bassWorkFrom.load() : tracksMode() ? s.trackWorkFrom.load()
                        : drumMode() ? s.drumWorkFrom.load() : -2;
    const juce::String patternName = boundFrom >= 0 ? "Pattern " + juce::String (boundFrom + 1) : juce::String ("New pattern");
    const juce::String loopName = boundFrom >= -1 ? (boundFrom >= 0 ? patternName : juce::String ("the new pattern"))
                                                  : juce::String ("the working pattern");
    if (pageLoop) playLine = "Play: loops " + loopName;
    if (loopPlaying) playLine = (boundFrom >= -1 ? patternName : juce::String ("Working pattern")) + separator + "Playing";
    if (gridPlaying) playLine = "Grid arrangement" + separator + "Playing";
    const bool drumRecording = drumMode() && proc.isDrumRecording();

    juce::String recLine;
    if (taking)
    {
        recLine = "Recording";
        const auto source = s.getRecordingSource();
        if (source && source->kind == seq::LaneKind::bass) recLine = "Recording Bass";
        else if (source && source->kind == seq::LaneKind::drum) recLine = "Recording Drums";
        else if (source)
            for (int i = 0; i < proc.getNumTracks(); ++i)
                if (proc.getTrack (i).uid == source->trackUid)
                {
                    recLine = "Recording Track " + juce::String (i + 1) + separator + proc.getTrack (i).name;
                    break;
                }
        if (s.takeIsOverdub()) recLine += separator + "Rec again to stop";
    }
    else if (drumRecording) recLine = "Recording Drums" + separator + "Rec again to stop";
    else if (drumMode())  recLine = "Rec: a new drum pattern (Shift: overdub)";
    else if (bassMode())  recLine = "Rec: a new bass pattern (Shift: overdub)";
    else if (editPage() && ! proc.getData().slices.empty()) recLine = "Rec: this sample's pads, on a track";
    else if (track != nullptr) recLine = "Rec: a new pattern for Track " + juce::String (index + 1) + " (Shift: overdub)";
    else recLine = "Rec: select a track to record";
    toolbarTarget.setText (playLine + "\n" + recLine, juce::dontSendNotification);

    toolbarPlay.setEnabled (! taking && (pageLoop ? ! loopPlaying : ! s.song.empty() && ! gridPlaying));
    toolbarPlay.setToggleState (gridPlaying || loopPlaying, juce::dontSendNotification);
    const auto sampleState = proc.getRecState();
    const bool sampling = sampleState == SliceLabProcessor::RecState::recording || sampleState == SliceLabProcessor::RecState::armed;
    toolbarStop.setEnabled (taking || sampling || anyPlaying || route == seq::Sequencer::toolbarGrid);
    toolbarPlay.setTooltip (pageLoop ? "Loop " + loopName + ", to hear it as you build it. (The Grid page plays the arrangement.)"
                            : s.song.empty() ? "Plays the Grid arrangement. Put patterns on the Grid first."
                                             : "Play the Grid arrangement, as arranged");
    toolbarStop.setTooltip (taking || sampling ? "Stop recording and playback" : "Stop playback");
    toolbarPlay.setTitle (pageLoop ? "Play " + loopName : juce::String ("Play Grid arrangement"));
    toolbarQuantize.setButtonText ((s.quantizeOn.load() ? "Quantize 1/" + juce::String (s.quantizeDivision.load()) : juce::String ("Quantize Off"))
                                   + juce::String::fromUTF8 (" \xe2\x96\xbe"));
    toolbarStop.setTitle ("Stop");

    const bool countingIn = takeState == seq::TakeState::armed || takeState == seq::TakeState::countIn;
    toolbarRecord.setButtonText (countingIn ? juce::String (s.countInBeatsLeft()) : juce::String ("Rec"));
    toolbarRecord.setToggleState (taking || drumRecording, juce::dontSendNotification);
    const bool chopped = proc.getData().hasAudio() && ! proc.getData().slices.empty();
    toolbarRecord.setEnabled (taking || bassMode() || drumMode() || track != nullptr || (editPage() && chopped));
    toolbarRecord.setTooltip (taking ? (s.takeIsOverdub() ? "Stop recording; the pattern keeps playing"
                                                            : "Finish the take and keep the pattern playing")
                              : drumRecording ? "Stop recording; the pattern keeps playing"
                                     : bassMode() ? "Record a new bass pattern as it loops (from a stop, after a count-in), straight into "
                                                    "a pattern the Seq and Grid pages show. Rec again to stop; Undo takes it back. "
                                                    "Shift+Rec (or Overdub) records on top of the pattern you're on instead."
                                     : editPage() ? "Record this sample's pads: it becomes a track (or goes to the track that already "
                                                    "plays it, as it is now), and Rec records a new pattern of its pads on the Tracks page. "
                                                    "Rec again to stop; Undo takes it back."
                                     : drumMode() ? "Record a new drum pattern of the pads as it loops (from a stop, after a count-in), "
                                                    "straight into a pattern the Seq and Grid pages show. Rec again to stop; Undo takes it back. "
                                                    "Shift+Rec (or Overdub) records on top of the pattern you're on instead."
                                                  : "Record a new pattern of the selected track's pads as it loops (from a stop, after a "
                                                    "count-in), straight into a pattern the Seq and Grid pages show. Rec again to stop; Undo takes it back. "
                                                    "Shift+Rec (or Overdub) records on top of the pattern you're on instead.");
    if (toolbarRecordsSamples())
    {
        // no interface inputs (and not resampling SliceLab's own output): nothing to record
        const bool noInput = proc.isStandaloneApp() && proc.sampler.source == SliceLabProcessor::RecSource::sidechain
                          && proc.getNumAudioInputs() == 0 && ! sampling;
        recLine = sampling ? "Rec: recording the input" : noInput ? "Rec: no audio input" : "Rec: records the audio input";
        toolbarTarget.setText (playLine + "\n" + recLine, juce::dontSendNotification);
        toolbarRecord.setButtonText ("Rec");
        toolbarRecord.setToggleState (sampling, juce::dontSendNotification);
        toolbarRecord.setEnabled (! noInput);
        toolbarRecord.setTooltip (sampling ? "Stop recording"
                                  : noInput ? "No audio input: pick your audio interface in " + host.audioSettingsName
                                            : "Record from the audio input");
    }
}

void SliceLabEditor::toolbarPlayback (bool play)
{
    auto& s = proc.getSequencerUnlocked();
    if (play)
    {
        // Drums, Bass and Tracks: loop the page's own working pattern
        if (drumMode() || bassMode() || (tracksMode() && proc.getNumTracks() > 0))
        {
            const bool gridPlaying = s.isRunning() && s.getSongBeat() >= 0.0;
            if (s.getTakeState() == seq::TakeState::idle && (gridPlaying || ! s.isRunning() || s.toolbarTarget() != 0))
            {
                s.songMode = false;   // the loop, even if the Grid played last (from the Grid page)
                s.setInternalPlay (true);
            }
        }
        // else the Grid arrangement, as arranged (nothing when the Grid is empty)
        else if (s.getTakeState() == seq::TakeState::idle && ! s.song.empty())
            proc.setToolbarPlayback (seq::Sequencer::toolbarGrid, true);
    }
    else
    {
        proc.stopDrumRecording();
        // Stop: everything (a take, the Grid, a pattern, and recording from the audio input: the
        // recorded audio is kept for Keep or Discard, as the Sample page's own Stop does)
        if (const auto st = proc.getRecState(); st == SliceLabProcessor::RecState::recording || st == SliceLabProcessor::RecState::armed)
        {
            proc.stopRecording();
            samplerPanel.refresh();
        }
        const bool grid = s.toolbarTarget() == seq::Sequencer::toolbarGrid || (s.isRunning() && s.getSongBeat() >= 0.0);
        proc.setToolbarPlayback (grid ? seq::Sequencer::toolbarGrid : 0, false);
    }
    refreshPadSource();
    refreshToolbarPlayback();
}

bool SliceLabEditor::toolbarRecordsSamples() const noexcept
{
    return host.recordSamplesFromToolbar && samplerMode()
        && proc.getSequencer().getTakeState() == seq::TakeState::idle;
}

void SliceLabEditor::addImportedSamples (const juce::Array<juce::File>& files)
{
    if (files.isEmpty()) return;
    setViewMode (0);
    library.addFiles (files);   // each becomes a program; it says what it added
    programChanged();
    showTab (Tab::chop);        // ready to chop, as a kept take is
}

void SliceLabEditor::toggleToolbarRecord()
{
    auto& sequencer = proc.getSequencerUnlocked();
    if (toolbarRecordsSamples())
    {
        // the Sampler page: Rec records from the audio input, as the page's Record button does
        const auto st = proc.getRecState();
        if (st == SliceLabProcessor::RecState::recording || st == SliceLabProcessor::RecState::armed) proc.stopRecording();
        else proc.startRecording();
        samplerPanel.refresh();
        refreshToolbarPlayback();
        return;
    }
    if (sequencer.getTakeState() != seq::TakeState::idle)
        sequencer.stopTake();
    else if (drumMode() || bassMode() || tracksMode())
    {
        // Drums, Tracks and Bass: Rec records a new pattern; Shift+Rec (or Overdub) adds to the one you're on
        recordPagePattern (juce::ModifierKeys::currentModifiers.isShiftDown());
        return;
    }
    else if (editPage())
    {
        // the Edit page: the chopped sample becomes a track (or the track that already plays it), recorded on its page
        juce::String error;
        const int before = proc.getNumTracks();
        const int index = proc.trackOfSampleOnScreen (error);
        if (index < 0) { setStatus (error + ", then Rec records its pads on a track.", true); return; }
        setViewMode (1);
        gotoTrack (index);
        recordPagePattern (false);
        const auto& t = proc.getTrack (index);
        setStatus ((proc.getNumTracks() > before ? "Made Track " : "On Track ") + juce::String (index + 1) + " (" + t.name
                   + "), which plays this sample's chops: recording a new pattern of its pads. Rec again to stop.");
        return;
    }
    else
    {
        // the other pages: the selected track, into a new pattern
        const int index = proc.currentTrack.load();
        if (index < 0 || index >= proc.getNumTracks()) return;
        proc.syncTrackWork();
        startToolbarTake ({ seq::LaneKind::trackPad, proc.getTrack (index).uid });
    }
    refreshPadSource();
    refreshToolbarPlayback();
}

void SliceLabEditor::recordPagePattern (bool overdub)
{
    auto& sequencer = proc.getSequencerUnlocked();
    if (drumMode())
    {
        // the Drums page records the pads onto the steps as the pattern loops
        if (proc.isDrumRecording()) proc.stopDrumRecording();   // Rec or Overdub again: stop
        else if (overdub) proc.startDrumRecording();
        else proc.recordNewDrumPattern();
        overdubbing = overdub && proc.isDrumRecording();
        transport.overdubLit = overdubbing;
        transport.refresh();
        refreshPadSource();
        refreshToolbarPlayback();
        return;
    }
    if (sequencer.getTakeState() != seq::TakeState::idle)
        sequencer.stopTake();   // Rec or Overdub again: stop
    else
    {
        std::optional<seq::RecordingSource> source;
        if (bassMode()) source = seq::RecordingSource { seq::LaneKind::bass, 0 };
        else if (const int index = proc.currentTrack.load(); tracksMode() && index >= 0 && index < proc.getNumTracks())
        {
            proc.syncTrackWork();
            source = seq::RecordingSource { seq::LaneKind::trackPad, proc.getTrack (index).uid };
        }
        if (! source) return;
        juce::String error;
        const int target = overdub ? proc.startRecordingTake (error, source) : proc.recordNewPattern (error, *source);
        if (target < 0)
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Record pattern", error);
        overdubbing = target >= 0 && overdub;
    }
    transport.overdubLit = overdubbing && sequencer.getTakeState() != seq::TakeState::idle;
    transport.refresh();
    refreshPadSource();
    refreshToolbarPlayback();
}

void SliceLabEditor::saveDrumPattern()
{
    juce::String error;
    const int slot = proc.captureDrumPattern (error);
    if (slot < 0) setStatus (error, true);
    else
    {
        setStatus ("Duplicated as Pattern " + juce::String (slot + 1) + ", and that's the one you're on now: changes go into it, "
                   "and the pattern you copied stays as it was.");
        transport.refresh();
    }
    refreshToolbarPlayback();
}

void SliceLabEditor::saveBassPattern()
{
    juce::String error;
    const int slot = proc.captureBassPattern (error);
    if (slot < 0) setStatus (error, true);
    else
    {
        setStatus ("Duplicated as Pattern " + juce::String (slot + 1) + ", and that's the one you're on now: changes go into it, "
                   "and the pattern you copied stays as it was.");
        bassView.refresh();
        transport.refresh();
    }
    refreshToolbarPlayback();
}

void SliceLabEditor::saveTrackPattern()
{
    juce::String error;
    const int slot = proc.captureTrackPattern (error);
    if (slot < 0) setStatus (error, true);
    else
    {
        setStatus ("Duplicated as Pattern " + juce::String (slot + 1) + ", and that's the one you're on now: changes go into it, "
                   "and the pattern you copied stays as it was.");
        transport.refresh();
    }
    refreshToolbarPlayback();
}

void SliceLabEditor::startToolbarTake (seq::RecordingSource source)
{
    juce::String error;
    if (proc.startRecordingTake (error, source) < 0)
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Record pattern", error);
}

void SliceLabEditor::refreshTempoField()
{
    // While Live plays, its tempo is in charge: the field shows it, greyed out. Stopped, it's
    // SliceLab's own tempo (which follows Live's until you set it).
    const bool live = proc.isLivePlaying();
    if (tempo.isEnabled() == live) tempo.setEnabled (! live);
    const double shown = live ? proc.getHostBpm() : proc.getOwnTempo();
    if (! tempo.isDragging() && std::abs (tempo.getValue() - shown) > 1e-6) tempo.setValue (shown);
    const juce::String tip = proc.isStandaloneApp()
        ? "Tempo in BPM, for the sequencer, the Grid, the bass and the click"
        : live ? "Following Live's tempo while Live plays. Stop Live to set SliceLab's own tempo."
        : proc.isOwnTempoChosen()
            ? "SliceLab's tempo while Live is stopped: the sequencer, the Grid, the bass, the count-in and the click. "
              "Live's tempo takes over while Live plays."
            : "Following Live's tempo. Set a tempo here to record or play at another one while Live is stopped; "
              "Live's tempo takes over while Live plays.";
    if (tempo.getTooltip() != tip) tempo.setTooltip (tip);
}

void SliceLabEditor::showQuantizeMenu()
{
    juce::PopupMenu menu;
    // Ids: the note values are their own numbers (4..64); On/Off (quantizeToggleId) is apart from them
    menu.addSectionHeader ("Quantize to");
    const auto& sq = proc.getSequencer();
    const int current = sq.quantizeDivision.load();
    const std::pair<int, const char*> notes[] = { { 4, "1/4 note" }, { 8, "1/8 note" }, { 16, "1/16 note" },
                                                  { 32, "1/32 note" }, { 64, "1/64 note" } };
    for (const auto& [value, name] : notes)
        menu.addItem (value, name, true, value == current);
    menu.addSeparator();
    // recorded hits play on the grid while this is on (they keep their own timing underneath)
    menu.addItem (quantizeToggleId, "Recorded hits play quantized", true, sq.quantizeOn.load());
    juce::Component::SafePointer<SliceLabEditor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (toolbarQuantize), [safe] (int value)
    {
        if (safe != nullptr && value != 0) safe->chooseQuantize (value);
    });
}

void SliceLabEditor::chooseQuantize (int value)
{
    auto& s = proc.getSequencerUnlocked();
    {
        const SliceLabProcessor::HistoryEdit history (proc);
        if (value == quantizeToggleId) s.quantizeOn = ! s.quantizeOn.load();
        else s.quantizeDivision = juce::jlimit (1, 64, value);
    }
    if (value == quantizeToggleId)
        setStatus (s.quantizeOn.load() ? "Quantize on: recorded hits play on the 1/" + juce::String (s.quantizeDivision.load()) + " grid"
                                        : juce::String ("Quantize off: recorded hits play with their own timing"));
    else
        setStatus ("Quantize grid: 1/" + juce::String (value) + " note");
    refreshToolbarPlayback();
}

namespace
{
    /** The Rec menu's Click level: a slider for the metronome's loudness (0 dB is the level it always
        had; it still follows Master). Dragging it is one undo step; double-click goes back to 0 dB. */
    struct ClickLevelItem : juce::PopupMenu::CustomComponent
    {
        ClickLevelItem (SliceLabProcessor& p, bool touch)
            : juce::PopupMenu::CustomComponent (false), proc (p), height (touch ? 56 : 36)
        {
            slider.setSliderStyle (juce::Slider::LinearHorizontal);
            slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, touch ? 76 : 62, height - 12);
            slider.setDoubleClickReturnValue (true, 0.0);
            slider.setColour (juce::Slider::trackColourId, theme::red);
            slider.setColour (juce::Slider::thumbColourId, theme::bright);
            slider.setTooltip ("Click level: how loud the metronome is, on top of Master. 0 dB is the usual level; "
                               "double-click to go back there.");
            slider.onDragStart = [this] { proc.beginHistoryEdit ("click_level"); };
            slider.onDragEnd   = [this] { proc.endHistoryEdit(); };
            attachment = std::make_unique<juce::SliderParameterAttachment> (*proc.apvts.getParameter ("click_level"), slider);
            // after the attachment, which sets the parameter's own text
            slider.textFromValueFunction = [] (double v) { return (v > 0.0 ? "+" : "") + juce::String (v, 1) + " dB"; };
            slider.updateText();
            addAndMakeVisible (slider);
        }

        void getIdealSize (int& w, int& h) override { w = 260; h = height; }
        void resized() override { slider.setBounds (getLocalBounds().reduced (10, 4).withTrimmedLeft (48)); }
        void paint (juce::Graphics& g) override
        {
            g.setColour (theme::text);
            g.setFont (theme::font (14.0f));
            g.drawText ("Level", getLocalBounds().withTrimmedLeft (10).withWidth (48), juce::Justification::centredLeft);
        }

        SliceLabProcessor& proc;
        const int height;
        juce::Slider slider;
        std::unique_ptr<juce::SliderParameterAttachment> attachment;
    };
}

void SliceLabEditor::showToolbarRecordSetup()
{
    const auto& sequencer = proc.getSequencer();
    juce::Component::SafePointer<SliceLabEditor> safe (this);
    juce::PopupMenu menu;
    if (drumMode() && sequencer.getTakeState() == seq::TakeState::idle)
    {
        menu.addItem ("Record live drum hits", [safe]
        {
            if (safe == nullptr || ! safe->drumMode() || safe->proc.getSequencer().getTakeState() != seq::TakeState::idle) return;
            safe->startToolbarTake ({ seq::LaneKind::drum, 0 });
            safe->refreshToolbarPlayback();
        });
        menu.addSeparator();
    }
    menu.addSectionHeader ("Count-in (the click always plays)");
    for (int bars : { 1, 2, 4 })
        menu.addItem (juce::String (bars) + (bars == 1 ? " bar" : " bars"), true, sequencer.countInBars.load() == bars,
                      [safe, bars]
        {
            if (safe == nullptr) return;
            const SliceLabProcessor::HistoryEdit edit (safe->proc);
            safe->proc.getSequencerUnlocked().countInBars = bars;
        });
    menu.addSectionHeader ("Take length");
    for (int bars : { 1, 2, 4, 8, 16 })
        menu.addItem (juce::String (bars) + (bars == 1 ? " bar" : " bars"), true, sequencer.takeBars.load() == bars,
                      [safe, bars]
        {
            if (safe == nullptr) return;
            const SliceLabProcessor::HistoryEdit edit (safe->proc);
            safe->proc.getSequencerUnlocked().takeBars = bars;
        });
    menu.addSectionHeader ("While recording");
    menu.addItem ("Click", true, sequencer.clickWhileRecording.load(), [safe]
    {
        if (safe == nullptr) return;
        const SliceLabProcessor::HistoryEdit edit (safe->proc);
        auto& s = safe->proc.getSequencerUnlocked();
        s.clickWhileRecording = ! s.clickWhileRecording.load();
    });
    menu.addSectionHeader ("Click level");
    menu.addCustomItem (-1, std::make_unique<ClickLevelItem> (proc, touchLayout), nullptr, "Click level");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (toolbarRecordSetup));
}

void SliceLabEditor::applyHistoryEdit (bool redo)
{
    if (redo ? ! proc.canRedo() : ! proc.canUndo()) return;

    processPanel.cancelCrop();
    stopPlayButton();
    const int oldLength = proc.getData().numSamples();
    if (redo) proc.redo();
    else      proc.undo();

    wave.audioChanged();
    lastAudioRevision = proc.getAudioRevision();
    if (proc.getProgramSwitchCount() != lastProgramSwitch)
        programChanged();
    if (oldLength != proc.getData().numSamples())
    {
        wave.clearRange();
        if (currentTab == Tab::trim) wave.zoomToSlice (proc.getSelectedSlice());
        else                        wave.zoomToFit();
    }
    if (bassMode()) { bassView.refresh(); bassView.presetBar.refresh(); }
    if (drumMode()) drumView.refresh();
    if (seqMode()) seqView.refresh();
    if (gridMode()) gridView.refresh();
    setStatus (redo ? "Redid edit" : "Undid edit");
    refreshAll();
}

void SliceLabEditor::refreshAll()
{
    const auto& d = proc.getData();
    const int numTracks = proc.getNumTracks();

    if (tracksMode())
    {
        if (proc.currentTrack >= numTracks) proc.currentTrack = juce::jmax (0, numTracks - 1);
        refreshPadSource();

        if (numTracks > 0)
        {
            const auto& t = proc.getTrack (proc.currentTrack);
            sampleBox.setCaption ("Track " + juce::String (proc.currentTrack + 1) + " of " + juce::String (numTracks)
                                  + "  -  " + proc.trackChannelText (proc.currentTrack));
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
        {
            const int sel = proc.getSelectedSlice();
            const bool valid = d.hasAudio() && sel >= 0 && sel < (int) d.slices.size();
            const auto& sl = valid ? d.slices[(size_t) sel] : slicelab::Slice{};
            trimSample.setEnabled (valid && sl.length() >= 16 && (sl.start > 0 || sl.end < d.numSamples()));
        }
    }

    refreshHistoryButtons();
    refreshToolbarPlayback();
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
    master.setLimiter (master.limiterOn, proc.takeLimiterGain() < 0.989f);   // lit while it takes off more than 0.1 dB
    const auto now = juce::Time::getMillisecondCounter();
    if (waitingForCrateSample && now - lastCrateCheck >= 500)
    {
        lastCrateCheck = now;
        receiveCrateSample (false);
    }
    refreshTempoField();
    if (host.projectHasChanges && now - lastProjectCheck >= 250)
    {
        lastProjectCheck = now;
        showProjectChanged (host.projectHasChanges());
    }
    // (the Drums page's Rec, Tracks and Bass takes and Erase: the processor takes them in itself)
    {
        // the Grid kept playing on another page: when it stops, that page plays its own pattern again
        auto& sq = proc.getSequencerUnlocked();
        if (sq.songMode.load() && ! gridMode() && ! sq.isRunning()) sq.songMode = false;
    }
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

    refreshPadSource();
    releaseTypingPads (! hasKeyboardFocus (true));
    pads.tick();
    refreshToolbarPlayback();
    // Overdub stays lit while its recording runs (stopped by Stop or another page too)
    if (overdubbing && proc.getSequencer().getTakeState() == seq::TakeState::idle && ! proc.isDrumRecording()) overdubbing = false;
    transport.overdubLit = overdubbing;
    if (bassMode()) { bassView.tick(); transport.tick(); }
    else if (drumMode()) { drumView.tick(); transport.tick(); }
    else if (seqMode()) { seqView.tick(); transport.tick(); }
    else if (gridMode()) gridView.tick();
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
    if (key == juce::KeyPress::escapeKey && processPanel.cancelCrop()) return true;
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { applyHistoryEdit (false); return true; }
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0))
    { applyHistoryEdit (true); return true; }
    if ((tracksMode() || editMode()) && playTypingPad (key)) return true;
    if (tracksMode())
    {
        if (key == juce::KeyPress::leftKey)  { gotoTrack (proc.currentTrack - 1); return true; }
        if (key == juce::KeyPress::rightKey) { gotoTrack (proc.currentTrack + 1); return true; }
        return false;
    }
    if (samplerMode() || showingDig) return false;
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
    return false;
}

//==============================================================================
bool SliceLabEditor::playTypingPad (const juce::KeyPress& key)
{
    const int code = key.getKeyCode();
    if (code < 'A' || code > 'z' || key.getModifiers().isAnyModifierKeyDown()
        || dynamic_cast<juce::TextEditor*> (getCurrentlyFocusedComponent()) != nullptr) return false;

    const auto* end = typingPadKeys + typingPadsPerBank;
    const auto* found = std::find (typingPadKeys, end, (char) juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) code));
    if (found == end) return false;
    if (proc.isLearningLowKey())
    {
        // LEARN waits for a MIDI note: a typing key has none, so say so instead of playing a pad
        pads.showLearnNeedsMidi();
        return true;
    }
    const int slot = (int) (found - typingPadKeys);
    auto& held = heldTypingPads[(size_t) slot];
    if (held.index >= 0) return true;  // ignore OS key repeat, even if the bank changes while held

    const int index = proc.padBank.load() * typingPadsPerBank + slot;
    const int source = pads.getSource();
    int uid = 0;
    if (source >= 0)
    {
        if (source >= proc.getNumTracks() || ! proc.getTrack (source).padHasChop (index)) return true;
        uid = proc.getTrack (source).uid;
    }
    else if (index < 0 || index >= (int) proc.getData().slices.size())
        return true;

    held = { index, uid };
    proc.uiTypingPad (uid, index, true);
    return true;
}

bool SliceLabEditor::keyStateChanged (bool isKeyDown)
{
    return ! isKeyDown && releaseTypingPads (false);
}

void SliceLabEditor::focusOfChildComponentChanged (FocusChangeType)
{
    if (! hasKeyboardFocus (true)) releaseTypingPads (true);
}

bool SliceLabEditor::releaseTypingPads (bool force)
{
    bool released = false;
    for (size_t i = 0; i < heldTypingPads.size(); ++i)
    {
        auto& held = heldTypingPads[i];
        if (held.index < 0 || (! force && juce::KeyPress::isKeyCurrentlyDown (typingPadKeys[i]))) continue;
        proc.uiTypingPad (held.trackUid, held.index, false);
        held = {};
        released = true;
    }
    return released;
}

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

namespace
{
    juce::File cratePending()
    {
        // Where the Crate-Digger app leaves a sample for SliceLab: ~/Library/Application Support on
        // a Mac, the user's app data folder elsewhere (~/.config on Linux).
        auto appData = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
       #if JUCE_MAC
        appData = appData.getChildFile ("Application Support");
       #endif
        return appData.getChildFile ("Crate-Digger/SliceLab/pending");
    }
}

void SliceLabEditor::showCrateDiggerMenu()
{
    enum { receive = 1, originalTempo, projectTempo, chop, credit };
    const bool imported = proc.getData().sourceCredit.isNotEmpty();
    const auto& tune = proc.getTune();
    const double hostBpm = proc.isStandaloneApp() ? proc.getOwnTempo() : proc.getHostBpm();
    juce::PopupMenu menu;
    menu.addItem (receive, waitingForCrateSample ? "Stop Waiting" : "Receive Sample");
    if (imported)
    {
        menu.addSeparator();
        menu.addItem (originalTempo, "Original Tempo", tune.originalBpm > 0.0,
                      juce::approximatelyEqual (tune.targetBpm, tune.originalBpm));
        menu.addItem (projectTempo, "Project Tempo (" + juce::String (hostBpm, 1) + " BPM)",
                      tune.originalBpm > 0.0 && hostBpm >= proc.getMinTargetBpm() && hostBpm <= proc.getMaxTargetBpm(),
                      juce::approximatelyEqual (hostBpm, tune.targetBpm));
        menu.addItem (chop, "Chop to Pads");
        menu.addItem (credit, "Source Credit");
    }
    juce::Component::SafePointer<SliceLabEditor> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (crateDigger), [safe, hostBpm] (int action)
    {
        if (safe == nullptr || action == 0) return;
        auto& editor = *safe;
        auto& p = editor.proc;
        switch (action)
        {
            case receive:
                if (editor.waitingForCrateSample)
                {
                    editor.waitingForCrateSample = false;
                    editor.crateDigger.setButtonText ("Crate-Digger");
                    editor.setStatus ("Stopped waiting for a Crate-Digger sample");
                }
                else editor.receiveCrateSample (true);
                break;
            case originalTempo: p.setTargetBpm (p.getTune().originalBpm); break;
            case projectTempo: p.setPreserveKey (true); p.setTargetBpm (hostBpm); break;
            case chop:
                editor.chopToPads();
                editor.setStatus (juce::String ((int) p.getData().slices.size()) + " chops ready on the pads");
                break;
            case credit:
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Source Credit",
                                                        p.getData().sourceCredit);
                break;
            default: break;
        }
    });
}

void SliceLabEditor::chopToPads()
{
    auto settings = proc.chopSettings;
    settings.mode = slicelab::ChopMode::threshold;
    proc.chop (settings);
    proc.padBank = 0;
    showTab (Tab::chop);
    refreshAll();
}

juce::String SliceLabEditor::loadDigSample (const juce::File& folder)
{
    const SliceLabProcessor::HistoryEdit history (proc);
    juce::String error;
    if (! proc.importCrateSample (folder, error))
    {
        setStatus (error, true);
        return error;
    }

    setViewMode (0);
    programChanged();
    chopToPads();
    setStatus ("Added to Library");
    return {};
}

void SliceLabEditor::receiveCrateSample (bool armIfEmpty)
{
    const auto pending = cratePending();
    if (! pending.isDirectory())
    {
        if (armIfEmpty)
        {
            waitingForCrateSample = true;
            crateDigger.setButtonText ("Waiting...");
            setStatus ("Waiting for a sample from Crate-Digger");
        }
        return;
    }

    juce::InterProcessLock lock ("SliceLab.CrateDigger.Transfer");
    if (! lock.enter (0)) return;
    struct ExitLock
    {
        juce::InterProcessLock& lock;
        ~ExitLock() { lock.exit(); }
    } unlock { lock };
    if (! pending.isDirectory()) return;

    waitingForCrateSample = false;
    crateDigger.setButtonText ("Crate-Digger");
    juce::String error;
    if (! proc.importCrateSample (pending, error))
    {
        setStatus (error, true);
        return;
    }

    // Move the completed transfer out of the inbox in one operation before cleanup.
    const auto consumed = pending.getSiblingFile ("received-" + juce::Uuid().toString());
    if (pending.moveFileTo (consumed)) consumed.deleteRecursively();
    setViewMode (0);
    wave.clearRange();
    wave.setCue (0);
    wave.audioChanged();
    wave.zoomToFit();
    lastAudioRevision = proc.getAudioRevision();
    refreshAll();
    setStatus ("Received " + proc.getData().name + " from Crate-Digger");
}

void SliceLabEditor::loadFile (const juce::File& f, int attempt)
{
    juce::String error;
    if (f.hasFileExtension (SliceLabProcessor::kTrackFileExtension))
    {
        const int idx = proc.loadTrackFromFile (f, error);
        if (idx < 0) { setStatus (error, true); return; }
        setViewMode (1);
        setStatus ("Loaded " + f.getFileName() + " as track " + juce::String (idx + 1) + ", "
                   + proc.trackChannelText (idx));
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
    g.setColour (theme::bright);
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

//==============================================================================
// The processor's editor is made here, so the engine library (SliceLabEngine) needs nothing from the UI.
juce::AudioProcessorEditor* SliceLabProcessor::createEditor()
{
    return new SliceLabEditor (*this);
}

void SliceLabEditor::openPatternPage (int pattern)
{
    const auto& sq = proc.getSequencer();
    if (pattern < 0 || pattern >= sq.patternCount()) return;
    const auto parts = seq::partsOf (sq.patterns[(size_t) pattern]);
    if (parts.empty())
    {
        proc.openPattern (pattern);
        setViewMode (SliceLabProcessor::kSeqPage);
        return;
    }
    // its own instrument's page, showing it
    const auto part = parts.front();
    {
        int pageToOpen = SliceLabProcessor::kSeqPage;
        int track = -1;
        switch (part.kind)
        {
            case seq::RowKind::drums: pageToOpen = SliceLabProcessor::kDrumPage; break;
            case seq::RowKind::bass:  pageToOpen = SliceLabProcessor::kBassPage; break;
            case seq::RowKind::chops: break;                   // the Seq page, where chop lanes are
            case seq::RowKind::track:
                track = proc.trackIndexForUid (part.trackUid);
                if (track >= 0) pageToOpen = 1;                // Tracks
                break;
        }
        const SliceLabProcessor::HistoryEdit history (proc);
        if (track >= 0) { gotoTrack (track); proc.syncTrackWork(); proc.loadTrackWork (pattern); track = -1; }
        else if (part.kind == seq::RowKind::drums) proc.loadDrumWork (pattern);
        else if (part.kind == seq::RowKind::bass) proc.loadBassWork (pattern);
        else proc.openPattern (pattern, false);
        if (track >= 0) gotoTrack (track);
        setViewMode (pageToOpen);
    }
}

void SliceLabEditor::showProjectChanged (bool changed)
{
    if (changed == projectShownChanged) return;
    projectShownChanged = changed;
    // amber for something pending, with a dot so it doesn't rely on the colour alone
    projectButton.setButtonText (changed ? juce::String::fromUTF8 ("Project \xe2\x97\x8f") : juce::String ("Project"));
    if (changed) projectButton.setColour (juce::TextButton::textColourOffId, theme::orange);
    else projectButton.removeColour (juce::TextButton::textColourOffId);
    projectButton.setTooltip (changed ? "New, open or save a project. There are changes that aren't saved yet."
                                      : "New, open or save a project");
}
