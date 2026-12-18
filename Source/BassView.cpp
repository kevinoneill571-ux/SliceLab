#include "BassView.h"
#include "BassSynth.h"
#include "DrumView.h"   // StepCells, BassSteps

namespace
{
    juce::RangedAudioParameter& paramFor (juce::AudioProcessorValueTreeState& s, const juce::String& id)
    {
        auto* p = s.getParameter (id);
        jassert (p != nullptr);
        return *p;
    }

    juce::String noteName (int n) { return juce::MidiMessage::getMidiNoteName (juce::jlimit (0, 127, n), true, true, 3); }
}

//==============================================================================
ParamKnob::ParamKnob (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& l, Style st)
    : proc (static_cast<SliceLabProcessor&> (s.processor)), param (paramFor (s, id)),
      attachment (param, [this] (float v) { norm = param.convertTo0to1 (v); repaint(); }),
      label (l), style (st)
{
    const auto range = param.getNormalisableRange();
    bipolar = range.start < 0.0f && range.end > 0.0f;
    centreNorm = bipolar ? param.convertTo0to1 (0.0f) : 0.0f;
    setMouseCursor (style == Style::knob ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::LeftRightResizeCursor);
    attachment.sendInitialUpdate();
}

void ParamKnob::setNorm (float n, bool inGesture)
{
    n = juce::jlimit (0.0f, 1.0f, n);
    const float v = param.convertFrom0to1 (n);
    if (inGesture) attachment.setValueAsPartOfGesture (v);
    else { const SliceLabProcessor::HistoryEdit history (proc); attachment.setValueAsCompleteGesture (v); }
}

void ParamKnob::paint (juce::Graphics& g)
{
    const bool on = isEnabled();
    const float value = param.convertFrom0to1 (norm);
    const auto text = valueText ? valueText (value) : param.getCurrentValueAsText();
    auto r = getLocalBounds();

    if (style == Style::knob)
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (13.0f, true));
        g.drawFittedText (label.toUpperCase(), r.removeFromTop (16), juce::Justification::centred, 1, 0.7f);
        g.setColour (on ? theme::text : theme::textDim);
        g.setFont (theme::font (15.0f));
        g.drawFittedText (text, r.removeFromBottom (18), juce::Justification::centred, 1, 0.7f);

        const auto area = r.toFloat().reduced (2.0f);
        const float size = juce::jmin (area.getWidth(), area.getHeight(), 78.0f);
        const auto c = area.getCentre();
        const float rArc = size * 0.5f - 3.0f, rKnob = juce::jmax (4.0f, rArc - 7.0f);
        constexpr float maxAngle = juce::MathConstants<float>::pi * 0.75f;
        auto angleOf = [] (float n) { return -maxAngle + n * 2.0f * maxAngle; };
        const float angle = angleOf (norm), from = angleOf (centreNorm);

        juce::Path track;
        track.addCentredArc (c.x, c.y, rArc, rArc, 0.0f, -maxAngle, maxAngle, true);
        g.setColour (theme::divider);
        g.strokePath (track, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        if (std::abs (angle - from) > 0.01f)
        {
            juce::Path amount;
            amount.addCentredArc (c.x, c.y, rArc, rArc, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
            g.setColour (on ? arcColour : theme::textDim);
            g.strokePath (amount, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        if (modSwing > 0.0f)
        {
            // the LFO's reach (a thin ring outside the arc) and where it has the sound now (a dot)
            const float rMod = rArc + 4.5f;
            const float lo = juce::jlimit (0.0f, 1.0f, norm - modSwing), hi = juce::jlimit (0.0f, 1.0f, norm + modSwing);
            juce::Path reach;
            reach.addCentredArc (c.x, c.y, rMod, rMod, 0.0f, angleOf (lo), angleOf (hi), true);
            g.setColour (modColour.withAlpha (0.55f));
            g.strokePath (reach, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            const float a = angleOf (juce::jlimit (0.0f, 1.0f, norm + modOffset));
            g.setColour (modColour);
            g.fillEllipse (c.x + rMod * std::sin (a) - 3.0f, c.y - rMod * std::cos (a) - 3.0f, 6.0f, 6.0f);
        }
        g.setColour (theme::control);
        g.fillEllipse (c.x - rKnob, c.y - rKnob, rKnob * 2, rKnob * 2);
        g.setColour (isMouseOverOrDragging() && on ? theme::textDim : theme::outline);
        g.drawEllipse (c.x - rKnob, c.y - rKnob, rKnob * 2, rKnob * 2, 1.0f);
        const float pr = rKnob - 3.0f;
        g.setColour (on ? theme::bright : theme::textDim);
        g.drawLine (c.x, c.y, c.x + pr * std::sin (angle), c.y - pr * std::cos (angle), 2.5f);
        return;
    }

    // slider: label and value on top, the bar below
    auto top = r.removeFromTop (18);
    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f, true));
    g.drawText (label.toUpperCase(), top, juce::Justification::centredLeft);
    g.setColour (on ? theme::text : theme::textDim);
    g.setFont (theme::font (15.0f));
    g.drawText (text, top, juce::Justification::centredRight);

    auto bar = r.withSizeKeepingCentre (r.getWidth(), juce::jmin (r.getHeight(), 14)).toFloat();
    if (leftName.isNotEmpty())
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.0f, true));
        g.drawText (leftName.toUpperCase(), bar.removeFromLeft (40.0f), juce::Justification::centredLeft);
        g.drawText (rightName.toUpperCase(), bar.removeFromRight (40.0f), juce::Justification::centredRight);
    }
    g.setColour (theme::control);
    g.fillRoundedRectangle (bar, theme::corner (3.0f));
    g.setColour (theme::outline);
    g.drawRoundedRectangle (bar.reduced (0.5f), theme::corner (3.0f), 1.0f);
    const float x0 = bar.getX() + bar.getWidth() * centreNorm, x1 = bar.getX() + bar.getWidth() * norm;
    g.setColour (on ? arcColour : theme::textDim);
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmin (x0, x1), bar.getY() + 3, juce::jmax (x0, x1), bar.getBottom() - 3));
    if (bipolar)
    {
        g.setColour (theme::textDim);
        g.drawVerticalLine ((int) x0, bar.getY(), bar.getBottom());
    }
    if (modSwing > 0.0f)
    {
        const float lo = juce::jlimit (0.0f, 1.0f, norm - modSwing), hi = juce::jlimit (0.0f, 1.0f, norm + modSwing);
        const float y = bar.getBottom() + 3.0f;
        g.setColour (modColour.withAlpha (0.55f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (bar.getX() + bar.getWidth() * lo, y, bar.getX() + bar.getWidth() * hi, y + 2.0f));
        g.setColour (modColour);
        const float xm = bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, norm + modOffset);
        g.fillEllipse (xm - 3.0f, y - 2.0f, 6.0f, 6.0f);
    }
    g.setColour (theme::bright);
    g.fillRoundedRectangle (juce::Rectangle<float> (x1 - 3.0f, bar.getY() - 2.0f, 6.0f, bar.getHeight() + 4.0f), theme::corner (2.0f));
}

void ParamKnob::setModulation (float swing, float offset, juce::Colour colour)
{
    if (std::abs (swing - modSwing) < 0.001f && std::abs (offset - modOffset) < 0.002f && colour == modColour) return;
    modColour = colour;
    modSwing = swing;
    modOffset = offset;
    repaint();
}

