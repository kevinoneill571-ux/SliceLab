#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <map>
#include <vector>

/** Colours, fonts and LookAndFeel for the MPC-style sample editor look.

    The look comes in skins (Studio Dark, Ivory Hardware, Phosphor ...). The colours, font and
    corner rounding below are the current skin's: theme::reskin() switches them all, in every open
    SliceLab window, and remembers the choice for next time. Code reads them when it paints, so it
    always draws with the current skin. */
namespace theme
{
    // Every skin colour, in the order clashes are resolved (see applySkin), with Studio Dark's value.
    #define SLICELAB_THEME_COLOURS(X) \
        X (text,       0xffe6eaee)   \
        X (textSoft,   0xffc9ced6)   \
        X (textDim,    0xff8e959e)   \
        X (bright,     0xffffffff)   /* the strongest text: values, selected things */ \
        X (red,        0xffe5203a)   /* Rec, primary buttons, knob arcs */ \
        X (redText,    0xffffffff)   /* text on red */ \
        X (orange,     0xfff0a020)   /* focused data field */ \
        X (pale,       0xffd3ebf1)   /* active pill / segment */ \
        X (paleText,   0xff1d3a44)   \
        X (marker,     0xff63e463)   /* slice lines and tags */ \
        X (markerText, 0xff10300f)   \
        X (green,      0xff3fbf5a)   /* the master Play button */ \
        X (greenText,  0xff0f2a14)   \
        X (lfo,        0xff38d6e0)   /* the Bass LFO 1 and what it moves */ \
        X (lfo2,       0xffb48cff)   /* the Bass LFO 2 */ \
        X (endTab,     0xffe8336d)   \
        X (chassis,    0xff121315)   \
        X (screen,     0xff1c1e22)   \
        X (header,     0xff24272c)   \
        X (bar,        0xff191b1f)   \
        X (padPanel,   0xff18191c)   \
        X (control,    0xff2b2f36)   \
        X (outline,    0xff444a53)   \
        X (divider,    0xff33373e)   \
        X (waveOut,    0xff1f4f5c)   /* waveform area outside any slice */ \
        X (waveBg,     0xff2b6c7d)   \
        X (waveSel,    0xff3f95ab)   /* selected slice */ \
        X (wave,       0xffc4f1fb)   \
        X (padBody,    0xff0c0c0e)   \
        X (ledEmpty,   0xffe5203a)   /* no sample assigned */ \
        X (ledHas,     0xfff5c400)   \
        X (ledSel,     0xff63e463)   \
        X (ledHit,     0xffffffff)   /* just hit */ \
        X (bankShow,   0xff63e463)   /* bank being displayed */ \
        X (bankHit,    0xff2f8cff)   /* a key played a pad in a hidden bank */

    #define SLICELAB_THEME_DECLARE(name, argb) inline juce::Colour name { (juce::uint32) argb };
    SLICELAB_THEME_COLOURS (SLICELAB_THEME_DECLARE)
    #undef SLICELAB_THEME_DECLARE

    /** One skin's colours. Unset ones keep Studio Dark's. */
    struct Palette
    {
        #define SLICELAB_THEME_FIELD(name, argb) juce::Colour name { (juce::uint32) argb };
        SLICELAB_THEME_COLOURS (SLICELAB_THEME_FIELD)
        #undef SLICELAB_THEME_FIELD
    };

    struct Skin
    {
        juce::String name, blurb;
        Palette c;
        juce::String fontName { "Avenir Next Condensed" }, fontStyle { "Medium" }, boldStyle { "Demi Bold" };
        float fontHeight = 1.0f;   // scales every font size
        float fontWidth = 1.0f;    // horizontal squeeze, so wider typefaces fit the layout
        float corners = 1.0f;      // scales every corner radius (0 = square)
        bool light = false;        // light background, dark text
    };

    // the current skin's type and shape
    inline juce::String fontName { "Avenir Next Condensed" }, fontStyle { "Medium" }, boldStyle { "Demi Bold" };
    inline float fontHeight = 1.0f, fontWidth = 1.0f, corners = 1.0f;
    inline bool light = false;

    /** All the skins, Studio Dark first. */
    const std::vector<Skin>& skins();
    int currentSkin();

    /** Sets the theme to skin `index` (colours, font, corners), without touching any window. */
    void applySkin (int index);

    /** Switches to skin `index` in every open SliceLab window, and saves it as the skin to start with. */
    void reskin (int index);

    /** The skin saved by the last reskin() (Studio Dark at first). */
    int savedSkin();

    /** Put one first in a window's members: it sets the saved skin before the other members
        pick up their colours. */
    struct StartWithSavedSkin
    {
        StartWithSavedSkin() { if (savedSkin() != currentSkin()) applySkin (savedSkin()); }
    };

    /** While reskin() runs: the new skin's version of a colour copied from the old skin, so
        components can update colours they keep (call it from lookAndFeelChanged()). Otherwise
        returns the colour unchanged. */
    juce::Colour remap (juce::Colour);

    inline float corner (float radius) { return radius * corners; }

    /** Larger text, for the touch layout on a small screen (the editor's setTouchLayout sets it). */
    inline bool largeText = false;

    /** A font size with largeText taken into account: small text (14 and under) grows by 4, which
        is a third at 12; the boost tapers off to nothing at 26, where text is already big. */
    inline float textSize (float height)
    {
        if (! largeText) return height;
        return height + 4.0f * juce::jlimit (0.0f, 1.0f, (26.0f - height) / 12.0f);
    }

    inline juce::Font font (float height, bool bold = false)
    {
        return juce::Font (juce::FontOptions (fontName, bold ? boldStyle : fontStyle, textSize (height) * fontHeight)
                               .withHorizontalScale (fontWidth));
    }

