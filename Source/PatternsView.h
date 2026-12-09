#pragma once

#include "PluginProcessor.h"
#include "Theme.h"

/** The Patterns page: every pattern that has something in it, one row each. A row shows the
    pattern's length, whether the Grid's song uses it, its parts (drums, chops, bass, each track)
    with their hit counts and a strip of its steps. The x on a part deletes just that part;
    Delete clears the whole pattern; Open shows it on the Sequencer page. Deleting a pattern the
    song uses asks first, then removes its blocks from the song. */
class PatternsView : public juce::Component
{
public:
    explicit PatternsView (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;
    /** Call from the editor's timer: rebuilds the list when the patterns change. */
    void tick();
    void refresh();

    std::function<void (int pattern)> onOpenPattern;
    std::function<void (const juce::String&, bool)> onStatus;

    // for tests
    int numRows() const noexcept { return (int) rows.size(); }
    void deletePatternNow (int pattern);
    void deletePartNow (int pattern, seq::RowKind, int trackUid);

private:
    struct PartInfo
    {
        seq::PatternPart part;
        juce::String label;
        juce::Rectangle<int> chip, cross;
    };

    class Row : public juce::Component
    {
    public:
        Row (PatternsView&, int pattern);
        void paint (juce::Graphics&) override;
        void resized() override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;

        PatternsView& owner;
        int pattern;
        std::vector<PartInfo> parts;
        std::vector<bool> steps;
        int length = 16;
        bool inSong = false;
        int hoverCross = -1;
        juce::TextButton open { "Open" }, remove { "Delete" };
    };

    juce::String partName (const seq::PatternPart&) const;
    juce::String signature() const;
    void askDeletePattern (int pattern);

    SliceLabProcessor& proc;
    juce::Viewport viewport;
    juce::Component list;
    std::vector<std::unique_ptr<Row>> rows;
    juce::String lastSignature;
    int empty = 0;
    int lastCurrent = -1;
    bool lastRec = false;
};