void ParamKnob::mouseDown (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    if (e.mods.isPopupMenu())
    {
        if (onContextMenu) onContextMenu (*this);
        return;
    }
    dragStartNorm = norm;
    dragging = true;
    proc.beginHistoryEdit (param.getParameterID());
    attachment.beginGesture();
}

void ParamKnob::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging) return;
    const float fine = e.mods.isShiftDown() ? 0.2f : 1.0f;
    const float delta = style == Style::knob ? (float) -e.getDistanceFromDragStartY() / 220.0f
                                             : (float) e.getDistanceFromDragStartX() / (float) juce::jmax (60, getWidth());
    setNorm (dragStartNorm + delta * fine, true);
}

void ParamKnob::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    attachment.endGesture();
    proc.endHistoryEdit();
}

void ParamKnob::mouseDoubleClick (const juce::MouseEvent&)
{
    if (! isEnabled()) return;
    const SliceLabProcessor::HistoryEdit history (proc);
    attachment.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue()));
}

void ParamKnob::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! isEnabled()) return;
    const float d = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
    setNorm (norm + d * (e.mods.isShiftDown() ? 0.02f : 0.08f), false);
}

//==============================================================================
ParamToggle::ParamToggle (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& text)
    : juce::TextButton (text), proc (static_cast<SliceLabProcessor&> (s.processor)),
      attachment (paramFor (s, id), [this] (float v) { setToggleState (v >= 0.5f, juce::dontSendNotification); })
{
    setClickingTogglesState (true);
    onClick = [this]
    {
        const SliceLabProcessor::HistoryEdit history (proc);
        attachment.setValueAsCompleteGesture (getToggleState() ? 1.0f : 0.0f);
    };
    attachment.sendInitialUpdate();
}

//==============================================================================
ParamChoice::ParamChoice (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::StringArray& items)
    : SegmentedControl (items),
      attachment (paramFor (s, id), [this] (float v) { setSelected (juce::roundToInt (v)); })
{
    onChange = [this, &s] (int i)
    {
        const SliceLabProcessor::HistoryEdit history (static_cast<SliceLabProcessor&> (s.processor));
        attachment.setValueAsCompleteGesture ((float) i);
    };
    attachment.sendInitialUpdate();
}

//==============================================================================
MorphBar::MorphBar (juce::AudioProcessorValueTreeState& s)
    : proc (static_cast<SliceLabProcessor&> (s.processor)), param (paramFor (s, "bass_wave")),
      attachment (param, [this] (float v) { value = v; repaint(); })
{
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    attachment.sendInitialUpdate();
}

float MorphBar::valueAt (int x) const
{
    const float seg = (float) getWidth() / 4.0f;   // the four names sit in the middle of quarter-wide cells
    return juce::jlimit (0.0f, 3.0f, ((float) x - seg * 0.5f) / seg);
}

void MorphBar::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (theme::control);
    g.fillRoundedRectangle (r, theme::corner (3.0f));
    g.setColour (theme::outline);
    g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (3.0f), 1.0f);

    static const char* names[] { "Saw octave", "Saw", "Square", "Sine" };
    const float seg = r.getWidth() / 4.0f;
    const float x = seg * 0.5f + value * seg;
    // highlight from the nearest name to the position
    g.setColour (theme::red.withAlpha (0.35f));
    g.fillRoundedRectangle (juce::Rectangle<float> (x - seg * 0.5f, r.getY() + 2.0f, seg, r.getHeight() - 4.0f), theme::corner (3.0f));
    for (int i = 0; i < 4; ++i)
    {
        const float near = 1.0f - juce::jlimit (0.0f, 1.0f, std::abs (value - (float) i));
        g.setColour (theme::textDim.interpolatedWith (theme::bright, near));
        g.setFont (theme::font (15.0f, near > 0.5f));
        g.drawText (juce::String (names[i]).toUpperCase(), juce::Rectangle<float> (seg * (float) i, r.getY(), seg, r.getHeight()),
                    juce::Justification::centred);
    }
    g.setColour (theme::bright);
    g.fillRect (juce::Rectangle<float> (x - 1.0f, r.getY() + 2.0f, 2.0f, r.getHeight() - 4.0f));
    if (modSwing > 0.0f)
    {
        const float n = value / 3.0f;
        auto xAt = [&] (float v) { return seg * 0.5f + juce::jlimit (0.0f, 1.0f, v) * 3.0f * seg; };
        g.setColour (modColour.withAlpha (0.55f));
        g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xAt (n - modSwing), r.getBottom() - 4.0f, xAt (n + modSwing), r.getBottom() - 2.0f));
        g.setColour (modColour);
        g.fillRect (juce::Rectangle<float> (xAt (n + modOffset) - 1.0f, r.getY() + 2.0f, 2.0f, r.getHeight() - 4.0f));
    }
}

void MorphBar::setModulation (float swing, float offset, juce::Colour colour)
{
    if (std::abs (swing - modSwing) < 0.001f && std::abs (offset - modOffset) < 0.002f && colour == modColour) return;
    modColour = colour;
    modSwing = swing;
    modOffset = offset;
    repaint();
}

void MorphBar::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (onContextMenu) onContextMenu();
        return;
    }
    proc.beginHistoryEdit (param.getParameterID());
    attachment.beginGesture();
    attachment.setValueAsPartOfGesture (valueAt (e.x));
}

void MorphBar::mouseDrag (const juce::MouseEvent& e) { if (! e.mods.isPopupMenu()) attachment.setValueAsPartOfGesture (valueAt (e.x)); }
void MorphBar::mouseUp (const juce::MouseEvent& e)   { if (! e.mods.isPopupMenu()) { attachment.endGesture(); proc.endHistoryEdit(); } }

void MorphBar::mouseDoubleClick (const juce::MouseEvent&)
{
    const SliceLabProcessor::HistoryEdit history (proc);
    attachment.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue()));
}

void MorphBar::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    const float d = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
    const SliceLabProcessor::HistoryEdit history (proc);
    attachment.setValueAsCompleteGesture (juce::jlimit (0.0f, 3.0f, value + d * 0.25f));
}

//==============================================================================
OscDisplay::OscDisplay (SliceLabProcessor& p) : proc (p) {}

void OscDisplay::tick()
{
    auto& s = proc.apvts;
    const float h = s.getRawParameterValue ("bass_wave")->load() * 1.0f + s.getRawParameterValue ("bass_sub")->load() * 7.0f
                  + s.getRawParameterValue ("bass_fifth")->load() * 131.0f + s.getRawParameterValue ("bass_phase")->load() * 1009.0f;
    const int note = proc.getBassNote();
    if (! juce::exactlyEqual (h, lastHash) || note != lastNote)
    {
        lastHash = h;
        lastNote = note;
        repaint();
    }
}

