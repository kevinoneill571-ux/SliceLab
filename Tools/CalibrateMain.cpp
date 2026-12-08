// SliceLabCalibrate: checks the Drums page's machines against recordings of real hardware.
//
//   SliceLabCalibrate kit <folder> [analog|hybrid]       writes the MIDI files and TAKES.md (what to record)
//   SliceLabCalibrate compare <folder> [analog|hybrid]   compares the recordings in <folder> with SliceLab, writes REPORT.md
//
// The machine defaults to analog.

#include "../Source/Calibration.h"
#include <juce_events/juce_events.h>
#include <iostream>

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String cmd = argc > 1 ? argv[1] : "";
    const juce::File folder = argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File();
    const juce::String which = argc > 3 ? juce::String (argv[3]).toLowerCase() : "analog";
    if ((cmd != "kit" && cmd != "compare") || folder == juce::File() || (which != "analog" && which != "hybrid"))
    {
        std::cout << "usage:\n  SliceLabCalibrate kit <folder> [analog|hybrid]       write the MIDI files and TAKES.md\n"
                     "  SliceLabCalibrate compare <folder> [analog|hybrid]   compare recordings with SliceLab, write REPORT.md\n";
        return 2;
    }
    const auto machine = which == "hybrid" ? calib::Machine::hybrid : calib::Machine::analog;
    if (cmd == "kit")
    {
        const auto r = calib::writeKit (folder, machine);
        std::cout << (r.wasOk() ? "Kit written to " + folder.getFullPathName() + " (read TAKES.md)" : r.getErrorMessage()) << "\n";
        return r.wasOk() ? 0 : 1;
    }
    std::cout << calib::compare (folder, machine);
    return 0;
}
