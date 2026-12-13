#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/** Colours, fonts and LookAndFeel for the MPC-style sample editor look. */
namespace theme
{
    const juce::Colour chassis    { 0xff121315 };
    const juce::Colour screen     { 0xff1c1e22 };
    const juce::Colour header     { 0xff24272c };
    const juce::Colour bar        { 0xff191b1f };
    const juce::Colour padPanel   { 0xff18191c };
    const juce::Colour control    { 0xff2b2f36 };
    const juce::Colour outline    { 0xff444a53 };
    const juce::Colour divider    { 0xff33373e };
    const juce::Colour text       { 0xffe6eaee };
    const juce::Colour textSoft   { 0xffc9ced6 };
    const juce::Colour textDim    { 0xff8e959e };
    const juce::Colour red        { 0xffe5203a };
    const juce::Colour orange     { 0xfff0a020 };   // focused data field
    const juce::Colour pale       { 0xffd3ebf1 };   // active pill / segment
    const juce::Colour paleText   { 0xff1d3a44 };

    const juce::Colour waveOut    { 0xff1f4f5c };   // waveform area outside any slice
    const juce::Colour waveBg     { 0xff2b6c7d };
    const juce::Colour waveSel    { 0xff3f95ab };   // selected slice
    const juce::Colour wave       { 0xffc4f1fb };
    const juce::Colour marker     { 0xff63e463 };   // slice lines and tags
    const juce::Colour lfo        { 0xff38d6e0 };   // the Bass LFO 1 and what it moves
    const juce::Colour lfo2       { 0xffb48cff };   // the Bass LFO 2
    const juce::Colour green      { 0xff3fbf5a };   // the master Play button
    const juce::Colour greenText  { 0xff0f2a14 };
    const juce::Colour markerText { 0xff10300f };
    const juce::Colour endTab     { 0xffe8336d };

    const juce::Colour padBody    { 0xff0c0c0e };
    const juce::Colour ledEmpty   { 0xffe5203a };   // no sample assigned
    const juce::Colour ledHas     { 0xfff5c400 };
    const juce::Colour ledSel     { 0xff63e463 };
    const juce::Colour ledHit     { 0xffffffff };   // just hit
    const juce::Colour bankShow   { 0xff63e463 };   // bank being displayed
    const juce::Colour bankHit    { 0xff2f8cff };   // a key played a pad in a hidden bank

    inline juce::Font font (float height, bool bold = false)
    {
        return juce::Font (juce::FontOptions ("Avenir Next Condensed", bold ? "Demi Bold" : "Medium", height));
    }

    class LookAndFeel : public juce::LookAndFeel_V4
    {
    public:
        LookAndFeel()
        {
            setColourScheme ({ screen, header, header, outline, text, red, juce::Colours::white, control, text });
            setColour (juce::TextEditor::backgroundColourId, header);
            setColour (juce::TextEditor::outlineColourId, orange);
            setColour (juce::TextEditor::focusedOutlineColourId, orange);
            setColour (juce::TextEditor::textColourId, juce::Colours::white);
            setColour (juce::TextEditor::highlightColourId, waveSel);
            setColour (juce::CaretComponent::caretColourId, orange);
            setColour (juce::PopupMenu::backgroundColourId, header);
            setColour (juce::PopupMenu::highlightedBackgroundColourId, waveSel);
            setColour (juce::PopupMenu::textColourId, text);
            setColour (juce::Label::textColourId, text);
            setColour (juce::TooltipWindow::backgroundColourId, header);
        }

        /** Buttons: flat dark, or pale when toggled on (like LINK SLICES). Buttons with the
            "redToggle" property show a red outline when on (pad bank buttons); "solidRed" ones turn
            solid red (Rec). */
        void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                                   bool highlighted, bool down) override
        {
            const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
            const bool on = b.getToggleState();

            if (b.getProperties().contains ("primary"))
            {
                g.setColour (down ? red.darker (0.3f) : highlighted ? red.brighter (0.15f) : red);
                g.fillRoundedRectangle (r, 3.0f);
                return;
            }

            // the master transport: Play always green, Rec always red (dimmed while unavailable)
            if (b.getProperties().contains ("masterGreen") || b.getProperties().contains ("masterRed"))
            {
                auto c = b.getProperties().contains ("masterGreen") ? green : red;
                if (on) c = c.brighter (0.25f);
                if (! b.isEnabled()) c = c.withMultipliedSaturation (0.45f).withMultipliedBrightness (0.45f);
                g.setColour (down ? c.darker (0.3f) : highlighted ? c.brighter (0.12f) : c);
                g.fillRoundedRectangle (r, 3.0f);
                return;
            }

            if (on && b.getProperties().contains ("solidRed"))
            {
                g.setColour (down ? red.darker (0.3f) : red);
                g.fillRoundedRectangle (r, 3.0f);
                return;
            }

            if (on && b.getProperties().contains ("redToggle"))
            {
                g.setColour (red.withAlpha (0.12f));
                g.fillRoundedRectangle (r, 3.0f);
                g.setColour (red);
                g.drawRoundedRectangle (r, 3.0f, 1.2f);
                return;
            }

            if (on)
            {
                g.setColour (down ? pale.darker (0.15f) : pale);
                g.fillRoundedRectangle (r, 3.0f);
                return;
            }

            g.setColour (down ? juce::Colour (0xff3a3f47) : highlighted ? juce::Colour (0xff33373e) : control);
            g.fillRoundedRectangle (r, 3.0f);
            g.setColour (outline);
            g.drawRoundedRectangle (r, 3.0f, 1.0f);
        }

        juce::Font getTextButtonFont (juce::TextButton&, int h) override
        {
            return font (juce::jmin (15.0f, (float) h * 0.55f), true);
        }

        void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
        {
            const bool on = b.getToggleState();
            g.setFont (getTextButtonFont (b, b.getHeight()));
            juce::Colour c = b.getProperties().contains ("masterGreen") ? greenText.withAlpha (b.isEnabled() ? 1.0f : 0.6f)
                           : b.getProperties().contains ("masterRed") ? juce::Colours::white.withAlpha (b.isEnabled() ? 1.0f : 0.6f)
                           : ! b.isEnabled() ? textDim
                           : b.getProperties().contains ("primary") || (on && b.getProperties().contains ("solidRed")) ? juce::Colours::white
                           : on ? (b.getProperties().contains ("redToggle") ? red : paleText)
                                : text;
            g.setColour (c);
            g.drawFittedText (b.getButtonText().toUpperCase(), b.getLocalBounds().reduced (4, 1),
                              juce::Justification::centred, 2, 1.0f);
        }

        juce::Font getPopupMenuFont() override { return font (16.0f); }
        juce::Font getLabelFont (juce::Label& l) override { return l.getFont(); }
    };
}