void OscDisplay::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (theme::screen);
    g.fillRoundedRectangle (r, theme::corner (4.0f));
    g.setColour (theme::divider);
    g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (4.0f), 1.0f);
    g.drawHorizontalLine ((int) r.getCentreY(), r.getX() + 8, r.getRight() - 8);

    auto& s = proc.apvts;
    const float m = s.getRawParameterValue ("bass_wave")->load();
    const float sub = s.getRawParameterValue ("bass_sub")->load() / 100.0f;
    const float fifth = s.getRawParameterValue ("bass_fifth")->load() / 100.0f;
    const int phaseMode = juce::roundToInt (s.getRawParameterValue ("bass_phase")->load());
    const float start = phaseMode == 2 ? 0.5f : 0.0f;

    // two cycles of the main oscillator (one of the sub)
    const auto plot = r.reduced (14.0f, 22.0f);
    juce::Path path;
    const int n = juce::jmax (2, (int) plot.getWidth());
    const float norm = 1.0f / (1.0f + 0.5f * (sub + fifth));
    for (int i = 0; i < n; ++i)
    {
        const float t = 2.0f * (float) i / (float) (n - 1);   // 0..2 cycles
        const float ph = t + start;
        const float subPh = ph * 0.5f - std::floor (ph * 0.5f);
        float y = BassSynth::shapeAt (m, ph - std::floor (ph));
        y += sub * (subPh < 0.5f ? 1.0f : -1.0f);
        const float fph = ph * 1.4983f;
        y += fifth * 0.8f * BassSynth::shapeAt (m, fph - std::floor (fph));
        y = juce::jlimit (-1.2f, 1.2f, y * norm);
        const float px = plot.getX() + (float) i, py = plot.getCentreY() - y * plot.getHeight() * 0.42f;
        if (i == 0) path.startNewSubPath (px, py);
        else path.lineTo (px, py);
    }
    g.setColour (theme::wave.withAlpha (0.18f));
    g.strokePath (path, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (theme::wave);
    g.strokePath (path, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setFont (theme::font (14.0f, true));
    g.setColour (theme::textDim);
    g.drawText (BassSynth::waveName (m).toUpperCase(), r.reduced (10.0f, 4.0f).removeFromBottom (18.0f), juce::Justification::centredLeft);
    const int note = proc.getBassNote();
    g.setColour (note >= 0 ? theme::marker : theme::textDim);
    g.drawText (note >= 0 ? "PLAYING " + noteName (note) : juce::String ("PLAY YOUR PADS"),
                r.reduced (10.0f, 4.0f).removeFromBottom (18.0f), juce::Justification::centredRight);
}

//==============================================================================
BassPresetBar::BassPresetBar (SliceLabProcessor& p) : proc (p)
{
    prev.setTooltip ("Previous preset (Left arrow key)");
    next.setTooltip ("Next preset (Right arrow key)");
    prev.onClick = [this] { step (-1); };
    next.onClick = [this] { step (1); };
    nameBox.setTooltip ("Click for the preset list");
    nameBox.onClick = [this] { showMenu(); };
    save.setTooltip ("Save these bass settings as a preset of your own");
    load.setTooltip ("Open a bass preset file (.slbass)");
    save.onClick = [this] { savePreset(); };
    load.onClick = [this] { loadPreset(); };
    for (auto* b : { &prev, &next, &nameBox, &save, &load }) addAndMakeVisible (b);

    juce::StringArray chans { "Off" };
    for (int i = 1; i <= 16; ++i) chans.add (juce::String (i));
    channel.setChoices (chans);
    channel.setTooltip ("The bass always plays from this MIDI channel, on any page: put a MIDI track in Live\n"
                        "on this channel to play the bass while the pads play samples.\n"
                        "On the Bass page, every channel no track uses plays it too.\n"
                        "If a SliceLab track uses this channel, the track plays instead.");
    channel.onChange = [this] { const SliceLabProcessor::HistoryEdit history (proc); proc.bassChannel = juce::roundToInt (channel.getValue()); };
    addAndMakeVisible (channel);
    refresh();
}

void BassPresetBar::refresh()
{
    nameBox.setButtonText (proc.bassPresetName);
    channel.setValue (proc.bassChannel.load());
}

void BassPresetBar::paint (juce::Graphics& g)
{
    g.setColour (theme::textDim);
    g.setFont (theme::font (12.0f, true));
    g.drawText ("PRESET", nameBox.getBounds().translated (0, -nameBox.getHeight()).withHeight (nameBox.getY()),
                juce::Justification::bottomLeft);
}

void BassPresetBar::resized()
{
    auto r = getLocalBounds();
    channel.setBounds (r.removeFromRight (110));
    r.removeFromRight (12);
    load.setBounds (r.removeFromRight (64).reduced (0, 6));
    r.removeFromRight (6);
    save.setBounds (r.removeFromRight (64).reduced (0, 6));
    r.removeFromRight (12);
    prev.setBounds (r.removeFromLeft (34).reduced (0, 6));
    r.removeFromLeft (4);
    auto nb = r.removeFromLeft (juce::jmin (300, r.getWidth() - 38));
    nameBox.setBounds (nb.reduced (0, 6));
    r.removeFromLeft (4);
    next.setBounds (r.removeFromLeft (34).reduced (0, 6));
}

void BassPresetBar::applyEntry (const bass_presets::Entry& e)
{
    const SliceLabProcessor::HistoryEdit history (proc);
    if (bass_presets::apply (proc.apvts, e))
    {
        proc.bassPresetName = e.name;
        refresh();
        status ("Bass preset: " + e.name);
    }
    else status ("Couldn't load " + e.name, true);
}

void BassPresetBar::step (int delta)
{
    const auto all = bass_presets::list();
    if (all.isEmpty()) return;
    int idx = -1;
    for (int i = 0; i < all.size(); ++i)
        if (all[i].name == proc.bassPresetName) { idx = i; break; }
    idx = idx < 0 ? 0 : (idx + delta + all.size()) % all.size();
    applyEntry (all[idx]);
}

void BassPresetBar::showMenu()
{
    const auto all = bass_presets::list();
    juce::PopupMenu m;
    m.addSectionHeader ("Factory");
    bool userHeader = false;
    for (int i = 0; i < all.size(); ++i)
    {
        if (! all[i].factory && ! userHeader)
        {
            m.addSectionHeader ("Yours");
            userHeader = true;
        }
        m.addItem (i + 1, all[i].name, true, all[i].name == proc.bassPresetName);
    }
    m.addSeparator();
    m.addItem (1000, "Show your presets folder");

    juce::Component::SafePointer<BassPresetBar> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&nameBox), [safe, all] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        if (r == 1000)
        {
            const auto folder = bass_presets::userFolder();
            folder.createDirectory();
            folder.revealToUser();
            return;
        }
        if (r - 1 < all.size()) safe->applyEntry (all[r - 1]);
    });
}

void BassPresetBar::savePreset()
{
    auto* w = new juce::AlertWindow ("Save bass preset", "Name for this preset:", juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", proc.bassPresetName);
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<BassPresetBar> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1) return;
        const auto name = w->getTextEditorContents ("name").trim();
        if (name.isEmpty()) { safe->status ("Give the preset a name", true); return; }
        const auto file = bass_presets::saveUser (safe->proc.apvts, name);
        if (file == juce::File()) { safe->status ("Couldn't save the preset", true); return; }
        const auto settingsLock = safe->proc.lockSettings();
        safe->proc.bassPresetName = file.getFileNameWithoutExtension();
        safe->refresh();
        safe->status ("Saved bass preset " + safe->proc.bassPresetName);
    }), true);
}

void BassPresetBar::loadPreset()
{
    const auto folder = bass_presets::userFolder();
    chooser = std::make_unique<juce::FileChooser> ("Open a bass preset",
                                                   folder.isDirectory() ? folder : juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.slbass");
    juce::Component::SafePointer<BassPresetBar> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              const auto f = fc.getResult();
                              if (! f.existsAsFile()) return;
                              const SliceLabProcessor::HistoryEdit history (safe->proc);
                              const auto name = bass_presets::loadFile (safe->proc.apvts, f);
                              if (name.isEmpty()) { safe->status ("That isn't a SliceLab bass preset", true); return; }
                              safe->proc.bassPresetName = name;
                              safe->refresh();
                              safe->status ("Bass preset: " + name);
                          });
}

