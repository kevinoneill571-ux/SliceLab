#pragma once

#include "BassView.h"   // ParamKnob, ParamToggle, ParamChoice
#include "PatternSlots.h"

/** Shared bits of the Drums and Sequencer pages. */
namespace seq_ui
{
    enum class EditMode { steps = 0, accent, prob, flam, repeat, rand, cutoff };

    int findDrumLane (const seq::Pattern&, int voice);   // -1 = none
    int findAccentLane (const seq::Pattern&);            // -1 = none
    /** "Kick", "Chop 3", "Drums 2 - A05" ... */
    juce::String laneName (const SliceLabProcessor&, const seq::Lane&);
    /** Pad names as on the pads: A01 .. H16. */
    juce::String padName (int pad);
    /** Note names as Live shows them (36 = C1). */
    juce::String noteName (int note);
}

/** Header strip of the Drums and Sequencer pages: the pattern (arrows, menu) and Play. */
class SeqTransport : public juce::Component
{
public:
    explicit SeqTransport (SliceLabProcessor&);
    void setShowPatternPlay (bool show);
    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();
    void tick();
    void stepPattern (int delta);
    /** The working pattern's menu: Save as a new pattern. */
    std::function<void()> onSaveWork;
    /** Tracks and Bass: the Overdub button (Shift+Rec), adding to the pattern you're on, and whether
        it's recording (the editor knows which kind of take is running). */
    std::function<void()> onOverdub;
    bool overdubLit = false;
    /** The touch layout (SliceBox): the Overdub button sits in `row` (the toolbar, beside Rec, Stop and
        Play), which places it; nullptr puts it back in this strip. It shows only while this strip does. */
    void moveOverdubTo (juce::Component* row);
    juce::Button& overdubButton() noexcept { return overdub; }
    void visibilityChanged() override { layout(); }
    std::function<void (const juce::String&, bool)> onStatus;
    /** The pattern bar's menu items (also for tests): Quantize the pattern on screen's recorded hits
        for good, Delete it (asking first when the Grid uses it), Duplicate it (Seq page). */
    void quantizeNow();
    void deleteNow();
    int duplicateNow();
    /** The patterns of the instrument the pattern on screen belongs to (Seq page), in order. */
    std::vector<int> samePatterns() const;
    /** "Drums Analog", "Bass", "Chops", a track's name, or empty for a pattern with no steps. */
    juce::String instrumentName (int pattern) const;

    /** The pattern menus' item ids. Opening a pattern is openPatternId + its index, so it must stay
        clear of the other items for every pattern a set can have (patterns 801 and 802 used to
        open Quantize and Delete). */
    static constexpr int quantizePatternId = 900, deletePatternId = 901, openPatternId = 10000;
    static_assert (openPatternId > deletePatternId && openPatternId + seq::kMaxPatterns < 0x7fffffff,
                   "pattern ids must not run into the menu's other items");

private:
    void showPatternMenu();
    void showWorkMenu();
    void askDelete();
    /** Quantize and Delete, at the end of both menus. */
    void addPatternItems (juce::PopupMenu&);
    bool handlePatternItem (int result);
    /** On the Drums, Bass and Tracks pages the strip shows the working pattern (and its menu) instead of the pattern arrows. */
    bool workMode() const noexcept;
    /** The Tracks or Bass page's working pattern (else the Drums page's), and what it was saved as or loaded from. */
    bool tracksWork() const noexcept { return proc.getSequencer().trackWorkMode.load(); }
    bool bassWork() const noexcept { return proc.getSequencer().bassWorkMode.load(); }
    bool drumsWork() const noexcept { return proc.getSequencer().drumWorkMode.load(); }
    /** Drums, Tracks and Bass: the working pattern stands for a real pattern (no saving), with arrows
        through that instrument's patterns and Start new pattern in its menu. */
    bool boundWork() const noexcept { return drumsWork() || tracksWork() || bassWork(); }
    bool showArrows() const noexcept { return ! workMode() || boundWork(); }
    /** The patterns holding this page's instrument (the selected track's pads, the bass, or the drums
        of the machine selected), in order. */
    void openOwn (int pattern);
    std::vector<int> ownPatterns() const;
    int workFrom() const noexcept;
    void layout();
    bool laidOutArrows = true, laidOutBound = false;
    SliceLabProcessor& proc;
    juce::TextButton prev { juce::String::fromUTF8 ("\xe2\x97\x80") }, next { juce::String::fromUTF8 ("\xe2\x96\xb6") },
                     patternBox, play { "Play" }, overdub { "Overdub" };
    bool lastRunning = false, lastHost = false;
    int lastRoute = 0;
    int lastCurrent = -1, lastDivision = 16, lastWorkFrom = -2;
    bool lastWork = false;
};

