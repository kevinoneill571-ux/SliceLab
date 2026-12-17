#include "PatternSlots.h"

PatternSlots::PatternSlots (SliceLabProcessor& p) : proc (p) {}

juce::Colour PatternSlots::partColour (seq::RowKind kind)
{
    switch (kind)
    {
        case seq::RowKind::drums: return juce::Colour (0xfff0997b);
        case seq::RowKind::chops: return juce::Colour (0xffafa9ec);
        case seq::RowKind::bass:  return juce::Colour (0xff5dcaa5);
        case seq::RowKind::track: return juce::Colour (0xffed93b1);
    }
    return theme::textDim;
}

namespace
{
    constexpr float slotGap = 4.0f;
    float arrowWidth (int height) { return juce::jmin (34.0f, juce::jmax (22.0f, (float) height * 0.7f)); }
}

juce::Rectangle<float> PatternSlots::arrowBounds (int direction) const
{
    const float w = arrowWidth (getHeight());
    return { direction < 0 ? 0.0f : (float) getWidth() - w, 0.0f, w, (float) getHeight() };
}

juce::Rectangle<float> PatternSlots::slotBounds (int slot) const
{
    const int i = slot - bank * numSlots;
    if (i < 0 || i >= numSlots) return {};
    const float left = arrowWidth (getHeight()) + slotGap;
    const float w = ((float) getWidth() - 2.0f * left - slotGap * (numSlots - 1)) / (float) numSlots;
    return { left + (float) i * (w + slotGap), 0.0f, w, (float) getHeight() };
}

int PatternSlots::slotAt (juce::Point<int> pt) const
{
    for (int i = bank * numSlots; i < (bank + 1) * numSlots; ++i)
        if (slotBounds (i).contains (pt.toFloat())) return i;
    return -1;
}

int PatternSlots::arrowAt (juce::Point<int> pt) const
{
    if (arrowBounds (-1).contains (pt.toFloat())) return -1;
    if (arrowBounds (1).contains (pt.toFloat())) return 1;
    return 0;
}

int PatternSlots::lastBank() const
{
    // the bank with the next new pattern (patternCount()), or the last pattern once a set is full
    return juce::jmin (proc.getSequencer().patternCount(), seq::kMaxPatterns - 1) / numSlots;
}

void PatternSlots::showBank (int b)
{
    b = juce::jlimit (0, lastBank(), b);
    if (b == bank) return;
    bank = b;
    repaint();
}

bool PatternSlots::usable (int slot) const
{
    // a pattern, or the next new one
    const int count = proc.getSequencer().patternCount();
    return slot >= 0 && slot <= count && slot < seq::kMaxPatterns;
}

juce::String PatternSlots::signature() const
{
    const auto& s = proc.getSequencer();
    juce::String sig;
    sig << proc.getSequencerVersion() << ':' << s.current.load() << ':' << (s.isRunning() ? 1 : 0) << ':' << s.patternCount();
    return sig;
}

void PatternSlots::tick()
{
    // another pattern on screen (from the Grid, a page's arrows, a new recording): show its bank
    if (const int current = proc.getSequencer().current.load(); current != followed)
    {
        followed = current;
        showBank (current / numSlots);
    }
    if (bank > lastBank()) showBank (lastBank());
    if (const auto sig = signature(); sig != lastSignature)
    {
        lastSignature = sig;
        repaint();
    }
}

