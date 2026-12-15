#include "Theme.h"

namespace theme
{
namespace
{
    juce::Colour c (juce::uint32 argb) { return juce::Colour (argb); }

    std::vector<Skin> makeSkins()
    {
        std::vector<Skin> all;

        {   // today's look
            Skin s;
            s.name = "Studio Dark";
            s.blurb = "Graphite hardware, a teal screen and green slice lines";
            all.push_back (s);
        }
        {
            Skin s;
            s.name = "Ivory Hardware";
            s.blurb = "An 80s rack sampler: beige plastic, grey pads, a green-grey screen";
            s.light = true;
            s.corners = 0.7f;
            auto& p = s.c;
            p.text = c (0xff26231e); p.textSoft = c (0xff3d382f); p.textDim = c (0xff5a5446); p.bright = c (0xff0d0c0a);
            p.red = c (0xffc4441a); p.redText = c (0xffffffff); p.orange = c (0xff1d5f9e);
            p.pale = c (0xff26231e); p.paleText = c (0xffefeadf);
            p.marker = c (0xffb0431b); p.markerText = c (0xffffffff);
            p.green = c (0xff3f7d33); p.greenText = c (0xffffffff);
            p.lfo = c (0xff1f7a8c); p.lfo2 = c (0xff6a4fb0); p.endTab = c (0xffb8325c);
            p.chassis = c (0xffd9d3c4); p.screen = c (0xffc9c2b1); p.header = c (0xffcfc8b6); p.bar = c (0xffc4bca8);
            p.padPanel = c (0xffcbc4b2); p.control = c (0xffe8e3d7); p.outline = c (0xff8f8774); p.divider = c (0xffb1a993);
            p.waveOut = c (0xff98a68c); p.waveBg = c (0xffb2bf9f); p.waveSel = c (0xffd3dfbd); p.wave = c (0xff26321f);
            p.padBody = c (0xffa7a399); p.ledEmpty = c (0xffb9322a); p.ledHas = c (0xffe09a14); p.ledSel = c (0xff3f7d33);
            p.ledHit = c (0xffffffff); p.bankShow = c (0xff3f7d33); p.bankHit = c (0xff1d5f9e);
            all.push_back (s);
        }
        {
            Skin s;
            s.name = "Phosphor";
            s.blurb = "A monochrome green terminal: everything glows, nothing is rounded";
            s.fontName = "Menlo"; s.fontStyle = "Regular"; s.boldStyle = "Bold";
            s.fontHeight = 0.84f; s.fontWidth = 0.78f; s.corners = 0.0f;
            auto& p = s.c;
            p.text = c (0xff7dff9a); p.textSoft = c (0xff66e081); p.textDim = c (0xff4fc169); p.bright = c (0xffd6ffb0);
            p.red = c (0xffffb347); p.redText = c (0xff031006); p.orange = c (0xffeaffc4);
            p.pale = c (0xff6dff8c); p.paleText = c (0xff031006);
            p.marker = c (0xffc4ffa0); p.markerText = c (0xff031006);
            p.green = c (0xff7dff9a); p.greenText = c (0xff031006);
            p.lfo = c (0xff38e0c0); p.lfo2 = c (0xffb4ff6a); p.endTab = c (0xffffb347);
            p.chassis = c (0xff050805); p.screen = c (0xff071009); p.header = c (0xff0b170d); p.bar = c (0xff081109);
            p.padPanel = c (0xff061008); p.control = c (0xff0d1d10); p.outline = c (0xff2a7a39); p.divider = c (0xff174a22);
            p.waveOut = c (0xff061208); p.waveBg = c (0xff0b2410); p.waveSel = c (0xff15421e); p.wave = c (0xff7dff9a);
            p.padBody = c (0xff081409); p.ledEmpty = c (0xff1f5a2a); p.ledHas = c (0xff4fc169); p.ledSel = c (0xffd6ffb0);
            p.ledHit = c (0xffffffff); p.bankShow = c (0xffd6ffb0); p.bankHit = c (0xffffb347);
            all.push_back (s);
        }
        {
            Skin s;
            s.name = "Neon Night";
            s.blurb = "Deep indigo with magenta and cyan: club lighting, soft corners";
            s.fontName = "Futura"; s.fontStyle = "Condensed Medium"; s.boldStyle = "Condensed ExtraBold";
            s.corners = 2.2f;
            auto& p = s.c;
            p.text = c (0xffece8ff); p.textSoft = c (0xffcdc6f0); p.textDim = c (0xffa9a2d6); p.bright = c (0xffffffff);
            p.red = c (0xffff3d8b); p.redText = c (0xffffffff); p.orange = c (0xffffd23d);
            p.pale = c (0xff40e0ff); p.paleText = c (0xff07202a);
            p.marker = c (0xffff5fa0); p.markerText = c (0xffffffff);
            p.green = c (0xff3dffa8); p.greenText = c (0xff05261a);
            p.lfo = c (0xff40e0ff); p.lfo2 = c (0xffb48cff); p.endTab = c (0xffff7ad1);
            p.chassis = c (0xff0b0a1a); p.screen = c (0xff13112b); p.header = c (0xff1b1838); p.bar = c (0xff100e24);
            p.padPanel = c (0xff100e26); p.control = c (0xff221e44); p.outline = c (0xff3d3775); p.divider = c (0xff2a2557);
            p.waveOut = c (0xff17143a); p.waveBg = c (0xff271f5c); p.waveSel = c (0xff46309a); p.wave = c (0xff40e0ff);
            p.padBody = c (0xff0e0c22); p.ledEmpty = c (0xffff3d8b); p.ledHas = c (0xffffd23d); p.ledSel = c (0xff40e0ff);
            p.ledHit = c (0xffffffff); p.bankShow = c (0xff40e0ff); p.bankHit = c (0xffffd23d);
            all.push_back (s);
        }
        {
            Skin s;
            s.name = "Walnut & Amber";
            s.blurb = "A tape deck in a wooden case: dark walnut, cream labels, amber glow";
            s.corners = 1.3f;
            auto& p = s.c;
            p.text = c (0xfff3e2c4); p.textSoft = c (0xffdcc7a3); p.textDim = c (0xffc2a983); p.bright = c (0xfffff6e6);
            p.red = c (0xffe0483a); p.redText = c (0xffffffff); p.orange = c (0xffffb340);
            p.pale = c (0xffffb340); p.paleText = c (0xff2a1a05);
            p.marker = c (0xfff3e2c4); p.markerText = c (0xff2a1d14);
            p.green = c (0xff86bd5f); p.greenText = c (0xff142208);
            p.lfo = c (0xff6fd0c0); p.lfo2 = c (0xffc79bff); p.endTab = c (0xffe86a8a);
            p.chassis = c (0xff2a1d14); p.screen = c (0xff1a1410); p.header = c (0xff3a2a1e); p.bar = c (0xff22180f);
            p.padPanel = c (0xff231910); p.control = c (0xff3f2f22); p.outline = c (0xff6e5539); p.divider = c (0xff4a3826);
            p.waveOut = c (0xff1d1209); p.waveBg = c (0xff2e1e0f); p.waveSel = c (0xff503417); p.wave = c (0xffffb340);
            p.padBody = c (0xff1a120c); p.ledEmpty = c (0xffe0483a); p.ledHas = c (0xffffb340); p.ledSel = c (0xff86bd5f);
            p.ledHit = c (0xffffffff); p.bankShow = c (0xff86bd5f); p.bankHit = c (0xff6fd0c0);
            all.push_back (s);
        }
        {
            Skin s;
            s.name = "Graph Paper";
            s.blurb = "Light and flat: black lines, a mono typeface, one orange accent";
            s.light = true;
            s.fontName = "Menlo"; s.fontStyle = "Regular"; s.boldStyle = "Bold";
            s.fontHeight = 0.84f; s.fontWidth = 0.78f; s.corners = 0.0f;
            auto& p = s.c;
            p.text = c (0xff111111); p.textSoft = c (0xff333333); p.textDim = c (0xff595959); p.bright = c (0xff000000);
            p.red = c (0xffe83f12); p.redText = c (0xffffffff); p.orange = c (0xff1550ff);
            p.pale = c (0xff111111); p.paleText = c (0xffffffff);
            p.marker = c (0xffe83f12); p.markerText = c (0xffffffff);
            p.green = c (0xff111111); p.greenText = c (0xffffffff);
            p.lfo = c (0xff0a8a8a); p.lfo2 = c (0xff7a3cff); p.endTab = c (0xffd4145a);
            p.chassis = c (0xfff4f3ef); p.screen = c (0xffffffff); p.header = c (0xfff4f3ef); p.bar = c (0xffebe9e3);
            p.padPanel = c (0xffffffff); p.control = c (0xffffffff); p.outline = c (0xff1a1a1a); p.divider = c (0xffbdbab2);
            p.waveOut = c (0xfff4f3ef); p.waveBg = c (0xffffffff); p.waveSel = c (0xffe3ebff); p.wave = c (0xff111111);
            p.padBody = c (0xfff4f3ef); p.ledEmpty = c (0xffd0cec8); p.ledHas = c (0xff111111); p.ledSel = c (0xffe83f12);
            p.ledHit = c (0xff1550ff); p.bankShow = c (0xffe83f12); p.bankHit = c (0xff1550ff);
            all.push_back (s);
        }
        {
            Skin s;
            s.name = "Arctic";
            s.blurb = "Cool daylight: pale blue-grey panels, a navy waveform, rounded controls";
            s.light = true;
            s.fontName = "Avenir Next"; s.fontStyle = "Medium"; s.boldStyle = "Demi Bold";
            s.fontHeight = 0.94f; s.fontWidth = 0.84f; s.corners = 1.8f;
            auto& p = s.c;
            p.text = c (0xff1b2430); p.textSoft = c (0xff34404f); p.textDim = c (0xff536173); p.bright = c (0xff0b1118);
            p.red = c (0xffd61f38); p.redText = c (0xffffffff); p.orange = c (0xff2f6fff);
            p.pale = c (0xff1b2430); p.paleText = c (0xffffffff);
            p.marker = c (0xff1f8a5d); p.markerText = c (0xffffffff);
            p.green = c (0xff1f8a5d); p.greenText = c (0xffffffff);
            p.lfo = c (0xff0d8fa8); p.lfo2 = c (0xff7b4fd6); p.endTab = c (0xffd0346d);
            p.chassis = c (0xffdfe5ec); p.screen = c (0xfff3f6f9); p.header = c (0xffe8edf2); p.bar = c (0xffd4dbe3);
            p.padPanel = c (0xffe8edf2); p.control = c (0xffffffff); p.outline = c (0xffa3afbe); p.divider = c (0xffc3ccd7);
            p.waveOut = c (0xffd4e1ed); p.waveBg = c (0xffb9d0e4); p.waveSel = c (0xff8db3d6); p.wave = c (0xff1b4a73);
            p.padBody = c (0xffc9d2dc); p.ledEmpty = c (0xffd61f38); p.ledHas = c (0xffe8950f); p.ledSel = c (0xff1f8a5d);
            p.ledHit = c (0xffffffff); p.bankShow = c (0xff1f8a5d); p.bankHit = c (0xff2f6fff);
            all.push_back (s);
        }
        return all;
    }

