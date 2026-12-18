#pragma once

#include "StemExport.h"
#include "Widgets.h"
#include "Theme.h"
#include "HostOptions.h"

/** The Export panel. Opens over the whole window from the header's Export button.

    Its main page lists the Grid's tracks: each one ticked becomes one WAV file that plays its
    patterns in order, exactly as arranged, all starting at bar 1 so they line up in Live.
    "More" holds the two other ways to export: one pattern on its own, and recording each sound
    while Live plays. */
class ExportPanel : public juce::Component,
                    private juce::Timer
{
public:
    explicit ExportPanel (SliceLabProcessor&, SliceLabHostOptions = {});
    ~ExportPanel() override;

    /** Shows the panel with up-to-date choices. */
    void open();
    std::function<void()> onClose;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override {}   // clicks don't fall through to the page

    enum View { gridView = 0, patternView, liveView };
    void setView (int);
    int getView() const noexcept { return view; }

    /** One Grid track: tick, name, a picture of its blocks, and how long its file is. */
    struct GridRow : public juce::Component
    {
        GridRow (ExportPanel&, int row);
        void resized() override;
        void paint (juce::Graphics&) override;
        ExportPanel& owner;
        int row;
        juce::String name, source, key;
        juce::Colour colour;
        bool muted = false;
        /** The other ticked rows that go into the same file (a Drums or Bass row added with "+"
            plays in its instrument's file), for the row's note. */
        juce::StringArray sharesFileWith;
        juce::ToggleButton tick;
        std::unique_ptr<juce::ToggleButton> split;   // the Drums row: one file per drum voice
    };

private:

    /** A sound in the pattern and Record-from-Live lists. */
    struct StemRow : public juce::Component
    {
        StemRow (int stem, const juce::String& name, const juce::String& note, bool available);
        void resized() override;
        void paint (juce::Graphics&) override;
        int stem;
        juce::String note;
        juce::ToggleButton tick;
    };

    /** Drag this onto Live to drop the files from the last export. */
    struct DragFiles : public juce::Component, public juce::SettableTooltipClient
    {
        juce::StringArray paths;
        void paint (juce::Graphics&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        bool dragging = false;
        void mouseUp (const juce::MouseEvent&) override { dragging = false; }
    };

    void timerCallback() override;
    bool recordMode() const { return view == liveView; }
    void rebuildList();
    void updateControls();
    void setDefaultBars();
    void savePrefs();
    void go();
    stems::Settings makeSettings() const;
    void showResult (const stems::Result&);
    void setStatus (const juce::String&, bool error = false);
    double chosenRate() const;
    juce::File chosenFolder() const;
    void chooseFolder();
    juce::String rateName (int index) const;
    void showMoreMenu();
    void selectAll (bool on);
    int tickedRows() const;
    /** The files a Grid export writes, one per instrument: rows of one instrument (Drums and the
        Drums rows added with "+", Bass and Bass 2) play into the same file. Also fills each row's
        sharesFileWith. (With drums split per voice, a drum machine's files count as one here.) */
    int tickedFiles();
    bool filesEstimated = false;   // tickedFiles: drums split per voice, so the count is an estimate
    void setDrumsSplit (bool on);
    juce::Range<int> exportBars() const;   // start bar and end bar (exclusive) of a Grid export

    SliceLabProcessor& proc;
    const SliceLabHostOptions host;
    /** SliceBox (exportMainMix): what the Grid tracks page writes. */
    enum What { whatStems = 0, whatMix, whatBoth };
    int what() const noexcept;
    void showFolder();
    int view = gridView;
    juce::Rectangle<int> box, titleArea, blurbArea, rulerArea, bottomArea;
    juce::TextButton close { juce::String::fromUTF8 ("\xe2\x9c\x95") };
    juce::TextButton back { juce::String::fromUTF8 ("\xe2\x97\x80  Grid tracks") };
    juce::TextButton more { juce::String::fromUTF8 ("More  \xe2\x96\xbe") };
    juce::TextButton allButton { "Select all" }, noneButton { "Select none" };
    juce::String blurb;
    DataField length { "Length" }, gridEnds { "Last notes" };
    DataField pattern { "Pattern" }, bars { "Bars" }, tempo { "Tempo" }, ends { "Ends" }, drums { "Drums" };
    DataField rate { "Sample rate" }, depth { "Bit depth" }, whatField { "Export" };
    juce::Viewport listView;
    juce::Component listContent;
    std::vector<std::unique_ptr<GridRow>> gridRows;
    std::vector<std::unique_ptr<StemRow>> rows;
    juce::Label emptyNote;
    juce::ToggleButton mixToggle { "Also export the full mix" };
    juce::TextButton folderButton, goButton { "Export" }, reveal { "Show in Finder" };
    DragFiles dragFiles;
    juce::Label status;

    std::map<juce::String, bool> rowTicks;   // the Grid tracks you ticked or unticked, by instrument
    bool drumsSplit = false;
    int rightWidth = 80;   // the Grid rows' right column: bar count (and the Drums split toggle)
    std::array<bool, SliceLabProcessor::numStems> skip {};
    std::unique_ptr<stems::RenderJob> job;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Array<juce::File> lastFiles;
    int lastResults = 0;

    friend struct ExportPanelTest;
};
