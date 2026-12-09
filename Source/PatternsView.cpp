#include "PatternsView.h"

namespace
{
    constexpr int kRowHeight = 74;
    constexpr int kHeaderHeight = 54;
}

//==============================================================================
PatternsView::PatternsView (SliceLabProcessor& p) : proc (p)
{
    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
}

juce::String PatternsView::partName (const seq::PatternPart& part) const
{
    switch (part.kind)
    {
        case seq::RowKind::drums: return "Drums";
        case seq::RowKind::bass:  return "Bass";
        case seq::RowKind::chops:
        {
            const auto n = proc.getProgramInfo (proc.getCurrentProgramIndex()).name;
            return (n.isNotEmpty() ? n : juce::String ("Chops")) + " (Edit page)";
        }
        case seq::RowKind::track:
        {
            const int t = proc.trackIndexForUid (part.trackUid);
            return t >= 0 ? proc.getTrack (t).name + " (Track " + juce::String (t + 1) + ")" : juce::String ("Removed track");
        }
    }
    return {};
}

juce::String PatternsView::signature() const
{
    // what the list shows: rebuilt only when this changes
    const auto& s = proc.getSequencer();
    juce::String sig;
    for (int i = 0; i < seq::kNumPatterns; ++i)
    {
        const auto& pat = s.patterns[(size_t) i];
        const auto parts = seq::partsOf (pat);
        if (parts.empty()) continue;
        sig << i << ':' << pat.length << (s.patternInSong (i) ? "g" : "") << '[';
        for (const auto& pt : parts) sig << (int) pt.kind << '.' << pt.trackUid << '.' << pt.hits << ',';
        for (bool b : seq::stepsWithHits (pat)) sig << (b ? '1' : '0');
        sig << ']';
    }
    for (int t = 0; t < proc.getNumTracks(); ++t) sig << '|' << proc.getTrack (t).name;
    return sig;
}

void PatternsView::refresh()
{
    lastSignature = signature();
    const auto& s = proc.getSequencer();
    rows.clear();
    empty = 0;
    for (int i = 0; i < seq::kNumPatterns; ++i)
    {
        const auto& pat = s.patterns[(size_t) i];
        const auto parts = seq::partsOf (pat);
        if (parts.empty()) { ++empty; continue; }
        auto row = std::make_unique<Row> (*this, i);
        for (const auto& pt : parts)
        {
            PartInfo info;
            info.part = pt;
            const bool notes = pt.kind == seq::RowKind::bass;
            info.label = partName (pt) + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (pt.hits)
                         + (notes ? (pt.hits == 1 ? " note" : " notes") : (pt.hits == 1 ? " hit" : " hits"));
            row->parts.push_back (info);
        }
        row->steps = seq::stepsWithHits (pat);
        row->length = juce::jlimit (1, seq::kMaxSteps, pat.length);
        row->inSong = s.patternInSong (i);
        list.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    lastCurrent = s.current.load();
    lastRec = s.recording.load();
    resized();
    repaint();
}

void PatternsView::tick()
{
    const auto& s = proc.getSequencer();
    if (signature() != lastSignature) { refresh(); return; }
    if (s.current.load() != lastCurrent || s.recording.load() != lastRec)
    {
        lastCurrent = s.current.load();
        lastRec = s.recording.load();
        for (auto& r : rows) r->repaint();
    }
}

void PatternsView::paint (juce::Graphics& g)
{
    g.fillAll (theme::screen);
    auto head = getLocalBounds().removeFromTop (kHeaderHeight).reduced (16, 10);
    g.setColour (theme::text);
    g.setFont (theme::font (20.0f, true));
    const int n = (int) rows.size();
    g.drawText (n == 0 ? juce::String ("No patterns recorded yet")
                       : juce::String (n) + (n == 1 ? " pattern" : " patterns") + " recorded",
                head, juce::Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f));
    g.drawText (juce::String (empty) + (empty == 1 ? " empty slot" : " empty slots"), head, juce::Justification::centredRight);

    if (n == 0)
    {
        g.setFont (theme::font (15.0f));
        g.drawFittedText ("Record one: on the Tracks, Drums or Sequencer page press Play, turn on Rec and play the pads.\n"
                          "Or click steps on the Drums and Sequencer pages.",
                          getLocalBounds().withTrimmedTop (kHeaderHeight).reduced (40), juce::Justification::centred, 3);
    }
}

void PatternsView::resized()
{
    viewport.setBounds (getLocalBounds().withTrimmedTop (kHeaderHeight));
    const int w = viewport.getWidth() - viewport.getScrollBarThickness();
    list.setSize (w, (int) rows.size() * kRowHeight);
    for (int i = 0; i < (int) rows.size(); ++i) rows[(size_t) i]->setBounds (0, i * kRowHeight, w, kRowHeight);
}

//==============================================================================
void PatternsView::deletePatternNow (int pattern)
{
    proc.editSequencer ([pattern] (seq::Sequencer& s) { s.deletePattern (pattern); });
    if (onStatus) onStatus ("Pattern " + juce::String (pattern + 1) + " deleted", false);
    refresh();
}

void PatternsView::deletePartNow (int pattern, seq::RowKind kind, int trackUid)
{
    const auto name = partName ({ kind, trackUid, 0 });
    proc.editSequencer ([=] (seq::Sequencer& s) { s.deletePart (pattern, kind, trackUid); });
    if (onStatus) onStatus (name + " deleted from pattern " + juce::String (pattern + 1), false);
    refresh();
}