    int current = 0;
    std::map<juce::uint32, juce::uint32> remapTable;

    /** The current colours in token order. */
    std::vector<juce::Colour*> tokens()
    {
        std::vector<juce::Colour*> t;
        #define SLICELAB_THEME_POINTER(name, argb) t.push_back (&name);
        SLICELAB_THEME_COLOURS (SLICELAB_THEME_POINTER)
        #undef SLICELAB_THEME_POINTER
        return t;
    }

    std::unique_ptr<juce::PropertiesFile> openSettings()
    {
        juce::PropertiesFile::Options o;
        o.applicationName = "SliceLab";
       #if JUCE_LINUX
        o.folderName = ".config/SliceLab";   // JUCE would otherwise make ~/SliceLab
       #else
        o.folderName = "SliceLab";
       #endif
        o.filenameSuffix = ".settings";
        o.osxLibrarySubFolder = "Application Support";
        return std::make_unique<juce::PropertiesFile> (o);
    }

    void reskinTree (juce::Component& comp)
    {
        // colours a component was given with setColour() and keeps
        auto& props = comp.getProperties();
        std::vector<std::pair<int, juce::Colour>> changes;
        for (int i = 0; i < props.size(); ++i)
        {
            const auto name = props.getName (i).toString();
            if (! name.startsWith ("jcclr_")) continue;
            const auto old = (juce::uint32) static_cast<int> (props.getValueAt (i));
            if (auto it = remapTable.find (old); it != remapTable.end())
                changes.emplace_back (name.substring (6).getHexValue32(), juce::Colour (it->second));
        }
        for (auto& [id, col] : changes) comp.setColour (id, col);

        if (auto* laf = dynamic_cast<LookAndFeel*> (&comp.getLookAndFeel())) laf->refreshColours();

        for (auto* child : comp.getChildren()) reskinTree (*child);
    }
}

const std::vector<Skin>& skins()
{
    static const std::vector<Skin> all = makeSkins();
    return all;
}

int currentSkin() { return current; }

void applySkin (int index)
{
    current = juce::jlimit (0, (int) skins().size() - 1, index);
    const auto& s = skins()[(size_t) current];

    #define SLICELAB_THEME_SET(name, argb) name = s.c.name;
    SLICELAB_THEME_COLOURS (SLICELAB_THEME_SET)
    #undef SLICELAB_THEME_SET

    // No two colours of a skin may be exactly equal, so a colour copied from one skin always
    // finds its partner in the next (see remap). A clash is moved by one step of blue: invisible.
    std::vector<juce::uint32> seen;
    for (auto* t : tokens())
    {
        auto argb = t->getARGB();
        while (std::find (seen.begin(), seen.end(), argb) != seen.end())
            argb = (argb & 0xffffff00) | ((argb & 0xff) >= 0x80 ? (argb & 0xff) - 1 : (argb & 0xff) + 1) % 256;
        *t = juce::Colour (argb);
        seen.push_back (argb);
    }

    fontName = s.fontName; fontStyle = s.fontStyle; boldStyle = s.boldStyle;
    fontHeight = s.fontHeight; fontWidth = s.fontWidth; corners = s.corners; light = s.light;
}

juce::Colour remap (juce::Colour col)
{
    if (auto it = remapTable.find (col.getARGB()); it != remapTable.end()) return juce::Colour (it->second);
    return col;
}

int savedSkin()
{
    return juce::jlimit (0, (int) skins().size() - 1, openSettings()->getIntValue ("skin", 0));
}

void reskin (int index)
{
    std::vector<juce::uint32> before;
    for (auto* t : tokens()) before.push_back (t->getARGB());

    applySkin (index);

    remapTable.clear();
    const auto after = tokens();
    for (size_t i = 0; i < before.size(); ++i)
        if (before[i] != after[i]->getARGB()) remapTable[before[i]] = after[i]->getARGB();

    auto& desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
        if (auto* top = desktop.getComponent (i))
        {
            reskinTree (*top);
            top->sendLookAndFeelChange();
            top->repaint();
        }
    remapTable.clear();

    if (auto settings = openSettings())
    {
        settings->setValue ("skin", current);
        settings->saveIfNeeded();
    }
}

//==============================================================================
SkinPicker::SkinPicker()
{
    setTooltip ("Skin: the look of SliceLab. The arrows step through the skins, click the name for the list.");
    setRepaintsOnMouseActivity (true);
}

int SkinPicker::partAt (int x) const
{
    if (x < 24) return -1;
    if (x >= getWidth() - 24) return 1;
    return 0;
}

void SkinPicker::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (control);
    g.fillRoundedRectangle (r, corner (3.0f));
    if (hot != 2)
    {
        auto part = getLocalBounds();
        auto hl = hot < 0 ? part.removeFromLeft (24) : hot > 0 ? part.removeFromRight (24) : part.reduced (24, 0);
        g.setColour (hover (control, false));
        g.fillRect (hl.reduced (0, 1));
    }
    g.setColour (outline);
    g.drawRoundedRectangle (r, corner (3.0f), 1.0f);

