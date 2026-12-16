#include "Widgets.h"
#include <cmath>

void drawDropArrow (juce::Graphics& g, juce::Rectangle<float> a, juce::Colour c)
{
    juce::Path p;
    const auto cx = a.getCentreX(), cy = a.getCentreY();
    p.addTriangle (cx - 4.0f, cy - 2.0f, cx + 4.0f, cy - 2.0f, cx, cy + 3.0f);
    g.setColour (c);
    g.fillPath (p);
}

//==============================================================================
DataField* DataField::activeField = nullptr;

DataField::DataField (const juce::String& l) : label (l)
{
    setRepaintsOnMouseActivity (false);
}

DataField::~DataField()
{
    if (activeField == this) activeField = nullptr;
}

void DataField::setRange (double mn, double mx, double step)
{
    minValue = mn;
    maxValue = juce::jmax (mn, mx);
    interval = step;
    value = snap (value);
    repaint();
}

void DataField::setChoices (const juce::StringArray& items)
{
    choices = items;
    setRange (0.0, juce::jmax (0, items.size() - 1), 1.0);
}

double DataField::snap (double v) const
{
    v = juce::jlimit (minValue, maxValue, v);
    if (interval > 0.0)
        v = juce::jlimit (minValue, maxValue, minValue + std::round ((v - minValue) / interval) * interval);
    return v;
}

void DataField::setValue (double v, bool notify)
{
    v = snap (v);
    if (v == value) return;
    value = v;
    repaint();
    if (notify && onChange) onChange();
}

juce::String DataField::getText() const
{
    if (textFromValue) return textFromValue (value);
    if (! choices.isEmpty()) return choices[juce::jlimit (0, choices.size() - 1, (int) value)];
    const int decimals = interval >= 1.0 || interval <= 0.0 ? 0 : interval >= 0.1 ? 1 : 2;
    return juce::String (value, decimals);
}

void DataField::makeActive()
{
    if (activeField == this) return;
    if (auto* old = activeField) old->repaint();
    activeField = this;
    repaint();
}

void DataField::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    const bool enabled = isEnabled();

    if (activeField == this && enabled)
    {
        g.setColour (theme::orange);
        g.drawRoundedRectangle (r, theme::corner (3.0f), 1.5f);
    }

    auto inner = r.reduced (8.0f, 3.0f);
    g.setFont (theme::font (12.5f));
    g.setColour (theme::textDim);
    if (label.isNotEmpty())   // fields without a label (in tight rows) use the whole height for the value
        g.drawText (label.toUpperCase(), inner.removeFromTop (15.0f), juce::Justification::centredLeft, true);

    if (editor != nullptr) return;

    const float h = juce::jlimit (14.0f, 26.0f, inner.getHeight() * 0.95f);
    auto valueArea = inner;
    if (! choices.isEmpty())
        drawDropArrow (g, valueArea.removeFromRight (14.0f), enabled ? theme::textSoft : theme::textDim);

    g.setFont (theme::font (h));
    g.setColour (enabled ? theme::bright : theme::textDim);
    g.drawFittedText (getText(), valueArea.toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);

    if (! choices.isEmpty())
    {
        g.setColour (theme::divider);
        g.drawHorizontalLine ((int) r.getBottom() - 2, inner.getX(), r.getRight() - 6.0f);
    }
}

void DataField::resized()
{
    if (editor != nullptr)
        editor->setBounds (getLocalBounds().reduced (6, 2).withTrimmedTop (16));
}

void DataField::mouseDown (const juce::MouseEvent&)
{
    if (! isEnabled()) return;
    makeActive();
    dragStartValue = value;
    dragging = false;
    moved = false;
}