void PatternSlots::paint (juce::Graphics& g)
{
    const auto& s = proc.getSequencer();
    const int current = s.current.load();
    const int count = s.patternCount();
    // the arrows: lit when there's a bank that way; the bank's range under them
    for (const int direction : { -1, 1 })
    {
        const auto r = arrowBounds (direction);
        const bool can = direction < 0 ? bank > 0 : bank < lastBank();
        g.setColour (theme::screen);
        g.fillRoundedRectangle (r, theme::corner (5.0f));
        g.setColour (theme::outline);
        g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (5.0f), 1.0f);
        g.setColour (can ? theme::text : theme::textDim.withAlpha (0.4f));
        auto top = r.withTrimmedBottom (r.getHeight() * 0.35f);
        juce::Path arrow;
        const auto c = top.getCentre();
        const float a = juce::jmin (top.getWidth(), top.getHeight()) * 0.22f;
        if (direction < 0) arrow.addTriangle (c.x + a * 0.6f, c.y - a, c.x + a * 0.6f, c.y + a, c.x - a * 0.7f, c.y);
        else               arrow.addTriangle (c.x - a * 0.6f, c.y - a, c.x - a * 0.6f, c.y + a, c.x + a * 0.7f, c.y);
        g.fillPath (arrow);
        g.setColour (theme::textDim);
        g.setFont (theme::font (10.0f));
        g.drawText (direction < 0 ? juce::String (bank * numSlots + 1) + "-" + juce::String ((bank + 1) * numSlots)
                                  : juce::String (bank + 1) + "/" + juce::String (lastBank() + 1),
                    r.withTrimmedTop (r.getHeight() * 0.6f), juce::Justification::centred);
    }
    for (int i = bank * numSlots; i < (bank + 1) * numSlots; ++i)
    {
        const auto r = slotBounds (i);
        if (! usable (i))
        {
            g.setColour (theme::outline.withAlpha (0.35f));
            g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (5.0f), 1.0f);
            continue;
        }
        const bool exists = i < count;
        const auto parts = exists ? seq::partsOf (s.patterns[(size_t) i]) : std::vector<seq::PatternPart> {};
        const bool has = ! parts.empty();
        const float radius = theme::corner (5.0f);

        g.setColour (has ? theme::control : theme::screen);
        g.fillRoundedRectangle (r, radius);
        // a stripe along the bottom for each part, in its colour
        if (has)
        {
            auto stripe = r.reduced (5.0f, 0.0f).removeFromBottom (5.0f).translated (0.0f, -5.0f);
            const float w = stripe.getWidth() / (float) parts.size();
            for (const auto& part : parts)
            {
                g.setColour (partColour (part.kind));
                g.fillRect (stripe.removeFromLeft (w).reduced (w > 6.0f ? 1.0f : 0.0f, 0.0f));
            }
        }
        if (exists && s.patternInSong (i))
        {
            g.setColour (theme::green);
            g.fillEllipse (r.getRight() - 11.0f, r.getY() + 5.0f, 6.0f, 6.0f);
        }
        const bool selected = i == current;
        g.setColour (selected ? theme::orange : theme::outline);
        g.drawRoundedRectangle (r.reduced (selected ? 1.0f : 0.5f), radius, selected ? 2.0f : 1.0f);
        g.setColour (selected ? theme::orange : has ? theme::text : theme::textDim);
        g.setFont (theme::font (15.0f, true));
        g.drawText (juce::String (i + 1), r.withTrimmedBottom (has ? 8.0f : 0.0f), juce::Justification::centred);
    }
}

void PatternSlots::mouseDown (const juce::MouseEvent& e)
{
    menuShown = false;
    if (const int direction = arrowAt (e.getPosition()); direction != 0)
    {
        pressed = -1;
        showBank (bank + direction);
        return;
    }
    pressed = slotAt (e.getPosition());
    if (pressed >= 0 && ! usable (pressed)) pressed = -1;
    if (pressed < 0) return;
    if (e.mods.isPopupMenu() || e.mods.isShiftDown())
    {
        menuShown = true;
        showMenu (pressed);
        return;
    }
    startTimer (500);   // held: the menu
}

void PatternSlots::mouseDrag (const juce::MouseEvent& e)
{
    if (e.getDistanceFromDragStart() > 10) stopTimer();
}

void PatternSlots::mouseUp (const juce::MouseEvent& e)
{
    stopTimer();
    const int slot = pressed;
    pressed = -1;
    if (menuShown || slot < 0 || e.getDistanceFromDragStart() > 10 || slotAt (e.getPosition()) != slot) return;
    openSlot (slot);
}

