#pragma once

#include "PluginProcessor.h"
#include "WaveformView.h"
#include "PadGrid.h"
#include "Panels.h"
#include "TrackView.h"
#include "TuneStrip.h"
#include "LibraryPanel.h"
#include "SamplerView.h"
#include "BassView.h"
#include "DrumView.h"
#ifndef SLICELAB_WITH_DIG
 #define SLICELAB_WITH_DIG 1   // CMake sets it: -DSLICELAB_WITH_DIG=OFF builds without the web view and the Dig page
#endif
#if SLICELAB_WITH_DIG
 #include "DigPage.h"
#endif
#include "ExportPanel.h"
#include "GridView.h"
#include "Widgets.h"
#include "Theme.h"
#include "HostOptions.h"

/** MPC-style layout: the sample screen on top (header, waveform, tab panel, bottom bar)
    and the pad section below it. */
class SliceLabEditor : public juce::AudioProcessorEditor,
                       public juce::FileDragAndDropTarget,
                       public juce::TextDragAndDropTarget,
                       private juce::Timer
{
public:
    explicit SliceLabEditor (SliceLabProcessor&, SliceLabHostOptions = {});
    ~SliceLabEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

    /** For a touch screen: the sample display gives up height so the page tabs, the toolbar, the
        bottom bar and the controls panel get taller and easier to hit; the pad bank buttons move
        into the toolbar (one row), so the pads get bigger, and the toolbar's buttons grow.
        Off: the desktop layout. */
    void setTouchLayout (bool on);
    /** The Drums page: saves the working pattern as a new pattern for the Grid (Shift+Rec). */
    /** Tracks and Bass: Rec records a new pattern; Overdub (Shift+Rec) records on top of the one on screen. Again: stop. */
    void recordPagePattern (bool overdub);
    bool overdubbing = false;
    void saveDrumPattern();
    /** Shows a pattern on its own instrument's page (Drums, Bass, the track's Tracks page; chops on Seq). */
    void openPatternPage (int pattern);
    void saveBassPattern();
    void saveTrackPattern();
    /** Shows a message in the status line, as SliceLab's own do (for a host's actions). */
    void showStatus (const juce::String& message, bool isError = false) { setStatus (message, isError); }
    bool isTouchLayout() const noexcept { return touchLayout; }

    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;
    void focusOfChildComponentChanged (FocusChangeType) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { setDragHover (true); }
    void fileDragExit (const juce::StringArray&) override { setDragHover (false); }

    // Some apps hand over a dragged sample as a path or file:// URL in plain text
    bool isInterestedInTextDrag (const juce::String& text) override;
    void textDropped (const juce::String& text, int x, int y) override;
    void textDragEnter (const juce::String&, int, int) override { setDragHover (true); }
    void textDragExit (const juce::String&) override { setDragHover (false); }

private:
    enum class Tab { chop = 0, pad = 1, process = 2, trim = 3 };

    void timerCallback() override;
    void loadFile (const juce::File&, int attempt = 0);
    void loadFirstAudioFile (const juce::StringArray& paths);
    static juce::StringArray pathsFromText (const juce::String& text);
    void setDragHover (bool);
    void openFileChooser();
    void showCrateDiggerMenu();
    void receiveCrateSample (bool armIfEmpty);
    juce::String loadDigSample (const juce::File&);
    void chopToPads();
    void showTab (Tab);
    /** A tab of the Edit page from the bar: Sample is its own page (proc.viewMode 2); the others
        are the Edit page proper (0), so they leave the Sample tab. */
    void openTab (Tab);
    void openSampleTab();
    void refreshTabToggles();
    /** Import: the host's (SliceBox: SD card or USB drive), else a file chooser. Each sample becomes a program. */
    void importSamples();
    void setStatus (const juce::String&, bool isError = false);
    void refreshHistoryButtons();
    void refreshToolbarPlayback();
    void toolbarPlayback (bool play);
    void toggleToolbarRecord();
    void startToolbarTake (seq::RecordingSource);
    void showToolbarRecordSetup();
    void refreshPadSource();
    void applyHistoryEdit (bool redo);
    void refreshAll();
    void setViewMode (int mode);
    static constexpr int kDigPage = 8;   // editor-only; the saved page stays where it was
    bool showingDig = false;
    int page() const noexcept { return showingDig ? kDigPage : proc.viewMode.load(); }
    bool tracksMode() const noexcept { return page() == 1; }
    /** The Edit page's Sample tab (Import, Library and recording). It keeps the Sampler page's
        number, 2, so saved sets and the panel's page.sampler still find it. */
    bool samplerMode() const noexcept { return page() == 2; }
    /** The Edit page's Chop, Trim, Pad and Process tabs (the waveform). */
    bool editMode() const noexcept { return page() == 0; }
    /** Anywhere on the Edit page, the Sample tab included. */
    bool editPage() const noexcept { return editMode() || samplerMode(); }
    bool bassMode() const noexcept { return page() == SliceLabProcessor::kBassPage; }
    bool drumMode() const noexcept { return page() == SliceLabProcessor::kDrumPage; }
    bool seqMode() const noexcept { return page() == SliceLabProcessor::kSeqPage; }
    bool gridMode() const noexcept { return page() == SliceLabProcessor::kGridPage; }
    /** Pages that fill the window (no pads on screen). */
    bool fullPage() const noexcept { return showingDig || bassMode() || drumMode() || seqMode() || gridMode(); }
    void gotoTrack (int index);
    void gotoProgram (int index);
    void programChanged();
    void showLibrary (bool show);
    bool libraryShown() const noexcept { return library.isVisible(); }
    void handleDroppedPaths (const juce::StringArray& paths);
    void showTrackMenu();
    void doSliceToNewTrack();
    void stopPlayButton();
    bool playTypingPad (const juce::KeyPress&);
    bool releaseTypingPads (bool force);

    SliceLabProcessor& proc;
    const SliceLabHostOptions host;   // extras for SliceBox; all off in the plugin
    theme::StartWithSavedSkin startSkin;   // before anything takes up a colour
    theme::LookAndFeel lnf;
    juce::TooltipWindow tooltips { this, 700 };

    // header
    /** The page (proc.viewMode) each button of viewSwitch shows, left to right. The page numbers
        are saved with the set, so they keep their old values whatever order the buttons are in.
        The Sampler (2) has no button: it's the Edit page's Sample tab. */
   #if SLICELAB_WITH_DIG
    SegmentedControl viewSwitch { { "Dig", "Edit", "Tracks", "Bass", "Drums", "Sequencer", "Grid" } };
    static constexpr int allPageButtons[] = { kDigPage, 0, 1, 3, 4, 5, 6 };
   #else
    SegmentedControl viewSwitch { { "Edit", "Tracks", "Bass", "Drums", "Sequencer", "Grid" } };
    static constexpr int allPageButtons[] = { 0, 1, 3, 4, 5, 6 };
   #endif
    std::vector<int> pageOfButton { std::begin (allPageButtons), std::end (allPageButtons) };
    int numPageButtons() const noexcept { return (int) pageOfButton.size(); }
    SampleBox sampleBox;
    juce::TextButton prevArrow { juce::String::fromUTF8 ("\xe2\x97\x80") }, nextArrow { juce::String::fromUTF8 ("\xe2\x96\xb6") };
    juce::Label statusLabel;
    juce::TextButton undoButton { "Undo" }, redoButton { "Redo" };
    juce::TextButton toolbarPlay { "Play" }, toolbarStop { "Stop" }, toolbarRecord { "Rec" },
                     toolbarRecordSetup { juce::String::fromUTF8 ("▾") };
    /** The quantize grid (1/4 .. 1/64), shared with the Drums and Sequencer pages' grid and used
        by Quantize in the pattern bar's menu. */
    juce::TextButton toolbarQuantize;
    void showQuantizeMenu();
public:
    /** The toolbar Quantize menu's choice: a note value (4..64), or quantizeToggleId to switch
        playing recorded hits on the grid on or off. One undo step. */
    void chooseQuantize (int value);
    static constexpr int quantizeToggleId = 1000;
private:
    void refreshTempoField();
    juce::Label toolbarTarget;
    theme::SkinPicker skinPicker;
    /** Master: a knob from Off (fully left) to 0 dB, with its level written beside it.
        Its home is the safe -12 dB: double-click (or the panel's push) goes back there. */
    struct MasterKnob : juce::Component,
                        public juce::SettableTooltipClient
    {
        MasterKnob();
        Dial knob;
        static juce::String text (double db);
        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseUp (const juce::MouseEvent&) override;
        /** The wheel (or the panel's data wheel, when the readout has the focus) turns the knob. */
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { knob.mouseWheelMove (e, w); }

        /** The LIMIT switch under the level: the output limiter on or off (to compare), lit while it limits. */
        std::function<void()> onLimitClick;
        void setLimiter (bool on, bool active);
        bool limiterOn = true, limiting = false;
        juce::Rectangle<int> limitArea;
    };
    std::unique_ptr<juce::ParameterAttachment> limitAttachment;
    MasterKnob master;
    DataField tempo { "Tempo" };   // standalone app only: there's no Live to give the tempo
    juce::TextButton exportButton { "Export" };
    juce::TextButton importButton { "Import" };   // only when the host sets importSamples
    juce::TextButton projectButton { "Project" }; // only when the host sets projectMenu
public:
    /** Marks the Project button for unsaved changes (the host's projectHasChanges, polled). */
    void showProjectChanged (bool changed);
    bool showsProjectChanged() const noexcept { return projectShownChanged; }
private:
    bool projectShownChanged = false;
    juce::uint32 lastProjectCheck = 0;
    juce::TextButton effectsButton { "FX" };      // only when the host sets showEffects
    ExportPanel exportPanel { proc, host };
    /** Adds samples as programs and opens the Edit page's Chop tab (Import's result). */
    void addImportedSamples (const juce::Array<juce::File>&);
    /** On the Sample tab with recordSamplesFromToolbar: Rec starts and stops a take. */
    bool toolbarRecordsSamples() const noexcept;
    std::unique_ptr<juce::ParameterAttachment> masterAttachment;

    // screen
   #if SLICELAB_WITH_DIG
    DigPage digPage;
   #endif
    WaveformView wave;
    TuneStrip tuneStrip;
    ChopPanel chopPanel;
    TrimPanel trimPanel;
    SlicePanel slicePanel;
    ProcessPanel processPanel;
    TrackWaveView trackWave;
    TrackPanel trackPanel;
    LibraryPanel library;
    SamplerScreen samplerScreen;
    SamplerPanel samplerPanel;
    BassView bassView;
    DrumView drumView;
    SequencerView seqView;
    GridView gridView;
    SeqTransport transport;
    juce::TextButton libraryButton { "Library" }, crateDigger { "Crate-Digger" };
    bool waitingForCrateSample = false;
    uint32_t lastCrateCheck = 0;

    // bottom bar
    ModeTab sampleTab { "Sample" }, chopTab { "Chop" }, trimTab { "Trim" }, padTab { "Pad" }, processTab { "Process" };
    juce::TextButton zoomOut { "-" }, zoomIn { "+" }, playButton { "Play" }, slicePlus { "Slice+" },
                     sliceToTrack { "Slice to new track" }, trimSample { "Trim sample" },
                     prevTrack { "Prev track" }, nextTrack { "Next track" }, resetPads { "Reset pads" }, deleteTake { "Delete take" };
    void askDeleteTake();
    void doTrimSample();
    Tab currentTab = Tab::chop;
    int playingSource = 0, playingIndex = -1;
    static constexpr char typingPadKeys[] = "AWSEDFTGYHUJKOLP";
    static constexpr int typingPadsPerBank = (int) std::size (typingPadKeys) - 1;
    struct HeldTypingPad { int index = -1, trackUid = 0; };
    std::array<HeldTypingPad, typingPadsPerBank> heldTypingPads;

    // pads
    PadGrid pads;
    PadBankBar bankBar { pads };   // the pad banks in the toolbar, in the touch layout

    juce::Rectangle<int> screenArea, headerArea, historyArea, barArea, panelArea, zoomArea, padArea;
    bool touchLayout = false;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastFolder;
    bool dragHover = false;
    int lastVersion = -1, lastAudioRevision = -1, lastProgramSwitch = -1;
    int statusTicks = 0;
    int lastTrimSlice = -1, lastRecState = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SliceLabEditor)
};
