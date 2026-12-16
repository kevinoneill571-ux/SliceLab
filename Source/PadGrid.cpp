#include "PadGrid.h"
#include "Theme.h"

PadGrid::PadGrid (SliceLabProcessor& p) : proc (p)
{
    lowKey.setRange (0, 127, 1);
    lowKey.setDragScale (0.15);
    lowKey.setWheelStep (1.0);
    lowKey.textFromValue = [] (double v) { return juce::MidiMessage::getMidiNoteName ((int) v, true, true, 3); };
    lowKey.valueFromText = [] (const juce::String& t)
    {
        // accept a note number ("48") or a note name ("C2", "F#1")
        if (t.trim().containsOnly ("0123456789")) return t.getDoubleValue();
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        const auto s = t.trim().toUpperCase();
        for (int n = 11; n >= 0; --n)
            if (s.startsWith (names[n]) && (juce::String (names[n]).length() == 2 || ! s.substring (1).startsWith ("#")))
                return (double) ((s.substring (juce::String (names[n]).length()).getIntValue() + 2) * 12 + n);
        return 36.0;
    };
    lowKey.onChange = [this] { proc.setRootNote ((int) lowKey.getValue()); repaint(); };
    addAndMakeVisible (lowKey);

    makePill (learn, "Press, then hit the lowest pad or key on your MIDI controller: it becomes pad A01. "
                     "Typing keys don't count: they already play pads 1-16");
    learn.onClick = [this]
    {
        if (learn.getToggleState()) proc.startLowKeyLearn();
        else                        proc.cancelLowKeyLearn();
        learn.setButtonText (learn.getToggleState() ? "Press key" : "Learn");
        learnHintUntil = 0;
        repaint();
    };
    addAndMakeVisible (learn);

    padsCut.setChoices ({ "Off", "Same pad", "Any pad" });
    padsCut.setTooltip ("What a new hit stops. Any pad: whatever was playing, so one chop sounds at a time. "
                        "Same pad: that pad's last hit. Off: hits overlap. Slice to new track keeps it.");
    padsCut.onChange = [this] { proc.setEditorPadsCut ((slicelab::Track::PadsCut) (int) padsCut.getValue()); };
    addChildComponent (padsCut);

    // Bank A is shown whenever the plugin window opens
    setBank (0);
    resetCounts();
    refresh();
}

PadGrid::~PadGrid()
{
    releaseHeld();
    proc.cancelLowKeyLearn();
}

void PadGrid::setBank (int bank)
{
    proc.padBank = juce::jlimit (0, numBanks - 1, bank);
    bankFlash[(size_t) proc.padBank] = 0.0f;
    flash.fill (0.0f);
    repaint();
    if (bankBar != nullptr) bankBar->repaint();
}

void PadGrid::setBankBar (PadBankBar* bar)
{
    if (bar == bankBar) return;
    // the bar sits in the pad column, under the pads, so it comes and goes with them
    if (bankBar != nullptr) removeChildComponent (bankBar);
    bankBar = bar;
    if (bankBar != nullptr) addAndMakeVisible (bankBar);
    resized();
    repaint();
}

void PadGrid::showLearnNeedsMidi()
{
    learnHintUntil = juce::Time::getMillisecondCounter() + 3000;
    repaint();
}

void PadGrid::refresh()
{
    if (! lowKey.isDragging()) lowKey.setValue (proc.getRootNote());
    padsCut.setVisible (! isTrack());
    padsCut.setValue ((int) proc.getEditorPadsCut());
    repaint();
}

void PadGrid::resetCounts()
{
    // don't flash pads that this source played while we weren't looking
    for (int i = 0; i < SliceLabProcessor::kMaxSlices; ++i)
        lastCounts[(size_t) i] = proc.getTriggerCount (source, i);
}

void PadGrid::setSource (int s)
{
    if (s == source) return;
    releaseHeld();
    source = s;
    padsCut.setVisible (! isTrack());
    resetCounts();
    flash.fill (0.0f);
    bankFlash.fill (0.0f);
    repaint();
    if (bankBar != nullptr) bankBar->repaint();
}

bool PadGrid::padExists (int index) const
{
    if (isTrack()) return proc.getTrack (source).padHasChop (index);
    return source < 0 && index < (int) proc.getData().slices.size();
}

bool PadGrid::bankHasSamples (int bank) const
{
    for (int i = bank * 16; i < bank * 16 + 16; ++i)
        if (padExists (i)) return true;
    return false;
}

int PadGrid::selectedIndex() const
{
    return isTrack() ? proc.selectedTrackPad : proc.getSelectedSlice();
}

