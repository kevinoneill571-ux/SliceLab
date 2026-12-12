#pragma once

#include "PluginProcessor.h"
#include "Theme.h"

/** The Patterns page: every pattern that has something in it, one row each. A row shows the
    pattern's length, whether the Grid's song uses it, its parts (drums, chops, bass, each track)
    with their lengths in bars and a strip of its steps. The x on a part deletes just that part;
    Delete clears the whole pattern; Quantize snaps its recorded hits to the Quantize grid for good.
    In each row's bottom right
    corner, play / pause and stop audition that pattern on its own (while Live isn't playing). Deleting a pattern the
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

    std::function<void (const juce::String&, bool)> onStatus;
    std::function<void (int, const seq::PatternPart&)> onOpenPart;

    // for tests
    int numRows() const noexcept { return (int) rows.size(); }
    void deletePatternNow (int pattern);
    void deletePartNow (int pattern, seq::RowKind, int trackUid);
    void quantizeNow (int pattern);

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
        int length = 16, stepSize = 2;
        bool recorded = false;   // has played hits to quantize
        bool inSong = false;
        int hoverCross = -1;
        juce::TextButton remove { "Delete" }, quantize { "Quantize" }, open { "Open" }, playPause, stop;
        /** Play / pause and stop show what this row's pattern is doing. */
        void refreshTransport();
        enum class Playing { no, playing, paused };
        Playing playing() const;
    };

    void openPattern (int pattern);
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
    double lastBpm = 0.0;
    int lastStep = -2, lastPaused = -2;
    bool lastRunning = false, lastHost = false;
};