//==============================================================================
BassView::BassView (SliceLabProcessor& p)
    : presetBar (p), proc (p), s (p.apvts), display (p), morph (p.apvts),
      startPhase (p.apvts, "bass_phase", { "Free", juce::String::fromUTF8 ("0\xc2\xb0"), juce::String::fromUTF8 ("180\xc2\xb0") }),
      driveType (p.apvts, "bass_driveType", { "Overdrive", "Clip" })
{
    presetBar.onStatus = [this] (const juce::String& t, bool e) { if (onStatus) onStatus (t, e); };
    steps = std::make_unique<BassSteps> (p);
    steps->onStatus = [this] (const juce::String& t, bool e) { if (onStatus) onStatus (t, e); };
    addAndMakeVisible (*steps);

    bend.valueText = [] (float v) { return juce::String::fromUTF8 ("\xc2\xb1") + juce::String (juce::roundToInt (v)) + " st"; };
    attack.leftName = "Soft";
    attack.rightName = "Hard";
    ampDecay.valueText = [] (float v) { return v >= 99.9f ? juce::String ("Hold") : juce::String (juce::roundToInt (v)) + "%"; };

    // tooltips: what each control does
    velAmp.setTooltip ("How much velocity changes the volume");
    velFilter.setTooltip ("How much velocity changes the filter envelope");
    velBoost.setTooltip ("How much velocity changes the boost");
    bend.setTooltip ("Pitch bend range, in semitones up or down");
    octave.setTooltip ("Moves everything you play down or up, up to 4 octaves each way.\n"
                       "Patterns keep the pitch you recorded them at: turning it later moves only what you play.\n"
                       "Your computer keyboard's A key plays C3 in Live: -2 octaves makes it C1, deep in the bass.");
    glide.setTooltip ("Time to slide from one note's pitch to the next");
    startPhase.setTooltip ("Where the waveform starts when a note is triggered");
    morph.setTooltip ("Drag across to morph the waveform: Saw octave, Saw, Square, Sine");
    sub.setTooltip ("Square wave one octave down");
    fifth.setTooltip ("A second oscillator a fifth up");
    boost.setTooltip ("Boosts the oscillator around a frequency that follows the note");
    boostFreq.setTooltip ("Where the boost sits, as a multiple of the note's pitch");
    boostEnvGain.setTooltip ("How much the envelope (filter decay) shapes the boost amount (Off = steady)");
    boostEnvFreq.setTooltip ("How much the envelope sweeps the boost frequency");
    cutoff.setTooltip ("Low-pass filter cutoff (24 dB)");
    filterEnv.setTooltip ("Envelope on the cutoff: up (+) or down (-), over the filter decay time");
    hp.setTooltip ("High-pass filter cutoff");
    attack.setTooltip ("Left: softer, slower fade-in. Right: a harder, punchier start");
    ampDecay.setTooltip ("How long the note takes to fade out while held. 100% holds it");
    filterDecay.setTooltip ("Length of the filter, boost and pitch envelope");
    pitchMod.setTooltip ("Pitch drop at the start of each note (up to 2 octaves), over the filter decay");
    retrig.setTooltip ("On: every note restarts the envelopes. Off: overlapping notes slide without restarting");
    driveType.setTooltip ("Overdrive (smooth) or Clip (hard)");
    synthFx.setTooltip ("Switch between the synth controls and the effects");

    for (auto* c : std::initializer_list<juce::Component*> { &velAmp, &velFilter, &velBoost, &octave, &bend, &glide, &level, &display, &morph,
                                                             &startPhase, &sub, &fifth, &boost, &boostFreq, &boostEnvGain, &boostEnvFreq,
                                                             &cutoff, &reso, &filterEnv, &hp, &driveType, &drive,
                                                             &attack, &ampDecay, &filterDecay, &pitchMod, &retrig })
    {
        synthItems.push_back (c);
        addChildComponent (c);
    }
    for (auto* c : std::initializer_list<juce::Component*> { &chorusOn2, &delayOn2, &compOn2, &hypeOn2, &chorusRate, &chorusDepth,
                                                             &chorusMix, &delaySync, &delayTime, &delayNote, &delayRatio, &delayHpf,
                                                             &delayFeedback, &delayDamp, &delayReso, &delayResoFreq, &delayWidth,
                                                             &delayMix, &compThresh, &compRatio, &compKnee, &compAttack, &compRelease,
                                                             &compOutput, &compMix, &hypeHigh, &hypeLow })
    {
        fxItems.push_back (c);
        addChildComponent (c);
    }
    delayNote.valueText = [] (float v) { return BassSynth::delayNoteNames()[juce::roundToInt (v)]; };
    chorusMix.setTooltip ("Wet / dry. Negative values flip the wet signal");
    delayRatio.setTooltip ("Shortens the left or right delay time, for offset, panned echoes");
    delaySync.setTooltip ("On: delay time in note lengths at Live's tempo. Off: in milliseconds");
    compKnee.setTooltip ("Low = soft knee, high = hard knee");

    for (auto* b : { &chorusOn, &delayOn, &compOn, &hypeOn })
    {
        b->setTooltip ("Turn the " + b->getButtonText().toLowerCase() + " on or off");
        addAndMakeVisible (b);
    }

    for (int i = 0; i < 8; ++i)
    {
        auto& b = bankButtons[(size_t) i];
        b.setButtonText (juce::String::charToString ((juce::juce_wchar) ('A' + i)));
        b.getProperties().set ("redToggle", true);
        b.setTooltip ("Pad bank " + b.getButtonText() + ": which 16 notes your controller's pads play");
        b.onClick = [this, i] { proc.padBank = i; refresh(); };
        addAndMakeVisible (b);
    }

    synthFx.onChange = [this] (int i) { showFx (i == 1); };
    addAndMakeVisible (synthFx);

    // LFOs: the panels sit beside both views; any knob they can move takes a right-click menu
    for (int lfo = 0; lfo < BassSynth::numLfos; ++lfo)
    {
        auto& panel = *lfoPanels[(size_t) lfo];
        addAndMakeVisible (panel);
        panel.mapButton.onClick = [this, lfo] { setMapping (isMapping() && mapOverlay.lfo == lfo ? -1 : lfo); };
        panel.onRemove = [this, lfo] (int slot)
        {
            const auto& t = BassSynth::lfoTargets();
            const int idx = juce::roundToInt (s.getRawParameterValue (BassSynth::lfoSlotTargetId (lfo, slot))->load());
            if (idx > 0 && idx <= (int) t.size()) unmapLfo (lfo, t[(size_t) idx - 1].id);
        };
    }
    for (auto* list : { &synthItems, &fxItems })
        for (auto* c : *list)
            if (auto* k = dynamic_cast<ParamKnob*> (c); k != nullptr && BassSynth::lfoTargetIndex (k->getParamId()) > 0)
            {
                mappables.push_back ({ k, k->getParamId() });
                k->onContextMenu = [this] (ParamKnob& knob) { showLfoMenu (knob.getParamId(), knob); };
            }
    mappables.push_back ({ &morph, "bass_wave" });
    morph.onContextMenu = [this] { showLfoMenu ("bass_wave", morph); };

    addChildComponent (mapOverlay);
    mapOverlay.onPick = [this] (const juce::String& id)
    {
        const int lfo = mapOverlay.lfo;
        if (slotFor (lfo, id) >= 0) status ("LFO " + juce::String (lfo + 1) + " already moves that", false);
        else mapToLfo (lfo, id);
        setMapping (-1);
    };
    mapOverlay.onCancel = [this] { setMapping (-1); };

    showFx (false);
}