void PadGrid::releaseHeld()
{
    if (heldIndex >= 0) proc.uiNoteOff (heldSource, heldIndex);
    heldIndex = -1;
}

//==============================================================================
void PadGrid::resized()
{
    auto r = getLocalBounds().reduced (12, 10);
    tall = getHeight() > getWidth();
    // the touch layout (banks in a bar elsewhere) gives LOW KEY and LEARN a taller row and LEARN
    // more width
    const bool touch = bankBar != nullptr;
    const int keyRowH = touch ? 54 : 46, learnW = touch ? 96 : 66;
    const int keysH = 18 + keyRowH + 6 + 54 + 22;   // the last line names the track on the Tracks page

    if (tall)
    {
        // banks on top: title, two rows of four, then the key to the bank lights in one row
        // (unless they're in a bank bar elsewhere: then the pads have the room)
        if (bankBar != nullptr) bankArea = {};   // the bank bar has them, under the pads
        else
        {
            bankArea = r.removeFromTop (20 + 2 * 26 + 6 + 12 + 20);
            r.removeFromTop (12);
        }

        // under the pads: the PAD LIGHTS key and PADS CUT on the left, the keyboard on the right
        legendArea = r.removeFromBottom (juce::jmax (20 + 3 * 22 + 10 + 46, keysH));
        r.removeFromBottom (12);
        if (bankBar != nullptr)
        {
            // the bank bar: one row of A-H under the pads
            bankBar->setBounds (r.removeFromBottom (48));
            r.removeFromBottom (10);
        }
        auto left = legendArea.withWidth ((legendArea.getWidth() - 21) / 2);
        auto right = legendArea.withLeft (left.getRight() + 21);
        lightsArea = left.withHeight (20 + 3 * 22);
        padsCut.setBounds (left.withTrimmedTop (20 + 3 * 22 + 10).withHeight (46));
        const float divX = (float) left.getRight() + 10.5f;
        legendDivider = { divX, (float) legendArea.getY(), divX, (float) legendArea.getBottom() };
        keysTitleArea = right.removeFromTop (18);
        auto row = right.removeFromTop (keyRowH);
        learn.setBounds (row.removeFromRight (learnW).reduced (0, touch ? 3 : 6));
        row.removeFromRight (6);
        lowKey.setBounds (row);
        right.removeFromTop (6);
        keyboardHintArea = right;
    }
    else
    {
        if (bankBar != nullptr)
        {
            bankBar->setBounds (r.removeFromBottom (44));
            r.removeFromBottom (8);
        }
        bankArea = r.removeFromLeft (92);
        legendArea = r.removeFromRight (180);
        r.reduce (16, 0);

        // legend: PAD LIGHTS (20 + 3 x 22), divider, KEYBOARD title, LOW KEY + LEARN, hints
        lightsArea = legendArea.withHeight (20 + 3 * 22);
        auto lg = legendArea.withTrimmedTop (20 + 3 * 22 + 6);
        legendDivider = { (float) lg.getX(), (float) lg.getY(), (float) lg.getRight(), (float) lg.getY() };
        lg.removeFromTop (8);
        keysTitleArea = lg.removeFromTop (18);
        auto row = lg.removeFromTop (46);
        learn.setBounds (row.removeFromRight (66).reduced (0, 6));
        row.removeFromRight (6);
        lowKey.setBounds (row);
        lg.removeFromTop (6);
        keyboardHintArea = lg;

        // PADS CUT under the bank key (title 20, four rows of banks, 12, three key rows of 20)
        padsCut.setBounds (bankArea.getX(), bankArea.getY() + 20 + 4 * 32 + 12 + 3 * 20 + 14, bankArea.getWidth(), 46);
    }

    // square pads with a label under each, as large as fits
    cell = juce::jmin ((r.getWidth() - 3 * gapX) / 4, (r.getHeight() - 4 * labelH - 3 * gapY) / 4);
    cell = juce::jmax (24, cell);
    const int gridW = 4 * cell + 3 * gapX;
    const int gridH = 4 * (cell + labelH) + 3 * gapY;
    gridArea = r.withSizeKeepingCentre (gridW, gridH);
}

juce::Rectangle<int> PadGrid::bankBounds (int bank) const
{
    const auto banks = bankArea.withTrimmedTop (20);
    const int cols = tall ? 4 : 2;
    const int bw = (banks.getWidth() - 6 * (cols - 1)) / cols, bh = 26;
    return { banks.getX() + (bank % cols) * (bw + 6), banks.getY() + (bank / cols) * (bh + 6), bw, bh };
}

