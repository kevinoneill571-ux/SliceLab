// SliceLabCalibrate: checks the Drums page's Analog machine against recordings of real hardware.
//
//   SliceLabCalibrate kit <folder>       writes the MIDI files and TAKES.md (what to record)
//   SliceLabCalibrate compare <folder>   compares the recordings in <folder> with SliceLab, writes REPORT.md

#include "../Source/Calibration.h"
#include <juce_events/juce_events.h>
#include <iostream>

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String cmd = argc > 1 ? argv[1] : "";
    const juce::File folder = argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File();
    if ((cmd != "kit" && cmd != "compare") || folder == juce::File())
    {
        std::cout << "usage:\n  SliceLabCalibrate kit <folder>       write the MIDI files and TAKES.md\n"
                     "  SliceLabCalibrate compare <folder>   compare recordings with SliceLab, write REPORT.md\n";
        return 2;
    }
    if (cmd == "kit")
    {
        const auto r = calib::writeKit (folder);
        std::cout << (r.wasOk() ? "Kit written to " + folder.getFullPathName() + " (read TAKES.md)" : r.getErrorMessage()) << "\n";
        return r.wasOk() ? 0 : 1;
    }
    std::cout << calib::compare (folder);
    return 0;
}