/** Swing (and whether it swings the 8ths or the 16ths), probability, flam, step size and pattern length. */
class GrooveControls : public juce::Component
{
public:
    explicit GrooveControls (SliceLabProcessor&, bool drumEditing = false);
    void resized() override;
    void refresh();

private:
    SliceLabProcessor& proc;
    DataField swing { "Swing" }, swingOn { "Swing on" }, prob { "Prob" }, flam { "Flam" }, stepSize { "Step size" }, length { "Length" };
};

/** Steps of one lane: a row of 16 for each page shown (pages are 16 steps; with several pages on, their
    rows stack). Click to edit in the chosen mode; in Steps mode drag across to paint several on or off. */
class StepCells : public juce::Component
{
public:
    explicit StepCells (SliceLabProcessor&);

    /** The lane's index in the pattern; when `create` is set it may add the lane (called under the lock). */
    std::function<int (seq::Pattern&, bool create)> laneOf;
    std::function<seq_ui::EditMode()> mode;
    std::vector<int> pages { 0 };   // the 16-step pages shown, in order, one row each
    bool showNumbers = false;
    bool drumEditing = false;
    std::function<void()> onNoPatternSlot;
    /** An edit had to start a new pattern (one instrument per pattern): from the one on screen to this one. */
    std::function<void (int from, int to)> onMovedPattern;
    /** Set (Bass page): edits go into this instrument's pattern, starting a new one if the pattern on
        screen belongs to another instrument. */
    std::optional<seq::Instrument> instrument;
    /** Bass page: a click on a note selects it (a second click removes it), a key played sets the
        selected note's pitch, and editing a recorded note puts it on the grid. */
    bool bassPage = false;
    /** Drums page: steps past the pattern's end show greyed out, and turning one on lengthens the
        pattern to reach it (repeating what it has: see seq::extendToStep). */
    bool extendsPattern = false;
    int getSelectedStep() const noexcept { return selectedStep; }
    void clearSelection() { if (selectedStep >= 0) { selectedStep = -1; repaint(); } }
    /** Bass page: a key was played; sets the selected note's pitch (false if no note is selected). */
    bool keyPitch (int note);
    std::function<void()> onSelectionChanged;
    int numCells() const noexcept { return 16 * juce::jmax (1, (int) pages.size()); }
    /** Edits one step in the chosen mode, as a click on it does (a pad in the Drums page's Step mode). */
    void toggleStep (int step) { edit (step, true); }
    /** Pad steps: the 16-step page the pads program, bracketed on screen (-1: none). */
    int padPage = -1;
    int stepOf (int cell) const noexcept { return pages[(size_t) juce::jlimit (0, (int) pages.size() - 1, cell / 16)] * 16 + cell % 16; }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void tick();

private:
    const seq::Lane* bassLane() const;
    void setBassNote (int step, int note);
    void setCutoffAt (const juce::MouseEvent&);
    int pitchStep = -1, pitchStart = 36;
    bool pitchMoved = false, wasSelected = false;
    int selectedStep = -1;
    void select (int step);
    int cellAt (juce::Point<int>) const;
    juce::Rectangle<float> cellBounds (int i) const;
    void edit (int step, bool first);
    bool prepareEdit (seq::Sequencer&, bool needsDrums);
    bool reportedFullBank = false;

    SliceLabProcessor& proc;
    bool paintValue = true;
    int lastCell = -1, lastShown = -2;
};