juce::Rectangle<int> PadGrid::padBounds (int pad) const
{
    const int col = pad % 4, rowFromBottom = pad / 4;
    return { gridArea.getX() + col * (cell + gapX),
             gridArea.getY() + (3 - rowFromBottom) * (cell + labelH + gapY),
             cell, cell };
}

int PadGrid::padAt (juce::Point<int> pt) const
{
    for (int pad = 0; pad < 16; ++pad)
        if (padBounds (pad).contains (pt)) return pad;
    return -1;
}

int PadGrid::bankAt (juce::Point<int> pt) const
{
    for (int b = 0; b < numBanks; ++b)
        if (bankBounds (b).contains (pt)) return b;
    return -1;
}

//==============================================================================
void PadGrid::paintBankButton (juce::Graphics& g, juce::Rectangle<float> r, int bank, bool showing, float hit, bool hasSamples)
{
    juce::Colour fill = theme::control, edge = theme::outline, text = theme::text;
    if (showing)
    {
        fill = theme::bankShow.withAlpha (0.14f);
        edge = theme::bankShow;
        text = theme::bankShow;
    }
    if (hit > 0.0f)
    {
        fill = fill.interpolatedWith (theme::bankHit, hit);
        edge = edge.interpolatedWith (theme::bankHit, hit);
        text = text.interpolatedWith (theme::bright, hit);
    }

    g.setColour (fill);
    g.fillRoundedRectangle (r, theme::corner (3.0f));
    g.setColour (edge);
    g.drawRoundedRectangle (r, theme::corner (3.0f), showing || hit > 0.0f ? 1.6f : 1.0f);
    g.setColour (text);
    g.setFont (theme::font (juce::jlimit (15.0f, 20.0f, r.getHeight() * 0.45f), true));
    g.drawText (juce::String::charToString ((juce::juce_wchar) ('A' + bank)), r, juce::Justification::centred);

    if (hasSamples)
    {
        g.setColour (theme::bright);
        g.fillEllipse (r.getRight() - 9.0f, r.getY() + 3.0f, 6.0f, 6.0f);
    }
}

void PadGrid::paintBanks (juce::Graphics& g)
{
    g.setFont (theme::font (12.0f));
    g.setColour (theme::textDim);
    g.drawText ("PAD BANK", bankArea.withHeight (16), juce::Justification::centredLeft);

    for (int b = 0; b < numBanks; ++b)
        paintBankButton (g, bankBounds (b).toFloat().reduced (0.5f), b, b == proc.padBank,
                         bankFlash[(size_t) b], bankHasSamples (b));

    // key to the bank lights
    auto key = bankArea.withTrimmedTop (bankBounds (numBanks - 1).getBottom() - bankArea.getY() + 12);
    int keyCol = 0;
    g.setFont (theme::font (13.0f));
    auto keyRow = [&] (const char* txt, auto drawMark)
    {
        // one row across when tall, otherwise one under another
        juce::Rectangle<int> row;
        if (tall) { const int w3 = key.getWidth() / 3; row = { key.getX() + keyCol++ * w3, key.getY(), w3, 20 }; }
        else      row = key.removeFromTop (20);
        drawMark (row.removeFromLeft (14).toFloat().withSizeKeepingCentre (10.0f, 10.0f));
        row.removeFromLeft (6);
        g.setColour (theme::textSoft);
        g.drawText (txt, row, juce::Justification::centredLeft);
    };
    keyRow ("Showing", [&] (juce::Rectangle<float> m) { g.setColour (theme::bankShow); g.drawRoundedRectangle (m, theme::corner (2.0f), 1.6f); });
    keyRow ("Key played it", [&] (juce::Rectangle<float> m) { g.setColour (theme::bankHit); g.fillRoundedRectangle (m, theme::corner (2.0f)); });
    keyRow ("Has samples", [&] (juce::Rectangle<float> m) { g.setColour (theme::bright); g.fillEllipse (m.withSizeKeepingCentre (6.0f, 6.0f)); });
}

