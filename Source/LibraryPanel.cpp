#include "LibraryPanel.h"
#include "Analysis.h"

using namespace slicelab;

LibraryPanel::LibraryPanel (SliceLabProcessor& p) : proc (p)
{
    addSamples.getProperties().set ("primary", true);
    addSamples.setTooltip ("Pick audio files from your Mac (any folder or drive). Each one becomes a new program.");
    duplicate.setTooltip ("Copy this program (sample, chops, pad and pitch / tempo settings)");
    rename.setTooltip ("Rename this program (or double-click its name)");
    remove.setTooltip ("Delete this program from the library");
    saveLib.setTooltip ("Save every program in one .slicelib file, to use in other Live sets");
    openLib.setTooltip ("Add the programs from a saved .slicelib file");
    close.setTooltip ("Back to the waveform");

    addSamples.onClick = [this] { chooseSamplesToAdd(); };
    duplicate.onClick = [this]
    {
        const int i = proc.duplicateProgram (proc.getCurrentProgramIndex());
        if (i < 0) status ("The library is full", true);
        else status ("Duplicated as program " + juce::String (i + 1));
    };
    rename.onClick = [this] { renameProgram (proc.getCurrentProgramIndex()); };
    remove.onClick = [this] { deleteProgram (proc.getCurrentProgramIndex()); };
    saveLib.onClick = [this] { saveLibrary(); };
    openLib.onClick = [this] { openLibrary(); };
    close.onClick = [this] { if (onClose) onClose(); };
    for (auto* b : { &addSamples, &duplicate, &rename, &remove, &saveLib, &openLib, &close }) addAndMakeVisible (b);

    list.setModel (this);
    list.setRowHeight (30);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    list.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, theme::outline);
    addAndMakeVisible (list);
    refresh();
}

void LibraryPanel::refresh()
{
    list.updateContent();
    const int cur = proc.getCurrentProgramIndex();
    if (list.getSelectedRow() != cur) list.selectRow (cur, true, true);
    duplicate.setEnabled (proc.getNumLibraryPrograms() < SliceLabProcessor::kMaxLibraryPrograms);
    list.repaint();
    repaint (titleArea);
}

void LibraryPanel::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    auto top = r.removeFromTop (34);
    close.setBounds (top.removeFromRight (70).reduced (0, 3));
    top.removeFromRight (16);
    for (auto* b : { &openLib, &saveLib })
    {
        b->setBounds (top.removeFromRight (110).reduced (0, 3));
        top.removeFromRight (6);
    }
    top.removeFromRight (10);
    for (auto* b : { &remove, &rename, &duplicate })
    {
        b->setBounds (top.removeFromRight (90).reduced (0, 3));
        top.removeFromRight (6);
    }
    top.removeFromRight (4);
    addSamples.setBounds (top.removeFromRight (140).reduced (0, 3));
    titleArea = top;

    r.removeFromTop (6);
    headArea = r.removeFromTop (22);
    list.setBounds (r);
}

LibraryPanel::Columns LibraryPanel::columnsFor (juce::Rectangle<int> row)
{
    Columns c;
    auto r = row.reduced (10, 0);
    c.num = r.removeFromLeft (40);
    c.length = r.removeFromRight (80);
    c.chops = r.removeFromRight (70);
    c.bpm = r.removeFromRight (80);
    c.key = r.removeFromRight (90);
    c.name = r;
    return c;
}