void DataField::mouseDrag (const juce::MouseEvent& e)
{
    if (! isEnabled() || ! choices.isEmpty()) return;
    if (! moved && std::abs (e.getDistanceFromDragStartY()) < 3) return;

    if (! moved)
    {
        moved = true;
        dragging = true;
        if (onGestureStart) onGestureStart();
    }

    const double autoScale = (maxValue - minValue) / 300.0;
    double scale = dragScale > 0.0 ? dragScale : autoScale;
    if (e.mods.isShiftDown()) scale *= 0.1;
    setValue (dragStartValue - e.getDistanceFromDragStartY() * scale, true);
}

void DataField::mouseUp (const juce::MouseEvent&)
{
    if (! isEnabled()) return;
    if (dragging)
    {
        dragging = false;
        if (onGestureEnd) onGestureEnd();
    }
    else if (! moved && ! choices.isEmpty())
    {
        showMenu();
    }
}

void DataField::mouseDoubleClick (const juce::MouseEvent&)
{
    if (isEnabled() && choices.isEmpty()) showEditor();
}

void DataField::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! isEnabled()) return;
    if (wheelNeedsClick && activeField != this)
    {
        Component::mouseWheelMove (e, w);   // not selected yet: let the page scroll
        return;
    }
    makeActive();

    double step = wheelStep;
    if (step <= 0.0)
    {
        step = interval > 0.0 ? interval : (maxValue - minValue) / 100.0;
        const double coarse = (maxValue - minValue) / 200.0;
        if (interval > 0.0 && coarse > interval) step = std::round (coarse / interval) * interval;
    }
    if (e.mods.isShiftDown() && interval > 0.0) step = interval;

    const float delta = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
    int ticks = 0;
    if (! w.isSmooth)
    {
        // a mouse wheel: one notch is one step, however small the reported delta
        ticks = delta > 0.0f ? 1 : delta < 0.0f ? -1 : 0;
        wheelAccum = 0.0;
    }
    else
    {
        wheelAccum += delta;
        while (wheelAccum >= 0.12)  { ++ticks; wheelAccum -= 0.12; }
        while (wheelAccum <= -0.12) { --ticks; wheelAccum += 0.12; }
    }
    if (ticks != 0) setValue (value + ticks * step, true);
}

void DataField::showEditor()
{
    makeActive();
    editor = std::make_unique<juce::TextEditor>();
    editor->setFont (theme::font (20.0f));
    editor->setJustification (juce::Justification::centredLeft);
    editor->setText (getText().retainCharacters ("-0123456789."), false);
    editor->selectAll();
    editor->onReturnKey = [this] { closeEditor (true); };
    editor->onEscapeKey = [this] { closeEditor (false); };
    editor->onFocusLost = [this] { closeEditor (true); };
    addAndMakeVisible (*editor);
    resized();
    editor->grabKeyboardFocus();
    repaint();
}

void DataField::closeEditor (bool apply)
{
    if (editor == nullptr) return;
    const auto text = editor->getText();

    // Destroying the editor from inside its own callback isn't safe: do it asynchronously.
    juce::Component::SafePointer<DataField> safe (this);
    juce::MessageManager::callAsync ([safe, text, apply]
    {
        if (safe == nullptr || safe->editor == nullptr) return;
        safe->editor.reset();
        if (apply && text.trim().isNotEmpty())
            safe->setValue (safe->valueFromText ? safe->valueFromText (text) : text.getDoubleValue(), true);
        safe->repaint();
    });
}

void DataField::showMenu()
{
    juce::PopupMenu m;
    for (int i = 0; i < choices.size(); ++i)
        m.addItem (i + 1, choices[i], true, i == (int) value);

    juce::Component::SafePointer<DataField> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMaximumNumColumns (8),
                     [safe] (int r)
                     {
                         if (safe != nullptr && r > 0) safe->setValue (r - 1, true);
                     });
}

//==============================================================================
SegmentedControl::SegmentedControl (const juce::StringArray& i) : items (i) {}

void SegmentedControl::setItems (const juce::StringArray& newItems)
{
    items = newItems;
    selected = juce::jlimit (0, juce::jmax (0, items.size() - 1), selected);
    repaint();
}

