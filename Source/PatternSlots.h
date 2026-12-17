#pragma once

#include "PluginProcessor.h"
#include "Theme.h"

/** The Seq page's pattern slots (SliceLabHostOptions::seqPageWithPatterns): the patterns in a row
    of 16, a bank at a time (1-16, 17-32 ...), in place of the Patterns page. The arrows at each end
    step through the banks; the last bank ends with the next new pattern, so there's always one to
    start. A slot is filled when its pattern has steps, with a stripe in the colour of each part
    (drums, chops, bass, tracks); a dot marks one the Grid's song uses, and the pattern on screen is
    outlined (the strip follows it to its bank). Tap a slot to show its pattern (an empty one starts
    blank). Hold one, or right-click or Shift-click it, for Copy, Quantize and Delete. */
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

    static constexpr int numSlots = 16;   // in a bank
    /** The bank on show: 0 = patterns 1-16, 1 = 17-32 ... */
    int getBank() const noexcept { return bank; }
    /** The last bank: the one with the last pattern, or the next new one. */
    int lastBank() const;
    void showBank (int);
    /** The colour a part of this kind has in the slots. */
    static juce::Colour partColour (seq::RowKind);

    // what the slot menu does (also for tests); a slot is a pattern's index (0 = pattern 1), in any bank
    /** Shows the pattern; the next new one (patternCount()) is added, empty. */
    void openSlot (int slot);
    /** Copies the pattern into the first free pattern (a new one if all are in use) and shows the
        copy, the strip going to its bank. Returns its index, or -1. */
    int copyNow (int slot);
    void quantizeNow (int slot);
    void deleteNow (int slot);
    /** The pattern index of the slot there (in the bank on show), or -1. */
    int slotAt (juce::Point<int>) const;
    /** Where the slot is, if it's in the bank on show (else empty). */
    juce::Rectangle<float> slotBounds (int slot) const;
    /** The arrows: -1 back a bank, +1 on a bank, 0 neither. */
    int arrowAt (juce::Point<int>) const;

private:
    void timerCallback() override;
    void showMenu (int slot);
    void askDelete (int slot);
    juce::String signature() const;

    SliceLabProcessor& proc;
    juce::Rectangle<float> arrowBounds (int direction) const;
    bool usable (int slot) const;
    juce::String lastSignature;
    int bank = 0, followed = -1;
    int pressed = -1;
    bool menuShown = false;
};