void LibraryPanel::paint (juce::Graphics& g)
{
    g.fillAll (theme::screen);

    const int n = proc.getNumLibraryPrograms();
    g.setColour (theme::text);
    g.setFont (theme::font (17.0f, true));
    g.drawText ("SAMPLE LIBRARY", titleArea.withWidth (170), juce::Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.5f));
    g.drawText (juce::String (n) + (n == 1 ? " program" : " programs"),
                titleArea.withTrimmedLeft (170), juce::Justification::centredLeft);

    // under the last program: how to add more
    const int hintY = list.getY() + n * list.getRowHeight() + 12;
    if (hintY + 20 < list.getBottom())
    {
        g.setFont (theme::font (13.5f));
        g.drawText ("Drop audio files here, or use + ADD SAMPLES to pick them from any folder or drive.",
                    list.getX() + 10, hintY, list.getWidth() - 20, 20, juce::Justification::centredLeft);
    }

    const auto c = columnsFor (headArea.withX (list.getX()).withWidth (list.getWidth()));
    g.setFont (theme::font (12.5f));
    g.drawText ("#", c.num, juce::Justification::centredLeft);
    g.drawText ("PROGRAM", c.name, juce::Justification::centredLeft);
    g.drawText ("KEY", c.key, juce::Justification::centredLeft);
    g.drawText ("BPM", c.bpm, juce::Justification::centredLeft);
    g.drawText ("CHOPS", c.chops, juce::Justification::centredLeft);
    g.drawText ("LENGTH", c.length, juce::Justification::centredLeft);
    g.setColour (theme::divider);
    g.drawHorizontalLine (headArea.getBottom() - 1, (float) list.getX(), (float) list.getRight());
}

int LibraryPanel::getNumRows()
{
    return proc.getNumLibraryPrograms();
}

void LibraryPanel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool)
{
    if (row < 0 || row >= proc.getNumLibraryPrograms()) return;
    const auto info = proc.getProgramInfo (row);
    const bool current = row == proc.getCurrentProgramIndex();
    const juce::Rectangle<int> area (0, 0, width, height);

    if (current)
    {
        g.setColour (theme::orange.withAlpha (0.16f));
        g.fillRect (area);
        g.setColour (theme::orange);
        g.fillRect (area.withWidth (3));
    }
    g.setColour (theme::divider);
    g.drawHorizontalLine (height - 1, 0.0f, (float) width);

    const auto c = columnsFor (area);
    const auto main = current ? theme::orange : theme::text;
    g.setFont (theme::font (14.5f, current));
    g.setColour (main);
    g.drawText (juce::String (row + 1).paddedLeft ('0', 2), c.num, juce::Justification::centredLeft);
    g.drawText (info.name, c.name.withTrimmedRight (8), juce::Justification::centredLeft, true);

    g.setFont (theme::font (14.0f));
    g.setColour (info.hasAudio ? theme::textSoft : theme::textDim);
    if (! info.hasAudio)
    {
        g.drawText ("empty", c.key, juce::Justification::centredLeft);
        return;
    }
    g.drawText (keyName (info.key), c.key, juce::Justification::centredLeft);
    g.drawText (info.bpm > 0.0 ? juce::String (info.bpm, std::abs (info.bpm - std::round (info.bpm)) < 0.05 ? 0 : 1)
                               : juce::String ("-"),
                c.bpm, juce::Justification::centredLeft);
    g.drawText (juce::String (info.chops), c.chops, juce::Justification::centredLeft);
    const int secs = (int) std::round (info.seconds);
    g.drawText (info.seconds < 10.0 ? juce::String (info.seconds, 1) + " s"
                                    : juce::String (secs / 60) + ":" + juce::String (secs % 60).paddedLeft ('0', 2),
                c.length, juce::Justification::centredLeft);
}

void LibraryPanel::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    proc.selectProgram (row);
}

void LibraryPanel::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    renameProgram (row);
}

void LibraryPanel::returnKeyPressed (int row)
{
    proc.selectProgram (row);
}

//==============================================================================
void LibraryPanel::chooseSamplesToAdd()
{
    auto start = lastFolder.isDirectory() ? lastFolder : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Add samples to the library", start, proc.getAudioWildcard());
    juce::Component::SafePointer<LibraryPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              juce::Array<juce::File> files;
                              for (const auto& f : fc.getResults())
                                  if (f.existsAsFile()) files.add (f);
                              if (! files.isEmpty()) safe->addFiles (files);
                          });
}