void SegmentedControl::setSelected (int index, bool notify)
{
    index = juce::jlimit (0, items.size() - 1, index);
    if (index == selected) return;
    selected = index;
    repaint();
    if (notify && onChange) onChange (selected);
}

void SegmentedControl::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (theme::outline);
    g.drawHorizontalLine (0, r.getX(), r.getRight());
    g.drawHorizontalLine (getHeight() - 1, r.getX(), r.getRight());

    const float w = r.getWidth() / (float) juce::jmax (1, items.size());
    g.setFont (theme::font (juce::jmin (16.0f, r.getHeight() * 0.5f), true));
    for (int i = 0; i < items.size(); ++i)
    {
        const auto cell = juce::Rectangle<float> (r.getX() + i * w, r.getY(), w, r.getHeight());
        if (i == selected)
        {
            g.setColour (theme::pale);
            g.fillRoundedRectangle (cell.reduced (1.0f, 2.0f), theme::corner (3.0f));
            g.setColour (theme::paleText);
        }
        else
        {
            g.setColour (isEnabled() ? theme::textSoft : theme::textDim);
        }
        g.drawFittedText (items[i].toUpperCase(), cell.toNearestInt().reduced (3, 0), juce::Justification::centred, 1, 0.8f);
    }
}

void SegmentedControl::mouseDown (const juce::MouseEvent& e)
{
    if (! isEnabled() || items.isEmpty()) return;
    const int i = (int) (e.x / (getWidth() / (float) items.size()));
    setSelected (i, true);
}

//==============================================================================
ModeTab::ModeTab (const juce::String& name) : juce::Button (name)
{
    setClickingTogglesState (false);
}

void ModeTab::paintButton (juce::Graphics& g, bool highlighted, bool)
{
    const auto r = getLocalBounds();
    const bool on = getToggleState();
    if (on)
    {
        g.setColour (theme::red);
        g.fillRect (r.getX() + 4, r.getY(), r.getWidth() - 8, 3);
    }
    g.setFont (theme::font (17.0f, true));
    g.setColour (on ? theme::bright : highlighted ? theme::text : theme::textSoft);
    g.drawText (getButtonText().toUpperCase(), r.withTrimmedTop (3), juce::Justification::centred);
}

//==============================================================================
SampleBox::SampleBox()
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip ("Click to load a sample, or drag one onto the plugin");
}

void SampleBox::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (1.0f);
    if (isMouseOver()) { g.setColour (theme::red.withAlpha (0.08f)); g.fillRect (r); }
    g.setColour (theme::red);
    g.drawRoundedRectangle (r, theme::corner (2.0f), 1.5f);

    auto inner = r.reduced (9.0f, 3.0f);
    g.setFont (theme::font (11.5f));
    g.setColour (theme::textDim);
    g.drawText (caption.toUpperCase(), inner.removeFromTop (13.0f), juce::Justification::centredLeft);

    drawDropArrow (g, inner.removeFromRight (14.0f), theme::text);
    g.setFont (theme::font (juce::jmin (21.0f, inner.getHeight())));
    g.setColour (name.isEmpty() ? theme::textDim : theme::bright);
    g.drawText (name.isEmpty() ? placeholder : name,
                inner, juce::Justification::centredLeft, true);
}

void SampleBox::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && onClick) onClick();
}

//==============================================================================
void Dial::setRange (double mn, double h, double mx, double st)
{
    minValue = juce::jmin (mn, h);
    maxValue = juce::jmax (mx, h);
    home = h;
    step = st;
    value = snap (value);
    repaint();
}

double Dial::snap (double v) const
{
    if (step > 0.0) v = home + std::round ((v - home) / step) * step;
    return juce::jlimit (minValue, maxValue, v);   // the ends may fall between steps
}

void Dial::setValue (double v, bool notify)
{
    v = snap (v);
    if (v == value) return;
    value = v;
    repaint();
    if (notify && onChange) onChange();
}