int BassView::slotFor (int lfo, const juce::String& paramId) const
{
    const int idx = BassSynth::lfoTargetIndex (paramId);
    if (idx <= 0 || lfo < 0 || lfo >= BassSynth::numLfos) return -1;
    for (int i = 0; i < BassSynth::lfoSlots; ++i)
        if (juce::roundToInt (s.getRawParameterValue (BassSynth::lfoSlotTargetId (lfo, i))->load()) == idx) return i;
    return -1;
}

bool BassView::mapToLfo (int lfo, const juce::String& paramId)
{
    const int idx = BassSynth::lfoTargetIndex (paramId);
    if (idx <= 0 || lfo < 0 || lfo >= BassSynth::numLfos) return false;
    if (slotFor (lfo, paramId) >= 0) return true;
    const juce::String name = "LFO " + juce::String (lfo + 1);
    int free = -1;
    for (int i = 0; i < BassSynth::lfoSlots && free < 0; ++i)
        if (juce::roundToInt (s.getRawParameterValue (BassSynth::lfoSlotTargetId (lfo, i))->load()) == 0) free = i;
    if (free < 0)
    {
        status (name + " already moves 4 things: remove one first", true);
        return false;
    }
    const SliceLabProcessor::HistoryEdit history (proc);
    auto set = [] (juce::RangedAudioParameter* param, float v)
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (v));
        param->endChangeGesture();
    };
    auto* amount = s.getParameter (BassSynth::lfoSlotAmountId (lfo, free));
    set (amount, amount->convertFrom0to1 (amount->getDefaultValue()));
    set (s.getParameter (BassSynth::lfoSlotTargetId (lfo, free)), (float) idx);
    status (name + " now moves " + juce::String (BassSynth::lfoTargets()[(size_t) idx - 1].name));
    lfoPanels[(size_t) lfo]->tick();
    return true;
}

void BassView::unmapLfo (int lfo, const juce::String& paramId)
{
    const int slot = slotFor (lfo, paramId);
    if (slot < 0) return;
    const SliceLabProcessor::HistoryEdit history (proc);
    auto* param = s.getParameter (BassSynth::lfoSlotTargetId (lfo, slot));
    param->beginChangeGesture();
    param->setValueNotifyingHost (param->convertTo0to1 (0.0f));
    param->endChangeGesture();
    status ("LFO " + juce::String (lfo + 1) + " no longer moves "
            + juce::String (BassSynth::lfoTargets()[(size_t) BassSynth::lfoTargetIndex (paramId) - 1].name));
    lfoPanels[(size_t) lfo]->tick();
}

void BassView::showLfoMenu (const juce::String& paramId, juce::Component& target)
{
    juce::PopupMenu m;
    for (int lfo = 0; lfo < BassSynth::numLfos; ++lfo)
    {
        const bool mapped = slotFor (lfo, paramId) >= 0;
        const juce::String name = "LFO " + juce::String (lfo + 1);
        if (mapped) m.addItem (100 + lfo, "Remove from " + name);
        else m.addItem (1 + lfo, "Map to " + name);
    }
    juce::Component::SafePointer<BassView> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&target), [safe, paramId] (int r)
    {
        if (safe == nullptr || r <= 0) return;
        if (r >= 100) safe->unmapLfo (r - 100, paramId);
        else safe->mapToLfo (r - 1, paramId);
    });
}

void BassView::setMapping (int lfo)
{
    for (int i = 0; i < BassSynth::numLfos; ++i)
    {
        lfoPanels[(size_t) i]->mapButton.setToggleState (i == lfo, juce::dontSendNotification);
        lfoPanels[(size_t) i]->repaint();
    }
    if (lfo < 0)
    {
        mapOverlay.setVisible (false);
        return;
    }
    const bool was = isMapping() && mapOverlay.lfo == lfo;
    mapOverlay.lfo = lfo;
    mapOverlay.spots.clear();
    for (const auto& m : mappables)
        if (m.comp->isVisible())
        {
            juce::StringArray by;
            for (int i = 0; i < BassSynth::numLfos; ++i)
                if (slotFor (i, m.paramId) >= 0) by.add (juce::String (i + 1));
            mapOverlay.spots.push_back ({ m.comp->getBounds().expanded (3), m.paramId, by.joinIntoString (" ") });
        }
    mapOverlay.passThrough = lfoColumn;
    mapOverlay.setBounds (getLocalBounds());
    mapOverlay.setVisible (true);
    mapOverlay.toFront (false);
    mapOverlay.grabKeyboardFocus();
    mapOverlay.repaint();
    if (! was) status ("Click the knob LFO " + juce::String (lfo + 1) + " should move (Esc to stop)");
}

void BassView::updateModulation()
{
    const auto& synth = proc.getBassSynth();
    const auto& targets = BassSynth::lfoTargets();
    std::array<float, 64> swing {}, offset {};
    std::array<int, 64> by {};   // bit per LFO
    for (int lfo = 0; lfo < BassSynth::numLfos; ++lfo)
    {
        const float out = synth.getLfoOutput (lfo);
        const float depth = s.getRawParameterValue (BassSynth::lfoParamId (lfo, "Depth"))->load() / 100.0f;
        for (int i = 0; i < BassSynth::lfoSlots; ++i)
        {
            const int t = juce::roundToInt (s.getRawParameterValue (BassSynth::lfoSlotTargetId (lfo, i))->load()) - 1;
            if (t < 0 || t >= (int) targets.size() || t >= (int) swing.size()) continue;
            const float sw = BassSynth::lfoSwing (s.getRawParameterValue (BassSynth::lfoSlotAmountId (lfo, i))->load());
            swing[(size_t) t] += std::abs (sw) * depth;
            offset[(size_t) t] += sw * out;
            by[(size_t) t] |= 1 << lfo;
        }
    }
    for (const auto& m : mappables)
    {
        if (! m.comp->isVisible()) continue;
        const int t = BassSynth::lfoTargetIndex (m.paramId) - 1;
        const auto colour = by[(size_t) t] == 2 ? lfoColour (1) : by[(size_t) t] == 3 ? theme::bright : lfoColour (0);
        if (auto* k = dynamic_cast<ParamKnob*> (m.comp)) k->setModulation (swing[(size_t) t], offset[(size_t) t], colour);
        else if (m.comp == &morph) morph.setModulation (swing[(size_t) t], offset[(size_t) t], colour);
    }
}

void BassView::showFx (bool fx)
{
    if (isMapping()) setMapping (-1);
    fxShown = fx;
    synthFx.setSelected (fx ? 1 : 0);
    for (auto* c : synthItems) c->setVisible (! fx);
    for (auto* c : fxItems) c->setVisible (fx);
    lastSync = ! lastSync;   // force the delay time knob choice in tick()
    tick();
    resized();
    repaint();
}

BassView::~BassView() = default;

void BassView::refresh()
{
    presetBar.refresh();
    steps->refresh();
    const int bank = proc.padBank.load();
    for (int i = 0; i < 8; ++i) bankButtons[(size_t) i].setToggleState (i == bank, juce::dontSendNotification);
    lastBank = bank;
    lastRoot = proc.getRootNote();
    repaint (bottomArea);
}