void LibraryPanel::addFiles (const juce::Array<juce::File>& files)
{
    if (files.isEmpty()) return;
    lastFolder = files.getFirst().getParentDirectory();
    juce::StringArray errors;
    juce::MouseCursor::showWaitCursor();
    const int added = proc.addProgramsFromFiles (files, errors);
    juce::MouseCursor::hideWaitCursor();

    if (added == 0)
        status (errors.isEmpty() ? "Nothing was added" : errors[0], true);
    else if (! errors.isEmpty())
        status ("Added " + juce::String (added) + " of " + juce::String (files.size()) + ": " + errors[0], true);
    else
        status (added == 1 ? "Added " + files.getFirst().getFileName() : "Added " + juce::String (added) + " samples");
    refresh();
}

void LibraryPanel::renameProgram (int index)
{
    if (index < 0 || index >= proc.getNumLibraryPrograms()) return;
    auto* w = new juce::AlertWindow ("Rename program", "New name for program " + juce::String (index + 1) + ":",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", proc.getProgramInfo (index).name);
    w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<LibraryPanel> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, index] (int result)
    {
        if (safe == nullptr || result != 1) return;
        safe->proc.renameProgram (index, w->getTextEditorContents ("name"));
        safe->refresh();
    }), true);
}

void LibraryPanel::deleteProgram (int index)
{
    if (index < 0 || index >= proc.getNumLibraryPrograms()) return;
    const auto name = proc.getProgramInfo (index).name;
    juce::Component::SafePointer<LibraryPanel> safe (this);
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle ("Delete program")
                                      .withMessage ("Delete program " + juce::String (index + 1) + " (" + name
                                                    + ") from the library? This can't be undone.")
                                      .withButton ("Delete")
                                      .withButton ("Cancel")
                                      .withAssociatedComponent (this),
                                  [safe, index, name] (int result)
                                  {
                                      if (safe == nullptr || result != 1 || index >= safe->proc.getNumLibraryPrograms()) return;
                                      safe->proc.deleteProgram (index);
                                      safe->status ("Deleted " + name);
                                      safe->refresh();
                                  });
}

void LibraryPanel::saveLibrary()
{
    auto start = lastFolder.isDirectory() ? lastFolder : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Save the sample library", start.getChildFile ("My library")
                                                       .withFileExtension (SliceLabProcessor::kLibraryFileExtension),
                                                   juce::String ("*") + SliceLabProcessor::kLibraryFileExtension);
    juce::Component::SafePointer<LibraryPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              auto f = fc.getResult();
                              if (f == juce::File()) return;
                              f = f.withFileExtension (SliceLabProcessor::kLibraryFileExtension);
                              juce::String error;
                              juce::MouseCursor::showWaitCursor();
                              const bool ok = safe->proc.saveLibraryToFile (f, error);
                              juce::MouseCursor::hideWaitCursor();
                              if (ok) { safe->lastFolder = f.getParentDirectory(); safe->status ("Saved " + f.getFileName()); }
                              else safe->status (error, true);
                          });
}

void LibraryPanel::openLibrary()
{
    auto start = lastFolder.isDirectory() ? lastFolder : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Open a sample library", start,
                                                   juce::String ("*") + SliceLabProcessor::kLibraryFileExtension);
    juce::Component::SafePointer<LibraryPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              const auto f = fc.getResult();
                              if (! f.existsAsFile()) return;
                              juce::String error;
                              juce::MouseCursor::showWaitCursor();
                              const int n = safe->proc.loadLibraryFromFile (f, error);
                              juce::MouseCursor::hideWaitCursor();
                              if (n > 0)
                              {
                                  safe->lastFolder = f.getParentDirectory();
                                  safe->status ("Added " + juce::String (n) + (n == 1 ? " program" : " programs") + " from "
                                                + f.getFileName() + (error.isNotEmpty() ? " (" + error + ")" : juce::String()),
                                                error.isNotEmpty());
                              }
                              else safe->status (error, true);
                              safe->refresh();
                          });
}