    // < and > arrows
    g.setColour (text);
    for (int side : { -1, 1 })
    {
        const float cx = side < 0 ? 12.0f : (float) getWidth() - 12.0f, cy = (float) getHeight() * 0.5f;
        juce::Path p;
        p.startNewSubPath (cx + 2.5f * (float) side * -1.0f, cy - 5.0f);
        p.lineTo (cx - 2.5f * (float) side * -1.0f, cy);
        p.lineTo (cx + 2.5f * (float) side * -1.0f, cy + 5.0f);
        g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    auto mid = getLocalBounds().reduced (24, 0);
    g.setFont (font (11.0f));
    g.setColour (textDim);
    g.drawText ("SKIN", mid.removeFromLeft (30), juce::Justification::centredLeft);
    g.setFont (font (14.0f, true));
    g.setColour (bright);
    g.drawFittedText (skins()[(size_t) currentSkin()].name.toUpperCase(), mid, juce::Justification::centred, 1, 0.8f);
}

void SkinPicker::mouseMove (const juce::MouseEvent& e)
{
    const int p = partAt (e.x);
    if (p != hot) { hot = p; repaint(); }
}

void SkinPicker::mouseExit (const juce::MouseEvent&)
{
    hot = 2;
    repaint();
}

void SkinPicker::mouseDown (const juce::MouseEvent& e)
{
    const int n = (int) skins().size();
    const int part = partAt (e.x);
    if (part != 0)
    {
        reskin ((currentSkin() + part + n) % n);
        return;
    }

    juce::PopupMenu m;
    for (int i = 0; i < n; ++i)
        m.addItem (i + 1, skins()[(size_t) i].name + "  -  " + skins()[(size_t) i].blurb, true, i == currentSkin());
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                     [] (int r) { if (r > 0) reskin (r - 1); });
}
}
