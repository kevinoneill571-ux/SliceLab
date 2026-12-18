#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/** Extras for an app that shows SliceLab's editor itself: SliceBox, the hardware sampler, which
    has no Finder, no Live to drag files onto, and SD cards and USB drives instead. The plugin and
    SliceLab's own app use none of them: everything here is off unless the host sets it. */
struct SliceLabHostOptions
{
    /** Takes samples to add to the library: each becomes a program, and the Edit page opens. */
    using AddSamples = std::function<void (const juce::Array<juce::File>&)>;

    /** Off: no Export button, so no stems or mix to write (for a host that keeps the music in its own
        projects instead). The export options below then do nothing. */
    bool showExport = true;

    /** Set: an Import button sits beside Export. Pressing it calls this; the host lets you pick
        samples (from an SD card, say) and hands them to `add`. */
    std::function<void (AddSamples add)> importSamples;

    /** Set: a Project button sits beside Import (or Export, or at the end). Pressing it calls this with the button,
        and the host shows its own menu there (New, Open, Save ...): SliceBox keeps its projects. */
    std::function<void (juce::Component& button)> projectMenu;
    /** Set: asked a few times a second; true marks the Project button (amber, with a dot) for
        changes that aren't saved yet. Keep it cheap. */
    std::function<bool()> projectHasChanges;

    /** Set: an FX button sits beside Project. Pressing it calls this, and the host shows its own
        effects (SliceBox's, on each instrument's sound; see SliceLabProcessor::ChannelHook). */
    std::function<void()> showEffects;

    /** Set: Export's folder button calls this instead of the system's folder chooser; the host
        passes the folder it picked to `use`. */
    std::function<void (std::function<void (const juce::File&)> use)> chooseExportFolder;

    /** Called when an export has written its files, with their folder (to finish writing them
        to an SD card, say). */
    std::function<void (const juce::File& folder)> exportWritten;

    /** Export's Grid tracks page offers the stems, the main mix, or both. The "drag onto Live" and
        "Show in Finder" buttons go. */
    bool exportMainMix = false;

    /** On the Edit page's Sample tab, the toolbar's Rec records from the audio input, as the page's own
        Record does; Rec again stops. (Elsewhere Rec records patterns, as always.) */
    bool recordSamplesFromToolbar = false;

    /** At least this tall, the items of SliceLab's popup menus and its combo boxes' lists (0: as they are). For
        a touch screen, where a finger needs more room than a mouse pointer. */
    int minimumMenuItemHeight = 0;

    /** Off: no Crate-Digger button on the Edit page (for a host without Crate-Digger). */
    bool showCrateDigger = true;

    /** Off: no skin picker in the toolbar (the host offers the skins somewhere else, with
        theme::skins() and theme::reskin()). */
    bool showSkinPicker = true;

    /** On: one Seq page in place of the Sequencer and Patterns pages. A strip of the 16 pattern
        slots runs along its top (tap one to show it; hold one, or right-click it, to copy, quantize
        or delete it), the pattern's lanes fill the rest, and a lane's name selects it: Pad steps
        then lets the pads program that lane's steps. */
    bool seqPageWithPatterns = false;

    /** Where the app's own audio interface settings are, as the Sampler page names them. */
    juce::String audioSettingsName = "Options > Audio/MIDI Settings";
};
