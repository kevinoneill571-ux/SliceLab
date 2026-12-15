#pragma once

#include "PluginProcessor.h"
#include "Widgets.h"

/** MPC-style pad section: bank buttons A-H on the left, a 4x4 grid of pads with lit edges
    (pad 1 bottom-left, as on the hardware) and, on the right, a key to the pad lights and the
    keyboard settings (LOW KEY / LEARN).
    Clicking a pad plays its slice while held and selects it; click higher for more velocity.

    Bank buttons: green = the bank shown, white dot = the bank has samples, blue = a key just played
    a pad in that (hidden) bank. Only clicking a bank button changes which bank is shown.

    The grid shows one "source": the sample editor's slices (kEditorSource) or a track's pads. */
class PadBankBar;

class PadGrid : public juce::Component
{
public:
    static constexpr int numBanks = 8;

    explicit PadGrid (SliceLabProcessor&);
    ~PadGrid() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    /** Call regularly (from the editor's timer) to animate pad and bank hits. */
    void tick();

    /** Shows this bank (0 = A). */
    void setBank (int bank);
    int getBank() const noexcept { return proc.padBank.load(); }

    /** kEditorSource for the sample editor, or a track index. */
    void setSource (int source);
    int getSource() const noexcept { return source; }

    /** Called when a track pad is clicked (tracks view). */
    std::function<void()> onTrackPadSelected;

    /** Called first when a pad is clicked; return true to use the click for something else
        (the Sampler uses it to drop slice marks while recording). */
    std::function<bool (int index)> onPadPress;

    /** Re-reads the low key (call when the processor's data changes). */
    void refresh();

    /** A typing key was pressed while LEARN waits: say for a few seconds that it needs MIDI. */
    void showLearnNeedsMidi();

    /** Shows the bank buttons in `bar` (in the toolbar, say) instead of above the pads, so the
        pads get their room; nullptr puts them back. */
    void setBankBar (PadBankBar* bar);

    bool bankHasSamples (int bank) const;
    /** How brightly bank's button shows a key played a pad in it (1 just now, fading to 0). */
    float getBankFlash (int bank) const { return bankFlash[(size_t) bank]; }

    /** Draws one bank button (also used by PadBankBar). */
    static void paintBankButton (juce::Graphics&, juce::Rectangle<float>, int bank, bool showing, float hit, bool hasSamples);

private:

    int padAt (juce::Point<int>) const;   // 0..15 or -1
    int bankAt (juce::Point<int>) const;  // 0..7 or -1
    juce::Rectangle<int> padBounds (int pad) const;
    juce::Rectangle<int> bankBounds (int bank) const;
    bool isTrack() const noexcept { return source >= 0 && source < proc.getNumTracks(); }
    bool padExists (int index) const;
    int  selectedIndex() const;
    void releaseHeld();
    void resetCounts();
    void paintBanks (juce::Graphics&);
    void paintLegend (juce::Graphics&);

    SliceLabProcessor& proc;
    DataField lowKey { "Low key" };
    DataField padsCut { "Pads cut" };   // the program's (shown when the grid shows the Edit page's program)
    juce::TextButton learn { "Learn" };

    juce::Rectangle<int> bankArea, gridArea, legendArea, keyboardHintArea;
    // the PAD LIGHTS key, the KEYBOARD title, and the line between them
    juce::Rectangle<int> lightsArea, keysTitleArea;
    juce::Line<float> legendDivider;
    /** Tall: banks above the pads and the keys below (the pads in a column at the right of the
        window). Otherwise banks on the left and the keys on the right. */
    bool tall = false;
    int cell = 60, gapX = 16, gapY = 4, labelH = 17;
    std::array<uint32_t, SliceLabProcessor::kMaxSlices> lastCounts {};
    std::array<float, 16> flash {};
    std::array<float, numBanks> bankFlash {};
    int source = SliceLabProcessor::kEditorSource;
    int heldSource = 0, heldIndex = -1;
    PadBankBar* bankBar = nullptr;   // set: the bank buttons are there, not here
    uint32_t learnHintUntil = 0;   // ms counter; the "needs MIDI" hint shows until then
};

/** The pad bank buttons A-H in one row, for a toolbar: they work as the ones above the pads do
    (PadGrid::setBankBar moves them here). Green = the bank shown, white dot = it has samples,
    blue = a key just played a pad in it. */
class PadBankBar : public juce::Component,
                   public juce::SettableTooltipClient
{
public:
    explicit PadBankBar (PadGrid&);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    juce::Rectangle<int> bankBounds (int bank) const;

private:
    PadGrid& grid;
};