void PadGrid::paintLegend (juce::Graphics& g)
{
    auto lg = lightsArea;
    g.setFont (theme::font (12.0f));
    g.setColour (theme::textDim);
    g.drawText ("PAD LIGHTS", lg.removeFromTop (20), juce::Justification::centredLeft);
    const std::pair<juce::Colour, const char*> keys[] = { { theme::ledHas, isTrack() ? "Has a chop" : "Has a slice" },
                                                          { theme::ledSel, "Selected" },
                                                          { theme::ledEmpty, "No sample assigned" } };
    g.setFont (theme::font (14.0f));
    for (const auto& [col, txt] : keys)
    {
        auto row = lg.removeFromTop (22);
        g.setColour (col);
        g.drawRoundedRectangle (row.removeFromLeft (14).withSizeKeepingCentre (12, 12).toFloat(), theme::corner (3.0f), 2.0f);
        row.removeFromLeft (8);
        g.setColour (theme::textSoft);
        g.drawText (txt, row, juce::Justification::centredLeft);
    }

    g.setColour (theme::divider);
    g.drawLine (legendDivider, 1.0f);
    g.setFont (theme::font (12.0f));
    g.setColour (theme::textDim);
    g.drawText ("KEYBOARD", keysTitleArea, juce::Justification::centredLeft);

    auto hint = keyboardHintArea;
    g.setFont (theme::font (13.0f));
    g.setColour (theme::textSoft);
    const auto root = proc.getRootNote();
    auto noteName = [] (int n) { return n <= 127 ? juce::MidiMessage::getMidiNoteName (n, true, true, 3) : juce::String ("-"); };
    auto lines = hint.removeFromTop (54);
    g.drawFittedText ("Keys 1-16: bank A (" + noteName (root) + "-" + noteName (root + 15) + ")\n"
                      "Keys 17-32: bank B, and so on",
                      lines.removeFromTop (36), juce::Justification::topLeft, 2);
    // while LEARN waits, a typing key gets a reminder that it listens for MIDI only
    const bool needsMidi = juce::Time::getMillisecondCounter() < learnHintUntil;
    if (needsMidi) g.setColour (theme::red);
    g.drawFittedText (needsMidi ? "Learn needs a MIDI pad, not typing keys" : "Press LEARN, then your lowest key",
                      lines, juce::Justification::topLeft, 1);

    if (isTrack())
    {
        const auto& t = proc.getTrack (source);
        hint.removeFromTop (4);
        g.setFont (theme::font (14.0f, true));
        g.setColour (theme::red);
        g.drawText ("TRACK " + juce::String (source + 1) + "  -  MIDI CH " + juce::String (t.midiChannel),
                    hint.removeFromTop (18), juce::Justification::centredLeft);
    }
}

void PadGrid::paint (juce::Graphics& g)
{
    const bool track = isTrack();
    const auto& slices = proc.getData().slices;
    const int selected = selectedIndex();

    if (bankBar == nullptr) paintBanks (g);

    for (int pad = 0; pad < 16; ++pad)
    {
        const int index = proc.padBank * 16 + pad;
        const bool exists = padExists (index);
        const auto r = padBounds (pad).toFloat();
        const float f = flash[(size_t) pad];
        const bool isSel = index == selected;

        juce::Colour led = isSel && (exists || track) ? theme::ledSel
                         : exists ? theme::ledHas.withMultipliedBrightness (0.85f)
                                  : theme::ledEmpty;
        if (exists && f > 0.0f) led = led.interpolatedWith (theme::ledHit, f);

        // glow around the lit edge
        if (exists)
            for (int k = 4; k >= 1; --k)
            {
                g.setColour (led.withAlpha (0.07f * (5 - k) * (0.6f + 0.4f * f)));
                g.drawRoundedRectangle (r.expanded ((float) k), theme::corner (7.0f + (float) k), 2.0f);
            }

        g.setColour (theme::padBody);
        g.fillRoundedRectangle (r, theme::corner (6.0f));
        g.setColour (exists || isSel ? led : led.withMultipliedAlpha (0.75f));
        g.drawRoundedRectangle (r.reduced (1.0f), theme::corner (6.0f), exists ? 2.2f : 1.6f);

        const auto inner = r.reduced (8.0f, 6.0f);
        const int note = proc.getRootNote() + index;
        g.setFont (theme::font (12.0f));
        g.setColour (theme::textDim);
        g.drawText (juce::String::formatted ("%c%02d", 'A' + proc.padBank, pad + 1), inner, juce::Justification::topLeft);
        g.drawText (note <= 127 ? juce::MidiMessage::getMidiNoteName (note, true, true, 3) : "-",
                    inner, juce::Justification::bottomRight);

        if (exists)
        {
            const bool rev = track ? proc.getTrack (source).pads[(size_t) index].reverse
                                   : slices[(size_t) index].reverse;
            if (rev) g.drawText ("REV", inner, juce::Justification::bottomLeft);

            if (track)
            {
                // which chop this pad plays
                g.setFont (theme::font (juce::jlimit (14.0f, 30.0f, r.getHeight() * 0.3f), true));
                g.setColour (isSel ? theme::ledSel : theme::text);
                g.drawText ("CHOP " + juce::String (proc.getTrack (source).padChop[(size_t) index] + 1),
                            r, juce::Justification::centred);
            }
        }
        else if (track)
        {
            g.setFont (theme::font (12.0f));
            g.setColour (theme::textDim.withAlpha (0.7f));
            g.drawText ("EMPTY", r, juce::Justification::centred);
        }

        g.setFont (theme::font (14.5f, true));
        g.setColour (exists ? theme::textSoft : theme::textDim);
        g.drawText ("PAD " + juce::String (pad + 1),
                    juce::Rectangle<float> (r.getX(), r.getBottom() + 1.0f, r.getWidth(), (float) labelH),
                    juce::Justification::centred);
    }

    paintLegend (g);
}

