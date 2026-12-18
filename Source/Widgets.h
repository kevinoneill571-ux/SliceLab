#pragma once

#include "Theme.h"
#include <functional>

/** MPC-style data field: a small uppercase label over a big value.
    Click to select it (orange outline), drag up/down or scroll to change it
    (hold Shift for fine steps), double-click to type a value. Fields with
    choices open a menu on click, like the MPC's dropdown fields. */
class DataField : public juce::Component,
                  public juce::SettableTooltipClient
{
public:
    explicit DataField (const juce::String& label = {});
    ~DataField() override;

    void setLabel (const juce::String& l) { label = l; repaint(); }
    const juce::String& getLabel() const noexcept { return label; }
    void setRange (double minimum, double maximum, double step);
    void setChoices (const juce::StringArray& items);
    void setValue (double v, bool notify = false);
    double getValue() const noexcept { return value; }
    bool isDragging() const noexcept { return dragging; }

    /** Units per pixel of vertical drag (0 = automatic). */
    void setDragScale (double unitsPerPixel) { dragScale = unitsPerPixel; }
    /** Units per scroll step (0 = automatic). */
    void setWheelStep (double units) { wheelStep = units; }
    /** When true the wheel only changes the value after the field has been clicked
        (selected); before that, scrolling passes through to the page. */
    void setWheelNeedsClick (bool b) { wheelNeedsClick = b; }
    bool isActive() const noexcept { return activeField == this; }

    std::function<juce::String (double)> textFromValue;
    std::function<double (const juce::String&)> valueFromText;
    std::function<void()> onChange, onGestureStart, onGestureEnd;
    /** Puts the value back to its default (an encoder's push on the panel); none = the field has no reset. */
    std::function<void()> onReset;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** What the field shows (its choice, or its value as text). */
    juce::String getText() const;

private:
    double snap (double v) const;
    void makeActive();
    void showEditor();
    void closeEditor (bool apply);
    void showMenu();

    static DataField* activeField;

    juce::String label;
    juce::StringArray choices;
    double value = 0.0, minValue = 0.0, maxValue = 1.0, interval = 0.0;
    double dragScale = 0.0, wheelStep = 0.0, dragStartValue = 0.0, wheelAccum = 0.0;
    bool dragging = false, moved = false, wheelNeedsClick = false;
    std::unique_ptr<juce::TextEditor> editor;
};

/** Row of mutually exclusive options (MANUAL | THRESHOLD | REGIONS | BPM). */
class SegmentedControl : public juce::Component,
                         public juce::SettableTooltipClient
{
public:
    explicit SegmentedControl (const juce::StringArray& items);
    /** New buttons (the selection stays, within them). */
    void setItems (const juce::StringArray& newItems);

    int getSelected() const noexcept { return selected; }
    void setSelected (int index, bool notify = false);
    std::function<void (int)> onChange;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    juce::StringArray items;
    int selected = 0;
};

/** Bottom-bar tab (CHOP / PAD / PROCESS) with the red marker on top when selected. */
class ModeTab : public juce::Button
{
public:
    explicit ModeTab (const juce::String& name);
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
};

/** Red-outlined SAMPLE box showing the loaded sample's name. Click to load. */
class SampleBox : public juce::Component,
                  public juce::SettableTooltipClient
{
public:
    SampleBox();
    void setSampleName (const juce::String& n) { name = n; repaint(); }
    void setCaption (const juce::String& c) { caption = c; repaint(); }
    void setPlaceholder (const juce::String& p) { placeholder = p; repaint(); }
    std::function<void()> onClick;

    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { repaint(); }

private:
    juce::String name, caption { "SAMPLE" }, placeholder { "Click to load, or drag a sample here" };
};

/** Small helper: a pale-when-on toggle "pill" (LINK SLICES, SNAP 0X ...). */
inline void makePill (juce::TextButton& b, const juce::String& tooltip = {})
{
    b.setClickingTogglesState (true);
    b.setTooltip (tooltip);
}

/** Draws the little down-arrow used by dropdown fields. */
void drawDropArrow (juce::Graphics&, juce::Rectangle<float> area, juce::Colour);

/** Rotary dial with its "home" value at 12 o'clock: turn right to go up, left to go down.
    The two halves can cover different amounts (tempo: 10%-100% on the left, 100%-200% on the right).
    Values move in whole steps counted from the home value. Drag up/down (Shift = fine) or
    scroll to turn it; double-click to go back home. */
class Dial : public juce::Component,
             public juce::SettableTooltipClient
{
public:
    Dial() { setMouseCursor (juce::MouseCursor::UpDownResizeCursor); }

    void setRange (double minimum, double home, double maximum, double step);
    void setValue (double v, bool notify = false);
    double getValue() const noexcept { return value; }
    double getHome() const noexcept { return home; }
    bool isDragging() const noexcept { return dragging; }

    std::function<void()> onChange, onGestureStart, onGestureEnd;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** -1 (fully left) .. 0 (12 o'clock) .. +1 (fully right). */
    double getTurn() const noexcept;

    /** A plain knob: the minimum is fully left and the arc grows from there (no 12 o'clock home
        mark). Double-click still goes back to the home value. */
    void setSweepFromMinimum (bool b) { sweepFromMinimum = b; repaint(); }
    void setArcColour (juce::Colour c) { arcColour = c; repaint(); }
    void lookAndFeelChanged() override { arcColour = theme::remap (arcColour); }

private:
    double snap (double v) const;

    double minValue = -1.0, home = 0.0, maxValue = 1.0, step = 1.0, value = 0.0;
    double dragStart = 0.0, wheelAccum = 0.0;
    bool dragging = false, sweepFromMinimum = false;
    juce::Colour arcColour { theme::red };
};
