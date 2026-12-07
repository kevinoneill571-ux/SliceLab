#pragma once

#include "PluginProcessor.h"
#include "Widgets.h"
#include "Theme.h"

/** The sample library (like the MPC's program list): every program with its key, BPM and
    number of chops. Click one to show it, add samples from the Mac, duplicate, rename, delete,
    and save or open the whole library as a .slicelib file. Opens over the waveform. */
class LibraryPanel : public juce::Component,
                     private juce::ListBoxModel
{
public:
    explicit LibraryPanel (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

    /** Opens the Mac's file browser to pick one or more audio files; each becomes a program. */
    void chooseSamplesToAdd();
    void addFiles (const juce::Array<juce::File>&);

    std::function<void (const juce::String&, bool isError)> onStatus;
    std::function<void()> onClose;

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void returnKeyPressed (int row) override;

    void renameProgram (int index);
    void deleteProgram (int index);
    void saveLibrary();
    void openLibrary();
    void status (const juce::String& s, bool err = false) { if (onStatus) onStatus (s, err); }

    struct Columns { juce::Rectangle<int> num, name, key, bpm, chops, length; };
    static Columns columnsFor (juce::Rectangle<int> row);

    SliceLabProcessor& proc;
    juce::TextButton addSamples { "+ Add samples" }, duplicate { "Duplicate" }, rename { "Rename" },
                     remove { "Delete" }, saveLib { "Save library" }, openLib { "Open library" }, close { "Close" };
    juce::ListBox list;
    juce::Rectangle<int> titleArea, headArea;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File lastFolder;
};
