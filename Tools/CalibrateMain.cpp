// SliceLabCalibrate: checks the Drums page's machines against recordings of real hardware.
//
//   SliceLabCalibrate kit <folder> [analog|hybrid]       writes the MIDI files and TAKES.md (what to record)
//   SliceLabCalibrate compare <folder> [analog|hybrid]   compares the recordings in <folder> with SliceLab, writes REPORT.md
//   SliceLabCalibrate replay-midi <input.mid> <output.wav> <drum-channel> [voice-id] [--rd9]
//
// The machine defaults to analog.

#include "../Source/Calibration.h"
#include "../Source/PluginProcessor.h"
#include <juce_events/juce_events.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
    juce::Result replayMidi (const juce::File& input, const juce::File& output, int channel, int stemVoice, bool rd9)
    {
        if (output.exists() || ! output.hasFileExtension ("wav"))
            return juce::Result::fail ("Choose a new .wav output file.");

        juce::FileInputStream source (input);
        juce::MidiFile file;
        int format = 0;
        if (! source.openedOk() || ! file.readFrom (source, false, &format) || format > 1)
            return juce::Result::fail ("Expected a readable format 0 or 1 MIDI file.");
        file.convertTimestampTicksToSeconds();

        constexpr int sampleRate = 48000, blockSize = 512;
        const double frames = file.getLastTimestamp() * sampleRate;
        if (! std::isfinite (frames) || frames < 0.0
            || frames > std::numeric_limits<int>::max() - sampleRate - blockSize)
            return juce::Result::fail ("MIDI file duration is out of range.");

        juce::MidiMessageSequence events;
        for (int track = 0; track < file.getNumTracks(); ++track)
            events.addSequence (*file.getTrack (track), 0.0);

        juce::TemporaryFile temporary (output);
        std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream();
        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions{}.withSampleRate (sampleRate)
            .withNumChannels (2).withBitsPerSample (32)
            .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        auto writer = wav.createWriterFor (stream, options);
        if (writer == nullptr) return juce::Result::fail ("Cannot create the replay WAV.");

        SliceLabProcessor processor;
        processor.drumChannel.store (channel);
        if (rd9)
        {
            processor.apvts.getParameter ("drum_hybrid")->setValueNotifyingHost (1.0f);
            processor.apvts.getParameter ("drum_rd9_midi_map")->setValueNotifyingHost (1.0f);
        }
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        if (stemVoice >= 0) processor.setStemTap (true, blockSize);
        juce::AudioBuffer<float> audio (2, blockSize);
        juce::MidiBuffer midi;
        const int totalFrames = (int) std::lround (frames) + sampleRate;
        int event = 0;
        for (int start = 0; start < totalFrames; start += blockSize)
        {
            const int count = std::min (blockSize, totalFrames - start);
            audio.setSize (2, count, false, false, true);
            midi.clear();
            while (const auto* item = events.getEventPointer (event))
            {
                const auto& message = item->message;
                const int offset = (int) std::lround (sampleRate * message.getTimeStamp()) - start;
                if (offset >= count) break;
                if (! message.isMetaEvent()) midi.addEvent (message, offset);
                ++event;
            }
            processor.processBlock (audio, midi);
            if (stemVoice >= 0)
            {
                const int left = 2 * (SliceLabProcessor::stemDrumVoice0 + stemVoice);
                const auto& stems = processor.getStemBlock();
                audio.copyFrom (0, 0, stems, left, 0, count);
                audio.copyFrom (1, 0, stems, left + 1, 0, count);
            }
            if (! writer->writeFromAudioSampleBuffer (audio, 0, count))
                return juce::Result::fail ("Could not write the replay WAV.");
        }
        if (! writer->flush()) return juce::Result::fail ("Could not flush the replay WAV.");
        writer.reset();
        if (! temporary.overwriteTargetFileWithTemporary())
            return juce::Result::fail ("Could not save the replay WAV.");

        for (int voice = 0; voice < DrumSynth::numVoices; ++voice)
            if (const auto hits = processor.getDrumHitCount (voice); hits > 0)
                std::cout << processor.drumVoiceName (voice) << " hits " << hits << "\n";
        return juce::Result::ok();
    }
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String cmd = argc > 1 ? argv[1] : "";
    const bool rd9 = cmd == "replay-midi" && argc > 5 && std::string_view (argv[argc - 1]) == "--rd9";
    const int replayArgs = argc - (rd9 ? 1 : 0);
    if (cmd == "replay-midi" && (replayArgs == 5 || replayArgs == 6))
    {
        int channel = 0;
        const std::string_view text (argv[4]);
        const auto [end, error] = std::from_chars (text.data(), text.data() + text.size(), channel);
        if (error != std::errc{} || end != text.data() + text.size() || channel < 1 || channel > 16)
        {
            std::cerr << "Drum MIDI channel must be an integer from 1 to 16.\n";
            return 2;
        }
        int voice = -1;
        if (replayArgs == 6)
        {
            for (int v = 0; v < DrumSynth::numVoices; ++v)
                if (calib::fileId (rd9 ? calib::Machine::hybrid : calib::Machine::analog, v) == argv[5])
                    voice = v;
            if (voice < 0)
            {
                std::cerr << "Unknown drum voice ID. Use an ID such as bd, sd, oh, or ch.\n";
                return 2;
            }
        }
        const auto cwd = juce::File::getCurrentWorkingDirectory();
        const auto result = replayMidi (cwd.getChildFile (argv[2]), cwd.getChildFile (argv[3]), channel, voice, rd9);
        if (result.failed()) std::cerr << result.getErrorMessage() << "\n";
        return result.wasOk() ? 0 : 1;
    }
    const juce::File folder = argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]) : juce::File();
    const juce::String which = argc > 3 ? juce::String (argv[3]).toLowerCase() : "analog";
    if ((cmd != "kit" && cmd != "compare") || folder == juce::File() || (which != "analog" && which != "hybrid"))
    {
        std::cout << "usage:\n  SliceLabCalibrate kit <folder> [analog|hybrid]       write the MIDI files and TAKES.md\n"
                     "  SliceLabCalibrate compare <folder> [analog|hybrid]   compare recordings with SliceLab, write REPORT.md\n"
                     "  SliceLabCalibrate replay-midi <input.mid> <output.wav> <drum-channel> [voice-id] [--rd9]\n";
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
