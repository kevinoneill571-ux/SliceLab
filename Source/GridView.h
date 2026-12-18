#pragma once

#include "PluginProcessor.h"
#include "Theme.h"

/** The Grid page: the song. One row per instrument (the drums, the chops of the program on screen,
    the bass and each track), in the order they were made, with track 1 at the top. A row shows the
    pattern blocks it plays along a bar grid. Each row's drop-down picks one of that instrument's
    patterns; click an empty bar on the row to place it, drag blocks to move them. Drag across the
    bar numbers to set the loop range. A Drums or Bass row's "+" adds another row for it, so more
    than one of its patterns can play at once (Bass 2 plays on a second bass synth). */
class GridView : public juce::Component,
                 private juce::ScrollBar::Listener
{
public:
    explicit GridView (SliceLabProcessor&);
    ~GridView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void tick();
    void refresh();

    /** Double-clicking a block opens its pattern on the Sequencer page. */
    std::function<void (int pattern)> onOpenPattern;

    // for tests
    int numRows() const noexcept { return (int) rows.size(); }
    /** Brings a row fully into view (scrolling the rows if it's below or above what fits). */
    void showRow (int row);
    /** The rows wholly on screen now, first and last (for tests and the panel). */
    juce::Range<int> rowsOnScreen() const noexcept;
    juce::ScrollBar& getRowScrollBar() noexcept { return vscroll; }

    struct RowInfo { juce::String name, source; juce::Colour colour; };
    /** A Grid row's name, source and colour, as the Grid shows them (the Export panel uses them too). */
    static RowInfo infoFor (const SliceLabProcessor&, int row);

private:
    RowInfo infoFor (int row) const { return infoFor (proc, row); }
    /** Patterns with steps for this row's instrument. */
    std::vector<int> patternsFor (int row) const;

    class TrackRow : public juce::Component
    {
    public:
        TrackRow (GridView&, int row);
        ~TrackRow() override;
        void paint (juce::Graphics&) override;
        void resized() override;
        void update();
        GridView& owner;
        int row;
        juce::ComboBox pattern;
        juce::TextButton mute { "M" }, solo { "S" };
        juce::TextButton addRow { "+" }, removeRow { juce::String::fromUTF8 ("\xc3\x97") };   // Drums and Bass rows
    };

    class Canvas : public juce::Component
    {
    public:
        explicit Canvas (GridView& o) : owner (o) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        GridView& owner;
    };

    void rebuildRows();
    void layoutRows();
    void layoutRowColumn();
    void scrollBarMoved (juce::ScrollBar*, double) override;
    void updateScrollBar();
    void setHint (const juce::String&);
    void zoom (float factor);

    // geometry (canvas coordinates)
    float barX (double bar) const noexcept { return (float) ((bar - firstBar) * barWidth); }
    double barAt (float x) const noexcept { return firstBar + x / barWidth; }
    int rowAt (float y) const noexcept;
    float rowY (int row) const noexcept { return (float) (rulerHeight + row * rowHeight - firstRowPx); }
    /** Rows scroll under the fixed ruler (and the track column with them) when there are more than fit. */
    void scrollRowsTo (int px);
    int maxRowScroll() const noexcept;
    juce::Rectangle<int> rowsArea() const noexcept { return canvas.getLocalBounds().withTrimmedTop (rulerHeight); }

    // editing (message thread, through editSequencer)
    void place (int row, int bar);
    void moveSelected (int row, int toBar);
    void deleteSelected();
    void copySelected();
    void pasteAt (int row, int bar);
    void setLoop (int a, int b);
    void addRowUnder (int row);
    void removeAddedRow (int row);

    SliceLabProcessor& proc;
    std::unique_ptr<juce::LookAndFeel> comboLook;   // before the rows that use it
    juce::Component trackColumn;
    Canvas canvas { *this };
    juce::ScrollBar hscroll { false }, vscroll { true };
    std::vector<std::unique_ptr<TrackRow>> rows;
    std::vector<int> chosen;                  // pattern picked in each row's drop-down
    juce::TextButton loopBtn { "Loop" }, msBtn { "Mute / Solo" }, copyBtn { "Copy" },
                     pasteBtn { "Paste" }, deleteBtn { "Delete" }, zoomOut { juce::String::fromUTF8 ("Zoom \xe2\x88\x92") }, zoomIn { "Zoom +" };
    juce::Label hint, emptyNote;

    juce::Rectangle<int> columnHeader, softKeys;
    double firstBar = 0.0;                    // scroll position, in bars
    int firstRowPx = 0;                       // vertical scroll position, in pixels
    double barWidth = 64.0;                   // zoom, in pixels
    bool showMuteSolo = false, pasting = false;
    int selRow = -1, selBlock = -1;
    struct Clip { int row = -1, pattern = 0, bars = 1; } clip;
    int ghostBar = -1;
    // gestures
    enum class Drag { none, loop, move } drag = Drag::none;
    int loopAnchor = 0, dragOffset = 0;
    int lastVersion = -1, lastDataVersion = -1;
    double lastBeat = -2.0;

    static constexpr int rulerHeight = 28, rowHeight = 46, columnWidth = 250, msExtra = 48;
    friend class Canvas;
    friend class TrackRow;
};
