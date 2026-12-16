#pragma once

#include "PluginProcessor.h"
#include "Theme.h"

/** The Seq page's pattern slots (SliceLabHostOptions::seqPageWithPatterns): the 16 patterns in a
    row, in place of the Patterns page. A slot is filled when its pattern has steps, with a stripe in
    the colour of each part (drums, chops, bass, tracks); a dot marks one the Grid's song uses, and
    the pattern on screen is outlined. Tap a slot to show its pattern (an empty one starts blank).
    Hold one, or right-click or Shift-click it, for Copy, Quantize and Delete. */
class PatternSlots : public juce::Component,
                     private juce::Timer
{
public:
    explicit PatternSlots (SliceLabProcessor&);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    /** Call from the page's tick: repaints when the patterns or the one on screen change. */
    void tick();

    std::function<void (const juce::String&, bool)> onStatus;

    static constexpr int numSlots = 16;
    /** The colour a part of this kind has in the slots. */
    static juce::Colour partColour (seq::RowKind);

    // what the slot menu does (also for tests)
    void openSlot (int slot);
    /** Copies the pattern into the first free slot and shows the copy. Returns the slot, or -1. */
    int copyNow (int slot);
    void quantizeNow (int slot);
    void deleteNow (int slot);
    int slotAt (juce::Point<int>) const;
    juce::Rectangle<float> slotBounds (int slot) const;

private:
    void timerCallback() override;
    void showMenu (int slot);
    void askDelete (int slot);
    juce::String signature() const;

    SliceLabProcessor& proc;
    juce::String lastSignature;
    int pressed = -1;
    bool menuShown = false;
};