void BassView::tick()
{
    if (! fxShown) display.tick();
    steps->tick();
    for (auto* panel : lfoPanels) panel->tick();
    updateModulation();
    const bool sync = s.getRawParameterValue ("bass_delaySync")->load() > 0.5f;
    if (sync != lastSync)
    {
        lastSync = sync;
        delayTime.setVisible (fxShown && ! sync);
        delayNote.setVisible (fxShown && sync);
    }
    const int oct = juce::roundToInt (s.getRawParameterValue ("bass_octave")->load());
    if (proc.padBank.load() != lastBank || proc.getRootNote() != lastRoot || oct != lastOctave)
    {
        lastOctave = oct;
        refresh();
    }
}

juce::Rectangle<int> BassView::addSection (juce::Rectangle<int> area, const juce::String& title)
{
    sections.push_back ({ area, title });
    return area.reduced (10, 0).withTrimmedTop (26).withTrimmedBottom (8);
}

void BassView::layoutKnobs (juce::Rectangle<int> area, std::initializer_list<juce::Component*> items)
{
    const int n = (int) items.size();
    if (n == 0) return;
    const int w = area.getWidth() / n;
    int i = 0;
    for (auto* c : items)
    {
        auto cell = i == n - 1 ? area : area.removeFromLeft (w);
        c->setBounds (cell.withSizeKeepingCentre (juce::jmin (cell.getWidth(), 110), juce::jmin (cell.getHeight(), 120)));
        ++i;
    }
}

void BassView::setOneBarSteps (bool on)
{
    if (steps->isOneBar() == on) return;
    steps->setOneBar (on);
    resized();
}

void BassView::resized()
{
    sections.clear();
    auto r = getLocalBounds().reduced (10, 8);
    bottomArea = r.removeFromBottom (48);
    r.removeFromBottom (8);
    constexpr int gap = 8;

    // bottom row: FX on/off, pad bank, Synth / FX
    {
        auto b = bottomArea.reduced (0, 6);
        for (auto* t : { &chorusOn, &delayOn, &compOn, &hypeOn })
        {
            t->setBounds (b.removeFromLeft (78));
            b.removeFromLeft (6);
        }
        synthFx.setBounds (b.removeFromRight (170));
        b.removeFromRight (16);
        bankRangeArea = b.removeFromRight (150);
        b.removeFromRight (6);
        auto banks = b.removeFromRight (juce::jmin (8 * 36, b.getWidth() - 90));
        const int bw = banks.getWidth() / 8;
        for (int i = 0; i < 8; ++i) bankButtons[(size_t) i].setBounds (banks.removeFromLeft (bw).reduced (2, 0));
        bankLabelArea = b.removeFromRight (90);
    }

    // the step row, under both views and the LFO column
    steps->setBounds (r.removeFromBottom (steps->isOneBar() ? 132 : juce::jlimit (96, 132, r.getHeight() * 17 / 100)));
    r.removeFromBottom (gap);

    // the LFO column (LFO 1 above LFO 2), beside both views
    lfoColumn = r.removeFromRight (juce::jlimit (250, 300, r.getWidth() / 4));
    r.removeFromRight (gap);
    {
        auto col = lfoColumn;
        lfoPanel1.setBounds (col.removeFromTop ((col.getHeight() - gap) / 2));
        col.removeFromTop (gap);
        lfoPanel2.setBounds (col);
    }

    if (! fxShown)
    {
        // row 1: velocity control and performance
        auto row1 = r.removeFromTop (juce::jmax (118, r.getHeight() * 22 / 100));
        r.removeFromTop (gap);
        auto vel = row1.removeFromLeft (row1.getWidth() / 2 - gap / 2);
        row1.removeFromLeft (gap);
        layoutKnobs (addSection (vel, "Velocity control"), { &velAmp, &velFilter, &velBoost });
        layoutKnobs (addSection (row1, "Performance"), { &octave, &bend, &glide, &level });

        // row 2: oscillator screen + morph bar | envelope
        auto row2 = r.removeFromTop (r.getHeight() * 52 / 100);
        r.removeFromTop (gap);
        auto oscArea = row2.removeFromLeft (row2.getWidth() * 58 / 100);
        row2.removeFromLeft (gap);
        {
            auto inner = addSection (oscArea, "Oscillator");
            startPhase.setBounds (oscArea.getRight() - 10 - 200, oscArea.getY() + 4, 200, 20);
            morph.setBounds (inner.removeFromBottom (32));
            inner.removeFromBottom (8);
            display.setBounds (inner);
        }
        {
            auto inner = addSection (row2, "Envelope");
            retrig.setBounds (row2.getRight() - 10 - 70, row2.getY() + 4, 70, 20);
            const int h = inner.getHeight() / 4;
            for (auto* c : { &attack, &ampDecay, &filterDecay, &pitchMod })
                c->setBounds (inner.removeFromTop (h).withSizeKeepingCentre (inner.getWidth(), juce::jmin (h, 44)));
        }

        // row 3: oscillator knobs | filter | drive (widths by number of controls)
        const int unit = (r.getWidth() - 2 * gap) / 12;
        auto oscKnobs = r.removeFromLeft (unit * 6);
        r.removeFromLeft (gap);
        auto filt = r.removeFromLeft (unit * 4);
        r.removeFromLeft (gap);
        layoutKnobs (addSection (oscKnobs, "Sub, fifth and boost"), { &sub, &fifth, &boost, &boostFreq, &boostEnvGain, &boostEnvFreq });
        layoutKnobs (addSection (filt, "Filter"), { &cutoff, &reso, &filterEnv, &hp });
        {
            auto inner = addSection (r, "Drive");
            driveType.setBounds (inner.removeFromTop (24));
            inner.removeFromTop (4);
            drive.setBounds (inner.withSizeKeepingCentre (juce::jmin (inner.getWidth(), 110), juce::jmin (inner.getHeight(), 120)));
        }
    }
    else
    {
        auto placeOn = [] (juce::Component& c, juce::Rectangle<int> sec) { c.setBounds (sec.getRight() - 10 - 56, sec.getY() + 4, 56, 20); };

        // row 1: delay (the biggest)
        auto row1 = r.removeFromTop (r.getHeight() / 2 - gap / 2);
        r.removeFromTop (gap);
        {
            auto inner = addSection (row1, "Delay");
            placeOn (delayOn2, row1);
            delaySync.setBounds (row1.getRight() - 10 - 56 - 8 - 64, row1.getY() + 4, 64, 20);
            auto timeCell = inner.removeFromLeft (inner.getWidth() / 10);
            layoutKnobs (timeCell, { &delayTime });
            delayNote.setBounds (delayTime.getBounds());
            layoutKnobs (inner, { &delayRatio, &delayHpf, &delayFeedback, &delayDamp, &delayReso, &delayResoFreq, &delayWidth, &delayMix });
        }

        // row 2: compressor | chorus | hype
        const int unit = (r.getWidth() - 2 * gap) / 12;
        auto comp = r.removeFromLeft (unit * 7);
        r.removeFromLeft (gap);
        auto chorus = r.removeFromLeft (unit * 3);
        r.removeFromLeft (gap);
        layoutKnobs (addSection (comp, "Compressor"), { &compThresh, &compRatio, &compKnee, &compAttack, &compRelease, &compOutput, &compMix });
        placeOn (compOn2, comp);
        layoutKnobs (addSection (chorus, "Chorus"), { &chorusRate, &chorusDepth, &chorusMix });
        placeOn (chorusOn2, chorus);
        layoutKnobs (addSection (r, "Hype"), { &hypeLow, &hypeHigh });
        placeOn (hypeOn2, r);
    }
    if (isMapping()) setMapping (mapOverlay.lfo);   // re-place the overlay's spots
}