double Dial::getTurn() const noexcept
{
    if (sweepFromMinimum)
        return maxValue > minValue ? 2.0 * (value - minValue) / (maxValue - minValue) - 1.0 : -1.0;
    if (value >= home) return maxValue > home ? (value - home) / (maxValue - home) : 0.0;
    return home > minValue ? -(home - value) / (home - minValue) : 0.0;
}

void Dial::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced (2.0f);
    const float size = juce::jmin (area.getWidth(), area.getHeight());
    const auto c = area.getCentre();
    const float rArc = size * 0.5f - 3.0f, rKnob = rArc - 7.0f;
    constexpr float maxAngle = juce::MathConstants<float>::pi * 0.75f;   // 135 degrees each way
    const float angle = (float) getTurn() * maxAngle;
    const bool on = isEnabled();

    juce::Path track;
    track.addCentredArc (c.x, c.y, rArc, rArc, 0.0f, -maxAngle, maxAngle, true);
    g.setColour (theme::divider);
    g.strokePath (track, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float from = sweepFromMinimum ? -maxAngle : 0.0f;
    if (on && std::abs (angle - from) > 0.01f)
    {
        juce::Path amount;
        amount.addCentredArc (c.x, c.y, rArc, rArc, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
        g.setColour (arcColour);
        g.strokePath (amount, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    if (! sweepFromMinimum)
    {
        // 12 o'clock mark
        g.setColour (theme::textDim);
        g.drawLine (c.x, c.y - rArc - 3.0f, c.x, c.y - rArc + 2.0f, 1.5f);
    }

    g.setColour (theme::control);
    g.fillEllipse (c.x - rKnob, c.y - rKnob, rKnob * 2, rKnob * 2);
    g.setColour (isMouseOverOrDragging() && on ? theme::textDim : theme::outline);
    g.drawEllipse (c.x - rKnob, c.y - rKnob, rKnob * 2, rKnob * 2, 1.0f);

    const float pr = rKnob - 3.0f;
    g.setColour (on ? theme::bright : theme::textDim);
    g.drawLine (c.x, c.y, c.x + pr * std::sin (angle), c.y - pr * std::cos (angle), 3.0f);
}

void Dial::mouseDown (const juce::MouseEvent&)
{
    if (! isEnabled()) return;
    dragStart = value;
    dragging = false;
}

void Dial::mouseDrag (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    if (! dragging && onGestureStart) onGestureStart();
    dragging = true;
    // a full turn of one side is ~180 px of travel; Shift moves one step per 6 px
    const double stepsPerSide = step > 0.0 ? juce::jmax (maxValue - home, home - minValue) / step : 100.0;
    double stepsPerPixel = juce::jmax (0.25, stepsPerSide / 180.0);
    if (e.mods.isShiftDown()) stepsPerPixel = 1.0 / 6.0;
    const double steps = std::round (-e.getDistanceFromDragStartY() * stepsPerPixel);
    double v = dragStart + steps * step;
    if (v < minValue) v = minValue;
    if (v > maxValue) v = maxValue;
    setValue (v, true);
}

void Dial::mouseUp (const juce::MouseEvent&)
{
    if (dragging && onGestureEnd) onGestureEnd();
    dragging = false;
    repaint();
}

void Dial::mouseDoubleClick (const juce::MouseEvent&)
{
    if (isEnabled()) setValue (home, true);
}

void Dial::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    if (! isEnabled()) return;
    const float delta = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
    int ticks = 0;
    if (! w.isSmooth)
    {
        // a mouse wheel: one notch is one step, however small the reported delta
        ticks = delta > 0.0f ? 1 : delta < 0.0f ? -1 : 0;
        wheelAccum = 0.0;
    }
    else
    {
        wheelAccum += delta;
        while (wheelAccum >= 0.12)  { ++ticks; wheelAccum -= 0.12; }
        while (wheelAccum <= -0.12) { --ticks; wheelAccum += 0.12; }
    }
    if (ticks != 0) setValue (juce::jlimit (minValue, maxValue, value + ticks * step), true);
}