/** The touch layout's bar picker (SliceBox), the same on the Bass and Drums pages, whose step rows then show
    one bar of 16 steps at a time: ◀ [Bar 2 of 4] ▶ (tap the bar for a list of them) and Follow, which keeps
    the bar that's playing on show. One bar past the pattern's end is offered too: its steps are greyed, and
    turning one on lengthens the pattern to reach it. */
class BarPager : public juce::Component
{
public:
    BarPager();
    /** The bar on show (from 0), the pattern's bars, and whether its steps are 16ths (else the label gives steps). */
    void set (int bar, int patternBars, bool sixteenths);
    /** The bars offered: the pattern's, plus one past its end (16 at most). */
    int numBars() const noexcept { return bars; }
    int getBar() const noexcept { return shown; }
    bool follows() const noexcept { return follow.getToggleState(); }
    /** A bar picked (◀, ▶ or the list). */
    std::function<void (int bar)> onBar;
    /** Follow on, the sequencer playing step `playing` of a pattern `length` steps long: the bar to show
        (-1: stay). */
    int followBar (int playing, int length) const noexcept;
    void resized() override;

    juce::TextButton prev { juce::String::fromUTF8 ("\xe2\x97\x80") }, label, next { juce::String::fromUTF8 ("\xe2\x96\xb6") },
                     follow { "Follow" };

private:
    void pick (int bar);
    int shown = 0, bars = 1;
    bool sixteenths = true;
};

/** The Bass page's step row: the bass part of the pattern on screen, a row of 16 per page shown.
    A second way to write bass lines besides recording a take: click a step to add a note (it takes
    the pitch of the note before it), drag a note up or down or scroll on it to change its pitch, or
    select it and play a key. Length makes a note last 1, 2, 4, 8 or 16 steps; Prob makes it play by
    chance. Notes recorded off the grid show a dot; editing one puts it on the grid. */