//==============================================================================
void PadGrid::mouseDown (const juce::MouseEvent& e)
{
    if (const int b = bankBar == nullptr ? bankAt (e.getPosition()) : -1; b >= 0)
    {
        setBank (b);
        return;
    }

    const int pad = padAt (e.getPosition());
    if (pad < 0) return;
    const int index = proc.padBank * 16 + pad;
    if (onPadPress && onPadPress (index))
    {
        flash[(size_t) pad] = 1.0f;
        repaint();
        return;
    }

    if (isTrack())
    {
        // empty pads can be selected too, so a chop can be put on them
        if (proc.selectedTrackPad != index)
        {
            proc.selectedTrackPad = index;
            if (onTrackPadSelected) onTrackPadSelected();
        }
        repaint();
    }
    else
    {
        if (! padExists (index)) return;
        proc.setSelectedSlice (index);
    }

    if (! padExists (index)) return;
    const auto r = padBounds (pad);
    const float vel = juce::jlimit (0.3f, 1.0f, 1.0f - (float) (e.y - r.getY()) / (float) r.getHeight() * 0.7f);
    releaseHeld();
    heldSource = source;
    heldIndex = index;
    proc.uiNoteOn (source, index, vel);
}

void PadGrid::mouseUp (const juce::MouseEvent&)
{
    releaseHeld();
}

void PadGrid::tick()
{
    bool needsRepaint = false;

    for (int index = 0; index < SliceLabProcessor::kMaxSlices; ++index)
    {
        const auto count = proc.getTriggerCount (source, index);
        if (count == lastCounts[(size_t) index]) continue;
        lastCounts[(size_t) index] = count;

        const int bank = index / 16;
        if (bank == proc.padBank) flash[(size_t) (index % 16)] = 1.0f;
        else                      bankFlash[(size_t) bank] = 1.0f;   // played in a bank that isn't shown
        needsRepaint = true;
    }

    for (auto& f : flash)
        if (f > 0.0f) { f = juce::jmax (0.0f, f - 0.08f); needsRepaint = true; }
    for (auto& f : bankFlash)
        if (f > 0.0f) { f = juce::jmax (0.0f, f - 0.035f); needsRepaint = true; }

    // the "needs MIDI" hint goes away by itself
    if (learnHintUntil != 0 && juce::Time::getMillisecondCounter() >= learnHintUntil)
    {
        learnHintUntil = 0;
        needsRepaint = true;
    }

    // LEARN turns itself off once a key has been pressed
    if (learn.getToggleState() && ! proc.isLearningLowKey())
    {
        learnHintUntil = 0;
        learn.setToggleState (false, juce::dontSendNotification);
        learn.setButtonText ("Learn");
        lowKey.setValue (proc.getRootNote());
        needsRepaint = true;
    }

    if (needsRepaint)
    {
        repaint();
        if (bankBar != nullptr) bankBar->repaint();
    }
}

//==============================================================================
PadBankBar::PadBankBar (PadGrid& g) : grid (g)
{
    setTooltip ("Pad bank: green is the bank shown, a white dot means it has samples, "
                "blue means a key just played a pad in it");
}

juce::Rectangle<int> PadBankBar::bankBounds (int bank) const
{
    const int gap = 6, n = PadGrid::numBanks;
    const int w = (getWidth() - gap * (n - 1)) / n;
    return { bank * (w + gap), 0, w, getHeight() };
}

void PadBankBar::paint (juce::Graphics& g)
{
    for (int b = 0; b < PadGrid::numBanks; ++b)
        PadGrid::paintBankButton (g, bankBounds (b).toFloat().reduced (0.5f), b, b == grid.getBank(),
                                  grid.getBankFlash (b), grid.bankHasSamples (b));
}

void PadBankBar::mouseDown (const juce::MouseEvent& e)
{
    for (int b = 0; b < PadGrid::numBanks; ++b)
        if (bankBounds (b).contains (e.getPosition())) { grid.setBank (b); return; }
}