void PatternSlots::timerCallback()
{
    stopTimer();
    if (pressed < 0) return;
    menuShown = true;
    showMenu (pressed);
}

void PatternSlots::openSlot (int slot)
{
    if (! usable (slot)) return;
    if (slot == proc.getSequencer().patternCount())
        proc.editSequencer ([slot] (seq::Sequencer& s) { if (slot == s.patternCount()) s.claim (slot); }, false);   // the next new one
    if (slot != proc.getSequencer().current.load()) proc.openPattern (slot);
    showBank (slot / numSlots);
    repaint();
}

int PatternSlots::copyNow (int slot)
{
    int to = -1;
    proc.editSequencer ([slot, &to] (seq::Sequencer& s)
    {
        if (slot < 0 || slot >= s.patternCount()) return;
        to = s.emptyPatternSlot (-1, slot);
        if (to >= 0) { const auto copy = s.patterns[(size_t) slot]; s.claim (to) = copy; }
    });
    if (to >= 0)
    {
        proc.openPattern (to);
        showBank (to / numSlots);
        if (onStatus) onStatus ("Pattern " + juce::String (slot + 1) + " copied to pattern " + juce::String (to + 1), false);
    }
    else if (onStatus) onStatus ("No free pattern to copy into: this set has the most it can hold ("
                                 + juce::String (seq::kMaxPatterns) + "). Delete one first.", true);
    repaint();
    return to;
}

void PatternSlots::quantizeNow (int slot)
{
    const int division = proc.getSequencer().quantizeDivision.load();
    int moved = 0;
    proc.editSequencer ([&] (seq::Sequencer& s) { moved = s.quantizePattern (slot, division); });
    if (onStatus)
        onStatus (moved == 0 ? "Pattern " + juce::String (slot + 1) + " is already on the 1/" + juce::String (division) + " grid"
                             : "Pattern " + juce::String (slot + 1) + ": " + juce::String (moved) + (moved == 1 ? " hit" : " hits")
                                   + " snapped to 1/" + juce::String (division),
                  false);
    repaint();
}

void PatternSlots::deleteNow (int slot)
{
    proc.editSequencer ([slot] (seq::Sequencer& s) { if (slot >= 0 && slot < s.patternCount()) s.deletePattern (slot); });
    if (onStatus) onStatus ("Pattern " + juce::String (slot + 1) + " deleted", false);
    repaint();
}

void PatternSlots::askDelete (int slot)
{
    if (! proc.getSequencer().patternInSong (slot)) { deleteNow (slot); return; }
    juce::Component::SafePointer<PatternSlots> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete pattern " + juce::String (slot + 1) + "?",
                                        "The Grid's song uses this pattern. Deleting it also removes its blocks from the song.",
                                        "Delete", "Cancel", this,
                                        juce::ModalCallbackFunction::create ([safe, slot] (int r)
                                        {
                                            if (safe != nullptr && r == 1) safe->deleteNow (slot);
                                        }));
}

void PatternSlots::showMenu (int slot)
{
    const auto& s = proc.getSequencer();
    if (slot < 0 || slot >= s.patternCount()) return;
    const bool has = ! seq::partsOf (s.patterns[(size_t) slot]).empty();
    const int division = s.quantizeDivision.load();
    juce::PopupMenu m;
    m.addSectionHeader ("Pattern " + juce::String (slot + 1));
    m.addItem (1, "Copy to a free pattern", has);
    m.addItem (2, "Quantize to 1/" + juce::String (division), has);
    m.addItem (3, "Delete", has);
    const auto area = slotBounds (slot).toNearestInt();
    juce::Component::SafePointer<PatternSlots> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (localAreaToGlobal (area)),
                     [safe, slot] (int r)
                     {
                         if (safe == nullptr) return;
                         if (r == 1) safe->copyNow (slot);
                         else if (r == 2) safe->quantizeNow (slot);
                         else if (r == 3) safe->askDelete (slot);
                     });
}
