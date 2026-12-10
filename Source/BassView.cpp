#include "BassView.h"
#include "BassSynth.h"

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
        g.drawText (label.toUpperCase(), r.removeFromTop (16), juce::Justification::centred);
        g.setColour (on ? theme::text : theme::textDim);
        g.setFont (theme::font (15.0f));
        g.drawText (text, r.removeFromBottom (18), juce::Justification::centred);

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
        g.setColour (theme::control);
        g.fillEllipse (c.x - rKnob, c.y - rKnob, rKnob * 2, rKnob * 2);
        g.setColour (isMouseOverOrDragging() && on ? theme::textDim : theme::outline);
        g.drawEllipse (c.x - rKnob, c.y - rKnob, rKnob * 2, rKnob * 2, 1.0f);
        const float pr = rKnob - 3.0f;
        g.setColour (on ? juce::Colours::white : theme::textDim);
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
    g.fillRoundedRectangle (bar, 3.0f);
    g.setColour (theme::outline);
    g.drawRoundedRectangle (bar.reduced (0.5f), 3.0f, 1.0f);
    const float x0 = bar.getX() + bar.getWidth() * centreNorm, x1 = bar.getX() + bar.getWidth() * norm;
    g.setColour (on ? arcColour : theme::textDim);
    g.fillRect (juce::Rectangle<float>::leftTopRightBottom (juce::jmin (x0, x1), bar.getY() + 3, juce::jmax (x0, x1), bar.getBottom() - 3));
    if (bipolar)
    {
        g.setColour (theme::textDim);
        g.drawVerticalLine ((int) x0, bar.getY(), bar.getBottom());
    }
    g.setColour (juce::Colours::white);
    g.fillRoundedRectangle (juce::Rectangle<float> (x1 - 3.0f, bar.getY() - 2.0f, 6.0f, bar.getHeight() + 4.0f), 2.0f);
}

void ParamKnob::mouseDown (const juce::MouseEvent&)
{
    if (! isEnabled()) return;
    dragStartNorm = norm;
    dragging = true;
    proc.beginHistoryEdit();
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
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (theme::outline);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);

    static const char* names[] { "Saw octave", "Saw", "Square", "Sine" };
    const float seg = r.getWidth() / 4.0f;
    const float x = seg * 0.5f + value * seg;
    // highlight from the nearest name to the position
    g.setColour (theme::red.withAlpha (0.35f));
    g.fillRoundedRectangle (juce::Rectangle<float> (x - seg * 0.5f, r.getY() + 2.0f, seg, r.getHeight() - 4.0f), 3.0f);
    for (int i = 0; i < 4; ++i)
    {
        const float near = 1.0f - juce::jlimit (0.0f, 1.0f, std::abs (value - (float) i));
        g.setColour (theme::textDim.interpolatedWith (juce::Colours::white, near));
        g.setFont (theme::font (15.0f, near > 0.5f));
        g.drawText (juce::String (names[i]).toUpperCase(), juce::Rectangle<float> (seg * (float) i, r.getY(), seg, r.getHeight()),
                    juce::Justification::centred);
    }
    g.setColour (juce::Colours::white);
    g.fillRect (juce::Rectangle<float> (x - 1.0f, r.getY() + 2.0f, 2.0f, r.getHeight() - 4.0f));
}

void MorphBar::mouseDown (const juce::MouseEvent& e)
{
    proc.beginHistoryEdit();
    attachment.beginGesture();
    attachment.setValueAsPartOfGesture (valueAt (e.x));
}

void MorphBar::mouseDrag (const juce::MouseEvent& e) { attachment.setValueAsPartOfGesture (valueAt (e.x)); }
void MorphBar::mouseUp (const juce::MouseEvent&)     { attachment.endGesture(); proc.endHistoryEdit(); }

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
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (theme::divider);
    g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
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
    showFx (false);
}

void BassView::showFx (bool fx)
{
    fxShown = fx;
    synthFx.setSelected (fx ? 1 : 0);
    for (auto* c : synthItems) c->setVisible (! fx);
    for (auto* c : fxItems) c->setVisible (fx);
    lastSync = ! lastSync;   // force the delay time knob choice in tick()
    tick();
    resized();
    repaint();
}

void BassView::refresh()
{
    presetBar.refresh();
    const int bank = proc.padBank.load();
    for (int i = 0; i < 8; ++i) bankButtons[(size_t) i].setToggleState (i == bank, juce::dontSendNotification);
    lastBank = bank;
    lastRoot = proc.getRootNote();
    repaint (bottomArea);
}

void BassView::tick()
{
    if (! fxShown) display.tick();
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
}

void BassView::paint (juce::Graphics& g)
{
    for (const auto& sec : sections)
    {
        g.setColour (theme::header);
        g.fillRoundedRectangle (sec.area.toFloat(), 5.0f);
        g.setColour (theme::divider);
        g.drawRoundedRectangle (sec.area.toFloat().reduced (0.5f), 5.0f, 1.0f);
        g.setColour (theme::textSoft);
        g.setFont (theme::font (14.0f, true));
        g.drawText (sec.title.toUpperCase(), sec.area.reduced (10, 0).withHeight (26), juce::Justification::centredLeft);
    }

    g.setColour (theme::bar);
    g.fillRoundedRectangle (bottomArea.toFloat(), 5.0f);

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