class BassSteps : public juce::Component
{
public:
    explicit BassSteps (SliceLabProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();
    void refresh();
    std::function<void (const juce::String&, bool)> onStatus;
    /** The touch layout (SliceBox): one bar at a time, picked with the BarPager, as on the Drums page. */
    void setOneBar (bool on);
    bool isOneBar() const noexcept { return oneBar; }
    BarPager& getBarPager() noexcept { return barPager; }
    StepCells& getCells() noexcept { return cells; }
    void showBar (int bar);

private:
    static int bassLaneOf (seq::Pattern&, bool create);
    SliceLabProcessor& proc;
    int lastWorkFrom = -2;
    SegmentedControl editMode { { "Notes", "Length", "Prob" } };
    std::array<juce::TextButton, 4> pages;
    juce::TextButton clear { "Clear" };
    DataField length;   // no label: the row is tight, the value says "32 steps"
    StepCells cells;
    BarPager barPager;
    bool oneBar = false;
    void mouseDown (const juce::MouseEvent&) override { cells.clearSelection(); repaint (hintArea); }
    juce::Rectangle<int> titleArea, hintArea;
    int shownLength = -1, lastVersion = -1, lastCurrent = -1;
    uint32_t lastKeys = 0;
};

/** The Drums page: an analog-style drum machine (11 voices plus Accent), its FX bus and the
    step row for the voice selected. Fills the window; the pads on your controller play the voices. */
class DrumView : public juce::Component
{
public:
    explicit DrumView (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();
    void refresh();
    void selectColumn (int column);
    void mouseDown (const juce::MouseEvent&) override;

    //==============================================================================
    // For a hardware controller: it works on the selected voice, its knobs staying put from voice
    // to voice. Touch a voice's column to select it.

    /** The selected column: 0 Accent, 1-11 the voices (kick .. closed hat). */
    int getSelectedColumn() const noexcept { return selected; }
    /** The parameter of the selected voice's knob in a slot (of the machine in use): 0 Level,
        1 Tune, 2 Tone (Attack: the Hybrid kick), 3 Decay, 4 Snappy, Length or Volume (Accent).
        Empty where this voice has no such knob. */
    juce::String knobParamFor (int slot) const;
    static constexpr int numKnobSlots = 5;
    /** The selected voice's buttons: "mute", "solo", "alt" (its second sound: Tom/Conga ...) and
        "send" (to the FX bus). Pressing one switches it; false if this voice has none. */
    bool pressChannelButton (const juce::String& which);
    /** -1: this voice has no such button now; 0 off; 1 on. */
    int channelButtonState (const juce::String& which) const;
    /** Step mode: pads 1-16 program the selected voice's steps (see proc.drumStepMode) in the pad
        bar: pad bank A-H picks bars 1-8, movePadBar steps through all 16 (the panel's bank keys in
        Step mode), and picking a bar on screen makes it the pad bar. */
    void setStepMode (bool on);
    /** One pad in Step mode (as a pad press does). */
    void stepPad (int pad);
    int getPadBar() const noexcept { return padBar; }
    void movePadBar (int delta);
    /** How many bars the step rows show at once, stacked: 8 at half height (the plugin), or 1 (the touch
        layout, so each step is big enough for a finger, picked with a BarPager as on the Bass page). 4 is
        offered too. The page buttons pick which. */
    void setBarsPerView (int bars);
    int getBarsPerView() const noexcept { return barsPerView; }
    /** The bars on show: view 0 is bars 1-8 (bar 1 in the touch layout), view 1 the next ... */
    int getStepView() const noexcept { return stepView; }
    void showStepView (int view);
    BarPager& getBarPager() noexcept { return barPager; }
    bool isStepMode() const noexcept { return proc.drumStepMode.load(); }

    /** Shown in the header by the editor. */
    DataField channel { "Drum MIDI ch" };
    std::function<void (const juce::String&, bool)> onStatus;

private:
    struct Column
    {
        int voice = -1;   // -1 = Accent
        juce::TextButton name;
        std::vector<std::unique_ptr<ParamKnob>> knobs;    // the Analog machine's
        std::vector<std::unique_ptr<ParamKnob>> hKnobs;   // the Hybrid machine's (Accent: none, it shares)
        std::unique_ptr<ParamChoice> alt;
        std::unique_ptr<ParamToggle> send;
        juce::TextButton mute { "M" }, solo { "S" };
        juce::Rectangle<int> area;
        uint32_t lastHits = 0;
        int flash = 0;
    };
    struct Section { juce::Rectangle<int> area; juce::String title; };
    juce::Rectangle<int> addSection (juce::Rectangle<int> area, const juce::String& title);
    void toggleLaneFlag (int column, bool solo);
    /** Shows the knobs of the machine in use. */
    void showMachine (bool hybrid);
    int laneForColumn (seq::Pattern&, int column, bool create) const;

    SliceLabProcessor& proc;
    juce::AudioProcessorValueTreeState& s;
    std::vector<std::unique_ptr<Column>> cols;
    int selected = 1;

    ParamKnob wdAttack { s, "drum_wd_attack", "Attack" }, wdSustain { s, "drum_wd_sustain", "Sustain" },
              cutoff { s, "drum_flt_cutoff", "Cutoff" }, reso { s, "drum_flt_reso", "Reso" };
    ParamToggle fltOn { s, "drum_flt_on", "On" };
    ParamToggle fltAuto { s, "drum_flt_auto", "Auto" };
    float lastCutoff = -1.0f;   // to see the knob move (recording / ending automation)
    ParamChoice machine { s, "drum_hybrid", { "Analog", "Hybrid" } };
    ParamChoice midiMap { s, "drum_gm_midi_map", { "SliceLab MIDI", "GM MIDI" } };
    bool shownHybrid = false;
    ParamChoice fltType;
    GrooveControls groove;
    SegmentedControl editMode { { "Steps", "Accent", "Prob", "Flam", "Repeat", "Rand", "Cutoff" } };
    std::array<juce::TextButton, 4> pages;   // the views: 1-8, 9-16 (one bar a view: the BarPager instead)
    BarPager barPager;
    int barsPerView = 8, stepView = 0;
    int shownLength = -1;   // the pattern length the step view was last fitted to
    void refreshStepView();
    StepCells cells;
    juce::TextButton clearLane { "Clear" };
    juce::TextButton padSteps { "Pad steps" };
    int lastBank = -1;   // the pad bank Step mode last showed the steps of
    int padBar = 0;      // the bar Step mode's pads program
    void setPadBar (int bar);
    void markPadBar();   // bracket it on screen (in Step mode)
    juce::RangedAudioParameter* channelParam (const juce::String& which) const;

    std::vector<Section> sections;
    juce::Rectangle<int> stepTitleArea;
    int lastVersion = -1;
};

/** The Sequencer page: every lane of the pattern - drum voices, chops of the program on screen
    and pads of your tracks - on one grid. As a host's Seq page (showPatternSlots) it also has the
    pattern slots along its top, in place of the Patterns page, and selects a lane when you touch
    its name (touch it again for its menu): Pad steps then lets the pads program that lane. */
class SequencerView : public juce::Component
{
public:
    explicit SequencerView (SliceLabProcessor&);
    std::function<void (const juce::String&, bool)> onStatus;
    void reportMovedPattern (int from, int to);