void PatternsView::askDeletePattern (int pattern)
{
    if (! proc.getSequencer().patternInSong (pattern)) { deletePatternNow (pattern); return; }
    juce::Component::SafePointer<PatternsView> safe (this);
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete pattern " + juce::String (pattern + 1) + "?",
                                        "The Grid's song uses this pattern. Deleting it also removes its blocks from the song.",
                                        "Delete", "Cancel", this,
                                        juce::ModalCallbackFunction::create ([safe, pattern] (int r)
                                        {
                                            if (safe != nullptr && r == 1) safe->deletePatternNow (pattern);
                                        }));
}

//==============================================================================
PatternsView::Row::Row (PatternsView& o, int p) : owner (o), pattern (p)
{
    open.setTooltip ("Show this pattern on the Sequencer page");
    open.onClick = [this] { if (owner.onOpenPattern) owner.onOpenPattern (pattern); };
    remove.setTooltip ("Clear the whole pattern");
    remove.onClick = [this]
    {
        // the row goes away once deleted: call through the owner
        auto& view = owner;
        const int pat = pattern;
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PatternsView> (&view), pat]
                                         { if (safe != nullptr) safe->askDeletePattern (pat); });
    };
    addAndMakeVisible (open);
    addAndMakeVisible (remove);
}

void PatternsView::Row::resized()
{
    auto r = getLocalBounds().reduced (16, 0);
    auto buttons = r.removeFromRight (170).withSizeKeepingCentre (170, 32);
    remove.setBounds (buttons.removeFromRight (80));
    buttons.removeFromRight (10);
    open.setBounds (buttons.removeFromRight (80));

    // part chips, laid out left to right in the middle column
    r.removeFromLeft (140);
    r.removeFromRight (12);
    int x = r.getX(), y = 12;
    const auto font = theme::font (13.0f);
    for (auto& pi : parts)
    {
        const int w = juce::GlyphArrangement::getStringWidthInt (font, pi.label) + 34;
        if (x + w > r.getRight() && x > r.getX()) { x = r.getX(); y += 26; }
        pi.chip = { x, y, juce::jmin (w, r.getWidth()), 22 };
        pi.cross = pi.chip.withTrimmedLeft (pi.chip.getWidth() - 22);
        x += w + 8;
    }
}

void PatternsView::Row::paint (juce::Graphics& g)
{
    const auto& s = owner.proc.getSequencer();
    const bool current = s.current.load() == pattern;
    auto r = getLocalBounds();
    g.setColour (current ? theme::header : theme::screen);
    g.fillRect (r);
    g.setColour (theme::divider);
    g.fillRect (r.removeFromTop (1));

    auto left = getLocalBounds().reduced (16, 0).removeFromLeft (140);
    g.setColour (theme::text);
    g.setFont (theme::font (16.0f, true));
    const auto name = "Pattern " + juce::String (pattern + 1);
    g.drawText (name, left.withHeight (40).withY (8), juce::Justification::centredLeft);
    if (current && s.recording.load())
    {
        // just after the name
        const int x = left.getX() + juce::GlyphArrangement::getStringWidthInt (theme::font (16.0f, true), name) + 8;
        g.setColour (theme::red);
        g.setFont (theme::font (12.0f, true));
        g.drawText (juce::String::fromUTF8 ("\xe2\x97\x8f REC"), juce::Rectangle<int> (x, 8, left.getRight() - x, 40),
                    juce::Justification::centredLeft);
    }
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.0f));
    g.drawText (juce::String (length) + " steps" + (inSong ? juce::String::fromUTF8 (" \xc2\xb7 on the Grid") : juce::String()),
                left.withHeight (20).withY (40), juce::Justification::centredLeft);

    // parts
    g.setFont (theme::font (13.0f));
    for (int i = 0; i < (int) parts.size(); ++i)
    {
        const auto& pi = parts[(size_t) i];
        g.setColour (theme::control);
        g.fillRect (pi.chip);
        g.setColour (theme::outline);
        g.drawRect (pi.chip);
        g.setColour (theme::textSoft);
        g.drawText (pi.label, pi.chip.withTrimmedLeft (8).withTrimmedRight (22), juce::Justification::centredLeft, true);
        g.setColour (hoverCross == i ? theme::red : theme::textDim);
        g.drawText (juce::String::fromUTF8 ("\xc3\x97"), pi.cross, juce::Justification::centred);
    }

    // the step strip, under the parts
    if (! parts.empty())
    {
        const int top = parts.back().chip.getBottom() + 8;
        const int x0 = parts.front().chip.getX();
        const int cell = juce::jlimit (3, 10, (open.getX() - 24 - x0) / juce::jmax (1, length) - 2);
        if (top + cell <= getHeight())
            for (int i = 0; i < length && i < (int) steps.size(); ++i)
            {
                g.setColour (steps[(size_t) i] ? theme::wave : theme::control);
                g.fillRect (x0 + i * (cell + 2), top, cell, cell);
            }
    }
}

void PatternsView::Row::mouseMove (const juce::MouseEvent& e)
{
    int h = -1;
    for (int i = 0; i < (int) parts.size(); ++i) if (parts[(size_t) i].cross.contains (e.getPosition())) h = i;
    if (h != hoverCross) { hoverCross = h; repaint(); }
    setMouseCursor (h >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void PatternsView::Row::mouseExit (const juce::MouseEvent&)
{
    if (hoverCross >= 0) { hoverCross = -1; repaint(); }
}

void PatternsView::Row::mouseDown (const juce::MouseEvent& e)
{
    for (const auto& pi : parts)
        if (pi.cross.contains (e.getPosition()))
        {
            const auto part = pi.part;
            const int pat = pattern;
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PatternsView> (&owner), pat, part]
                                             { if (safe != nullptr) safe->deletePartNow (pat, part.kind, part.trackUid); });
            return;
        }
}