void BassView::paint (juce::Graphics& g)
{
    for (const auto& sec : sections)
    {
        g.setColour (theme::header);
        g.fillRoundedRectangle (sec.area.toFloat(), theme::corner (5.0f));
        g.setColour (theme::divider);
        g.drawRoundedRectangle (sec.area.toFloat().reduced (0.5f), theme::corner (5.0f), 1.0f);
        g.setColour (theme::textSoft);
        g.setFont (theme::font (14.0f, true));
        g.drawText (sec.title.toUpperCase(), sec.area.reduced (10, 0).withHeight (26), juce::Justification::centredLeft);
    }

    g.setColour (theme::bar);
    g.fillRoundedRectangle (bottomArea.toFloat(), theme::corner (5.0f));

    g.setColour (theme::textDim);
    g.setFont (theme::font (13.0f, true));
    g.drawText ("PAD BANK", bankLabelArea, juce::Justification::centredRight);
    const int low = proc.getRootNote() + 16 * proc.padBank.load()
                  + 12 * juce::roundToInt (s.getRawParameterValue ("bass_octave")->load());
    g.setColour (theme::text);
    g.setFont (theme::font (15.0f));
    g.drawText ("Pads play " + noteName (low) + juce::String::fromUTF8 (" \xe2\x80\x93 ") + noteName (low + 15),
                bankRangeArea, juce::Justification::centredLeft);
}

//==============================================================================
LfoDisplay::LfoDisplay (SliceLabProcessor& p, int l) : proc (p), lfo (l)
{
    setTooltip ("Where the LFO is now. Click to pick its shape, or scroll to step through the shapes");
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void LfoDisplay::tick()
{
    const auto& synth = proc.getBassSynth();
    const float ph = synth.getLfoPhase (lfo), out = synth.getLfoOutput (lfo);
    const int shape = juce::roundToInt (proc.apvts.getRawParameterValue (BassSynth::lfoParamId (lfo, "Shape"))->load());
    if (std::abs (ph - lastPhase) > 0.002f || std::abs (out - lastOut) > 0.002f || shape != lastShape)
    {
        lastPhase = ph;
        lastOut = out;
        lastShape = shape;
        repaint();
    }
}

void LfoDisplay::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (theme::screen);
    g.fillRoundedRectangle (r, theme::corner (4.0f));
    g.setColour (theme::divider);
    g.drawRoundedRectangle (r.reduced (0.5f), theme::corner (4.0f), 1.0f);
    const auto area = r.reduced (8.0f, 6.0f);
    g.drawHorizontalLine ((int) area.getCentreY(), area.getX(), area.getRight());

    const int shape = lastShape < 0 ? 0 : lastShape;
    juce::Path path;
    const int n = juce::jmax (2, (int) area.getWidth());
    for (int i = 0; i <= n; ++i)
    {
        const float t = (float) i / (float) n;
        const float y = area.getCentreY() - BassSynth::lfoShapeAt (shape, t) * area.getHeight() * 0.45f;
        const float x = area.getX() + t * area.getWidth();
        if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
    }
    g.setColour (lfoColour (lfo).withAlpha (0.8f));
    g.strokePath (path, juce::PathStrokeType (2.0f));

    // now: the dot sits at the phase, at the level actually sent (after depth and fade in)
    const float x = area.getX() + juce::jlimit (0.0f, 1.0f, lastPhase) * area.getWidth();
    const float y = area.getCentreY() - lastOut * area.getHeight() * 0.45f;
    g.setColour (theme::bright);
    g.fillEllipse (x - 4.0f, y - 4.0f, 8.0f, 8.0f);

    g.setColour (theme::textSoft);
    g.setFont (theme::font (12.5f, true));
    g.drawText (BassSynth::lfoShapeNames()[shape].toUpperCase() + juce::String::fromUTF8 (" \xe2\x96\xbe"),
                r.reduced (8.0f, 3.0f), juce::Justification::topRight);
}

void LfoDisplay::setShape (int shape)
{
    auto* param = proc.apvts.getParameter (BassSynth::lfoParamId (lfo, "Shape"));
    const SliceLabProcessor::HistoryEdit history (proc);
    param->beginChangeGesture();
    param->setValueNotifyingHost (param->convertTo0to1 ((float) shape));
    param->endChangeGesture();
}

void LfoDisplay::mouseDown (const juce::MouseEvent&)
{
    juce::PopupMenu m;
    const auto& names = BassSynth::lfoShapeNames();
    const int current = juce::roundToInt (proc.apvts.getRawParameterValue (BassSynth::lfoParamId (lfo, "Shape"))->load());
    for (int i = 0; i < names.size(); ++i) m.addItem (i + 1, names[i], true, i == current);
    juce::Component::SafePointer<LfoDisplay> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe] (int r)
    {
        if (safe != nullptr && r > 0) safe->setShape (r - 1);
    });
}

void LfoDisplay::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    const float d = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
    int step = 0;
    if (! w.isSmooth) step = d > 0.0f ? -1 : d < 0.0f ? 1 : 0;
    else
    {
        wheelAccum += d;
        if (wheelAccum > 0.25f) { step = -1; wheelAccum = 0.0f; }
        if (wheelAccum < -0.25f) { step = 1; wheelAccum = 0.0f; }
    }
    if (step == 0) return;
    const int count = BassSynth::lfoShapeNames().size();
    const int current = juce::roundToInt (proc.apvts.getRawParameterValue (BassSynth::lfoParamId (lfo, "Shape"))->load());
    setShape ((current + step + count) % count);
}

//==============================================================================
LfoPanel::LfoPanel (SliceLabProcessor& p, int l) : proc (p), s (p.apvts), lfo (l)
{
    for (auto* k : { &rate, &note, &depth, &phase, &fade }) k->arcColour = lfoColour (lfo);
    note.valueText = [] (float v) { return BassSynth::lfoNoteNames()[juce::roundToInt (v)]; };
    fade.setLabel ("Fade");
    rate.setTooltip ("How fast the LFO cycles, in Hz");
    note.setTooltip ("How long one LFO cycle lasts, as a note length at the tempo");
    depth.setTooltip ("Scales everything this LFO moves at once");
    phase.setTooltip ("Where in its cycle the LFO starts");
    fade.setTooltip ("Fades the LFO in over this time after each new note");
    sync.setTooltip ("On: the rate is a note length at the tempo, locked to Live's beat while Live plays. Off: in Hz");
    retrig.setTooltip ("On: every new note restarts the LFO cycle. Off: it runs freely");
    mapButton.setClickingTogglesState (false);
    mapButton.getProperties().set ("redToggle", true);
    mapButton.setTooltip ("Map this LFO: click this, then click any knob on the Bass page (Synth or FX). "
                          "Esc or Map again to stop. Right-click a knob to map or unmap it too.");

    for (auto* c : std::initializer_list<juce::Component*> { &display, &rate, &note, &depth, &phase, &fade, &sync, &retrig, &mapButton })
        addAndMakeVisible (c);

    for (int i = 0; i < BassSynth::lfoSlots; ++i)
    {
        amounts.push_back (std::make_unique<ParamKnob> (s, BassSynth::lfoSlotAmountId (lfo, i), "", ParamKnob::Style::slider));
        amounts.back()->arcColour = lfoColour (lfo);
        amounts.back()->setTooltip ("How far the LFO moves this: right = with the LFO, left = against it. Double-click for 50%");
        addChildComponent (*amounts.back());
        auto& x = removeButtons[(size_t) i];
        x.setButtonText (juce::String::fromUTF8 ("\xc3\x97"));
        x.setTooltip ("Stop the LFO moving this");
        x.onClick = [this, i] { if (onRemove) onRemove (i); };
        addChildComponent (x);
    }
    shownTargets.fill (-1);
    tick();
}