    /** Resizes the text of labels that were given a font when made, after largeText changes. */
    inline void refreshLabelFonts (juce::Component& comp)
    {
        if (auto* l = dynamic_cast<juce::Label*> (&comp))
        {
            auto& props = l->getProperties();
            // the size it was made with, before any boost
            if (! props.contains ("baseFontHeight")) props.set ("baseFontHeight", l->getFont().getHeight() / fontHeight);
            const auto base = (float) (double) props["baseFontHeight"];
            l->setFont (l->getFont().withHeight (textSize (base) * fontHeight));
        }
        for (auto* child : comp.getChildren()) refreshLabelFonts (*child);
    }

    /** A control's colour while hovered or pressed: lighter on dark skins, darker on light ones. */
    inline juce::Colour hover (juce::Colour c, bool down)
    {
        return light ? c.darker (down ? 0.16f : 0.07f) : c.brighter (down ? 0.22f : 0.12f);
    }

    class LookAndFeel : public juce::LookAndFeel_V4
    {
    public:
        LookAndFeel() { refreshColours(); }

        /** Takes up the current skin's colours (reskin() calls it). */
        void refreshColours()
        {
            setColourScheme ({ screen, header, header, outline, text, red, bright, control, text });
            setColour (juce::TextEditor::backgroundColourId, header);
            setColour (juce::TextEditor::outlineColourId, orange);
            setColour (juce::TextEditor::focusedOutlineColourId, orange);
            setColour (juce::TextEditor::textColourId, bright);
            setColour (juce::TextEditor::highlightColourId, waveSel);
            setColour (juce::CaretComponent::caretColourId, orange);
            setColour (juce::PopupMenu::backgroundColourId, header);
            setColour (juce::PopupMenu::highlightedBackgroundColourId, waveSel);
            setColour (juce::PopupMenu::textColourId, text);
            setColour (juce::Label::textColourId, text);
            setColour (juce::TooltipWindow::backgroundColourId, header);
        }

        /** Buttons: flat, or pale when toggled on (like LINK SLICES). Buttons with the
            "redToggle" property show a red outline when on (pad bank buttons); "solidRed" ones turn
            solid red (Rec). */
        void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                                   bool highlighted, bool down) override
        {
            const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
            const float rad = corner (3.0f);
            const bool on = b.getToggleState();

            if (b.getProperties().contains ("primary"))
            {
                g.setColour (down ? red.darker (0.3f) : highlighted ? red.brighter (0.15f) : red);
                g.fillRoundedRectangle (r, rad);
                return;
            }

            // the master transport: Play always green, Rec always red (dimmed while unavailable)
            if (b.getProperties().contains ("masterGreen") || b.getProperties().contains ("masterRed"))
            {
                auto c = b.getProperties().contains ("masterGreen") ? green : red;
                if (on) c = c.brighter (0.25f);
                if (! b.isEnabled()) c = c.withMultipliedSaturation (0.45f).withMultipliedBrightness (light ? 0.9f : 0.45f).withMultipliedAlpha (light ? 0.5f : 1.0f);
                g.setColour (down ? c.darker (0.3f) : highlighted ? c.brighter (0.12f) : c);
                g.fillRoundedRectangle (r, rad);
                return;
            }

            if (on && b.getProperties().contains ("solidRed"))
            {
                g.setColour (down ? red.darker (0.3f) : red);
                g.fillRoundedRectangle (r, rad);
                return;
            }

            if (on && b.getProperties().contains ("redToggle"))
            {
                g.setColour (red.withAlpha (0.12f));
                g.fillRoundedRectangle (r, rad);
                g.setColour (red);
                g.drawRoundedRectangle (r, rad, 1.2f);
                return;
            }

            if (on)
            {
                g.setColour (down ? pale.darker (0.15f) : pale);
                g.fillRoundedRectangle (r, rad);
                return;
            }

            g.setColour (down || highlighted ? hover (control, down) : control);
            g.fillRoundedRectangle (r, rad);
            g.setColour (outline);
            g.drawRoundedRectangle (r, rad, 1.0f);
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
                           : b.getProperties().contains ("masterRed") ? redText.withAlpha (b.isEnabled() ? 1.0f : 0.6f)
                           : ! b.isEnabled() ? textDim
                           : b.getProperties().contains ("primary") || (on && b.getProperties().contains ("solidRed")) ? redText
                           : on ? (b.getProperties().contains ("redToggle") ? red : paleText)
                                : text;
            g.setColour (c);
            g.drawFittedText (b.getButtonText().toUpperCase(), b.getLocalBounds().reduced (4, 1),
                              juce::Justification::centred, 2, 1.0f);
        }

        juce::Font getPopupMenuFont() override { return font (16.0f); }

        /** Menu items at least this tall (a host option, for touch screens); 0: as they are. */
        int minimumMenuItemHeight = 0;

        void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardHeight,
                                        int& width, int& height) override
        {
            LookAndFeel_V4::getIdealPopupMenuItemSize (text, isSeparator, standardHeight, width, height);
            if (! isSeparator) height = juce::jmax (height, minimumMenuItemHeight);
        }
        juce::Font getLabelFont (juce::Label& l) override { return l.getFont(); }
    };

    /** The skin switcher: < Skin name >. The arrows step through the skins, the name opens a list.
        Every SliceLab window takes up the new skin at once. */
    class SkinPicker : public juce::Component,
                       public juce::SettableTooltipClient
    {
    public:
        SkinPicker();
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;

    private:
        int partAt (int x) const;   // -1 left arrow, 0 name, 1 right arrow
        int hot = 2;
    };
}
