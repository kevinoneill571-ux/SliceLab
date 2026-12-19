// Headless checks for the chop / process engine, the processor and the editor. Each group of
// tests is in its own file (Tests/Tests*.cpp), so changing one rebuilds just that file.
#include "TestCommon.h"

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    // With no arguments, every group runs, in this order. Naming groups runs just those
    // ("SliceLabTests transport"), for a quick look at one area; the full run is the test.
    const std::pair<const char*, void (*)()> groups[] = {
        { "engine", testEngine },
        { "processor", testProcessor },
        { "recording", testRecordingSafety },
        { "sampling", testSampling },
        { "bass", testBass },
        { "drums", testDrums },
        { "stems", testStems },
        { "hybrid", testHybridDrums },
        { "calibration", testCalibrationKit },
        { "editor", testEditorParts },
        { "transport", testTransport },
        { "mailbox", testMailbox },
    };
    int ran = 0;
    for (const auto& [name, run] : groups)
    {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; ++i) wanted = wanted || juce::String (argv[i]) == name;
        if (! wanted) continue;
        run();
        ++ran;
    }
    if (ran == 0)
    {
        std::cout << "No such test group. The groups are:";
        for (const auto& group : groups) std::cout << " " << group.first;
        std::cout << "\n";
        return 2;
    }

    std::cout << (failures == 0 ? "\nALL PASSED\n" : "\nFAILURES: " + std::to_string (failures) + "\n");
    return failures == 0 ? 0 : 1;
}
