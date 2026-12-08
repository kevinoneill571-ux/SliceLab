#pragma once

#include "StemExport.h"
#include "Widgets.h"
#include "Theme.h"

/** The Export panel: renders the pattern, or records from Live, as one WAV per sound (stems).
    Opens over the whole window from the header's Export button. */
class ExportPanel : public juce::Component,
                    private juce::Timer
{
public:
    explicit ExportPanel (SliceLabProcessor&);
    ~ExportPanel() override;

    /** Shows the panel with up-to-date choices. */
    void open();
    std::function<void()> onClose;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override {}   // clicks don't fall through to the page

private:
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
    bool recordMode() const { return mode.getSelected() == 1; }
    bool songChosen() const { return juce::roundToInt (pattern.getValue()) == 0; }
    void rebuildList();
    void updateModeControls();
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

    SliceLabProcessor& proc;
    juce::Rectangle<int> box, titleArea, listTitleArea, bottomArea;
    juce::TextButton close { juce::String::fromUTF8 ("\xe2\x9c\x95") };
    SegmentedControl mode { { "Render pattern", "Record from Live" } };
    juce::Label blurb;
    DataField pattern { "Pattern" }, bars { "Bars" }, tempo { "Tempo" }, ends { "Ends" }, drums { "Drums" };
    DataField format { "Format" }, rate { "Sample rate" }, depth { "Bit depth" };
    juce::Viewport listView;
    juce::Component listContent;
    std::vector<std::unique_ptr<StemRow>> rows;
    juce::Label emptyNote;
    juce::ToggleButton mixToggle { "Also export the full mix" };
    juce::TextButton folderButton, goButton { "Render" }, reveal { "Show in Finder" };
    DragFiles dragFiles;
    juce::Label status;

    std::array<bool, SliceLabProcessor::numStems> skip {};
    std::unique_ptr<stems::RenderJob> job;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Array<juce::File> lastFiles;
    int lastResults = 0;
};