    /** The Seq page: pattern slots on top, lanes selected by touch, and Pad steps. */
    void showPatternSlots (bool show);
    bool showsPatternSlots() const noexcept { return slots != nullptr; }
    PatternSlots* getPatternSlots() noexcept { return slots.get(); }
    /** The selected lane (Seq page), in the pattern on screen. */
    int getSelectedLane() const noexcept { return selectedLane; }
    void selectLane (int lane);
    /** Step mode (Seq page): pads 1-16 program the selected lane's steps in the pad bar: pad bank
        A-H picks bars 1-8, movePadBar steps through all 16; a pad past the pattern's end makes it
        longer. */
    void setStepMode (bool on);
    bool isStepMode() const noexcept { return proc.seqStepMode.load(); }
    /** One pad in Step mode (as a pad press does). */
    void stepPad (int pad);
    int getPadBar() const noexcept { return padBar; }
    void movePadBar (int delta);
    /** The bar the pads program (its 16 steps bracketed on the selected lane), brought into view.
        The pads also go with the screen: the bar a page button brings into view, or the first one
        on show when theirs is hidden, or after another pattern or a shorter one. */
    void setPadBar (int bar);

    void paint (juce::Graphics&) override;
    void resized() override;
    void tick();
    void refresh();

private:
    struct Row : public juce::Component
    {
        Row (SequencerView&, int lane);
        void resized() override;
        void paint (juce::Graphics&) override;
        SequencerView& owner;
        int lane;
        juce::TextButton name, mute { "M" }, solo { "S" };
        StepCells cells;
        DataField length;
    };

    void rebuildRows();
    void layoutRows();
    void showLaneMenu (int lane);
    /** Menu of sounds: drums, chops of the program on screen, pads of tracks. */
    void addSoundItems (juce::PopupMenu&);
    void applySound (int lane, int menuId);   // lane -1 = add a new lane

    SliceLabProcessor& proc;
    juce::Viewport viewport;
    juce::Component content;
    std::vector<std::unique_ptr<Row>> rows;
    juce::TextButton addLane { "+ Add lane" };
    std::unique_ptr<PatternSlots> slots;
    juce::TextButton padSteps { "Pad steps" };
    int padBar = 0;   // the bar Step mode's pads program
    bool padBarPastEnd = false;   // a bank key picked a bar past the pattern's end (a pad there makes it longer)
    void showPadBar();
    void markPadBar();
    int selectedLane = 0, lastBank = -1, laneSelectedIn = -1;   // the pattern the lane was selected in
    juce::Rectangle<int> slotArea;
    SegmentedControl editMode { { "Steps", "Accent", "Prob", "Flam", "Repeat", "Rand" } };
    std::array<juce::TextButton, 4> pages;
    GrooveControls groove;
    std::vector<int> shownPages { 0 };
    juce::Rectangle<int> gridHeader, bottomArea;
    /** Where the song is: the arrangement in a strip, the blocks of the pattern on screen lit,
        and a playhead while the song plays. */
    juce::Rectangle<int> songStrip;
    void paintSongStrip (juce::Graphics&);
    int lastVersion = -1, lastProgramSwitch = -1;
    double lastSongBeat = -2.0;

    static constexpr int rowHeight = 34, subRowHeight = 30, nameWidth = 190, msWidth = 64, lengthWidth = 76;
    friend struct Row;
};