void LfoPanel::tick()
{
    display.tick();
    const bool syncOn = s.getRawParameterValue (id ("Sync"))->load() > 0.5f;
    if (syncOn != lastSync || firstTick)
    {
        lastSync = syncOn;
        rate.setVisible (! syncOn);
        note.setVisible (syncOn);
    }
    bool changed = firstTick;
    firstTick = false;
    const auto& targets = BassSynth::lfoTargets();
    for (int i = 0; i < BassSynth::lfoSlots; ++i)
    {
        const int t = juce::roundToInt (s.getRawParameterValue (BassSynth::lfoSlotTargetId (lfo, i))->load());
        if (t == shownTargets[(size_t) i]) continue;
        shownTargets[(size_t) i] = t;
        changed = true;
        const bool on = t > 0 && t <= (int) targets.size();
        amounts[(size_t) i]->setVisible (on);
        removeButtons[(size_t) i].setVisible (on);
        if (on) amounts[(size_t) i]->setLabel (targets[(size_t) t - 1].name);
    }
    if (changed) { resized(); repaint(); }
}

void LfoPanel::resized()
{
    auto r = getLocalBounds();
    auto header = r.removeFromTop (26).reduced (10, 0);
    mapButton.setBounds (header.removeFromRight (54).withSizeKeepingCentre (54, 20));
    header.removeFromRight (6);
    retrig.setBounds (header.removeFromRight (60).withSizeKeepingCentre (60, 20));
    header.removeFromRight (6);
    sync.setBounds (header.removeFromRight (52).withSizeKeepingCentre (52, 20));
    titleArea = header;
    r = r.reduced (10, 0).withTrimmedBottom (6);

    // what it moves: up to 4 rows at the bottom
    const int rowH = 30;
    auto list = r.removeFromBottom (18 + rowH * BassSynth::lfoSlots);
    r.removeFromBottom (4);
    targetsTitle = list.removeFromTop (18);
    hintArea = list;
    for (int i = 0; i < BassSynth::lfoSlots; ++i)
    {
        if (! amounts[(size_t) i]->isVisible()) continue;
        auto row = list.removeFromTop (rowH);
        removeButtons[(size_t) i].setBounds (row.removeFromRight (22).withSizeKeepingCentre (22, 20));
        row.removeFromRight (6);
        amounts[(size_t) i]->setBounds (row.reduced (0, 1));
    }

    // knobs under the screen
    auto knobs = r.removeFromBottom (juce::jlimit (64, 92, r.getHeight() / 2));
    r.removeFromBottom (4);
    display.setBounds (r);
    const int w = knobs.getWidth() / 4;
    for (auto* c : std::initializer_list<juce::Component*> { &rate, &depth, &phase, &fade })
        c->setBounds (knobs.removeFromLeft (w).reduced (1, 0));
    note.setBounds (rate.getBounds());
}

void LfoPanel::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    const bool mapping = mapButton.getToggleState();
    g.setColour (theme::header);
    g.fillRoundedRectangle (area, theme::corner (5.0f));
    g.setColour (mapping ? lfoColour (lfo) : theme::divider);
    g.drawRoundedRectangle (area.reduced (0.5f), theme::corner (5.0f), mapping ? 1.5f : 1.0f);
    g.setColour (lfoColour (lfo));
    g.fillEllipse (titleArea.getX() + 0.0f, titleArea.getCentreY() - 4.0f, 8.0f, 8.0f);
    g.setColour (theme::textSoft);
    g.setFont (theme::font (14.0f, true));
    g.drawText ("LFO " + juce::String (lfo + 1), titleArea.withTrimmedLeft (14), juce::Justification::centredLeft);

    g.setColour (theme::textDim);
    g.setFont (theme::font (12.5f, true));
    g.drawText ("MOVES", targetsTitle, juce::Justification::centredLeft);
    bool any = false;
    for (auto& a : amounts) any = any || a->isVisible();
    if (! any)
    {
        g.setFont (theme::font (13.5f));
        g.drawFittedText ("Nothing yet. Press Map, then click a knob (up to 4).", hintArea.withHeight (40),
                          juce::Justification::topLeft, 2);
    }
}

//==============================================================================
int LfoMapOverlay::spotAt (juce::Point<int> pt) const
{
    for (size_t i = 0; i < spots.size(); ++i)
        if (spots[i].area.contains (pt)) return (int) i;
    return -1;
}

void LfoMapOverlay::mouseMove (const juce::MouseEvent& e)
{
    const int h = spotAt (e.getPosition());
    if (h != hover) { hover = h; repaint(); }
}

void LfoMapOverlay::mouseDown (const juce::MouseEvent& e)
{
    const int i = spotAt (e.getPosition());
    if (i >= 0) { if (onPick) onPick (spots[(size_t) i].paramId); }
    else if (onCancel) onCancel();
}

bool LfoMapOverlay::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey) { if (onCancel) onCancel(); return true; }
    return false;
}

void LfoMapOverlay::paint (juce::Graphics& g)
{
    const auto colour = lfoColour (lfo);
    juce::RectangleList<int> dim (getLocalBounds());
    dim.subtract (passThrough);
    for (auto& sp : spots) dim.subtract (sp.area);
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.fillRectList (dim);

    for (size_t i = 0; i < spots.size(); ++i)
    {
        const auto& sp = spots[i];
        const auto a = sp.area.toFloat().reduced (1.0f);
        if ((int) i == hover)
        {
            g.setColour (colour.withAlpha (0.18f));
            g.fillRoundedRectangle (a, theme::corner (4.0f));
        }
        g.setColour (colour.withAlpha (sp.lfos.isNotEmpty() || (int) i == hover ? 1.0f : 0.6f));
        g.drawRoundedRectangle (a, theme::corner (4.0f), (int) i == hover ? 2.0f : 1.2f);
        if (sp.lfos.isNotEmpty())
        {
            // which LFOs already move it
            const float w = sp.lfos.length() > 1 ? 30.0f : 16.0f;
            const auto badge = juce::Rectangle<float> (a.getRight() - w + 7.0f, a.getY() - 7.0f, w, 16.0f);
            g.setColour (sp.lfos == "2" ? lfoColour (1) : sp.lfos == "1" ? lfoColour (0) : theme::bright);
            g.fillRoundedRectangle (badge, theme::corner (8.0f));
            g.setColour (theme::paleText);
            g.setFont (theme::font (11.0f, true));
            g.drawText (sp.lfos, badge, juce::Justification::centred);
        }
    }

    auto banner = getLocalBounds().removeFromTop (26).withTrimmedRight (passThrough.getWidth() + 8).reduced (10, 2);
    g.setColour (colour);
    g.setFont (theme::font (14.0f, true));
    g.drawText ("MAPPING LFO " + juce::String (lfo + 1) + ": CLICK A KNOB (ESC TO STOP)", banner, juce::Justification::centredRight);
}
