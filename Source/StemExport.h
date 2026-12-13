#pragma once

#include "PluginProcessor.h"

/** Stem export: every sound in SliceLab as its own WAV file, to drop onto audio tracks in Live.

    Two ways in:
    - Render pattern: offline, on a copy of the plugin, so it never touches what Live is playing.
      Renders the sequencer pattern for a number of bars at a tempo. "Loop-ready" wraps the tails
      that ring past the end back onto the start, so the files loop without a gap; "With tail"
      lets them ring out past the last bar instead.
    - Record from Live: armed, it records each sound while Live plays (so it catches the bass and
      anything else Live's MIDI plays) and stops when Live stops. Files start on the bar line.

    Files are WAV, 32-bit float (lossless for what SliceLab makes, and it can't clip) or 24-bit.
    Stems with no sound are left out. */
namespace stems
{
    using Stem = SliceLabProcessor::Stem;
    constexpr int mixIndex = SliceLabProcessor::StemCapture::mixIndex;

    struct Settings
    {
        bool song = false;          // Render the Grid page's song instead of a pattern (bars and ends are ignored)
        enum SongEnds { endsRingOut = 0, endsCut, endsLoopReady };
        int songStartBar = 0;       // Grid export: first bar (from 0)
        int songBars = 0;           // Grid export: how many bars (0 = the whole arrangement)
        int songEnds = endsRingOut;    // Grid export: let the last notes ring, cut them at the end, or wrap them to the start
        std::vector<int> songRows;  // Grid export: the Grid rows to play (empty = as they are, mutes and all)
        int pattern = 0;            // Render pattern: which pattern (0..15)
        int bars = 4;               // 1..64
        double bpm = 120.0;
        bool loopReady = true;      // else "with tail"
        bool drumsPerVoice = true;  // drums as one stem per voice, else one Drums stem
        bool mix = false;           // also write the full mix
        double sampleRate = 48000.0;
        int bitDepth = 32;          // 32 (float) or 24
        juce::File folder;          // the new folder for this export goes in here
        std::array<bool, SliceLabProcessor::numStems> skip {};   // stems unticked in the list
    };

    /** Is this stem part of an export with these settings (before checking it makes sound)? */
    bool usesStem (const Settings&, int stem);

    /** Stems the pattern plays (Render pattern), in list order. Message thread. */
    std::vector<int> patternStems (const SliceLabProcessor&, int pattern, bool drumsPerVoice);
    /** Stems the Grid page's song plays, in list order. */
    std::vector<int> songStems (const SliceLabProcessor&, bool drumsPerVoice);
    /** The stems one Grid row writes to (its instrument's file, or each drum voice's). */
    std::vector<int> rowStems (const SliceLabProcessor&, int row, bool drumsPerVoice);
    /** Stems that could sound while recording from Live, in list order. */
    std::vector<int> liveStems (const SliceLabProcessor&, bool drumsPerVoice, bool everyMachine = false);

    /** "01 Kick.wav" ... */
    juce::String fileNameFor (int order, const juce::String& stemName);

    /** A WAV writer for a new file (32-bit float or 24-bit). Null with `error` set if it can't. */
    std::unique_ptr<juce::AudioFormatWriter> createWavWriter (const juce::File&, double sampleRate, int bitDepth, juce::String& error);

    struct Result
    {
        juce::Array<juce::File> files;
        juce::File folder;
        juce::String error;          // empty = it worked
        bool clipped = false;        // a 24-bit file went over 0 dB (32-bit float never clips)
    };

    /** Renders the pattern on `copy` (from createRenderCopy) and writes the stems. Any thread.
        `progress` goes 0..1; setting `cancel` stops it early. `names` are the stems' names,
        gathered on the message thread. */
    Result renderPattern (SliceLabProcessor& copy, const Settings&, const std::array<juce::String, mixIndex + 1>& names,
                          std::atomic<float>* progress = nullptr, std::atomic<bool>* cancel = nullptr);

    /** Runs renderPattern on its own thread; `onDone` is called on the message thread. */
    class RenderJob : private juce::Thread
    {
    public:
        RenderJob (SliceLabProcessor& source, const Settings&, std::function<void (const Result&)> onDone);
        ~RenderJob() override;
        float getProgress() const noexcept { return progress.load(); }

    private:
        void run() override;
        std::unique_ptr<SliceLabProcessor> copy;
        Settings settings;
        std::array<juce::String, mixIndex + 1> names;
        std::function<void (const Result&)> onDone;
        std::atomic<float> progress { 0.0f };
        std::atomic<bool> cancel { false };
        std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    };

    /** Record from Live: creates the files, attaches to the processor (armed), and when it's
        finished closes them, removes the silent ones and names the folder after the bar it
        started on. Message thread. */
    class LiveRecording
    {
    public:
        LiveRecording (SliceLabProcessor&, const Settings&);
        ~LiveRecording();   // stops (keeping what was recorded)

        bool isOk() const noexcept { return error.isEmpty(); }
        const juce::String& getError() const noexcept { return error; }
        int getState() const noexcept;             // StemCapture::armed / recording / finished
        double getSeconds() const noexcept;
        bool hadOverflow() const noexcept;
        /** Detaches and closes the files. Call when finished (or to stop early). */
        Result finish();

    private:
        SliceLabProcessor& proc;
        Settings settings;
        juce::TimeSliceThread diskThread { "SliceLab stems" };
        std::unique_ptr<SliceLabProcessor::StemCapture> capture;
        std::array<juce::File, mixIndex + 1> files;
        std::vector<int> order;   // stems in list order
        juce::File folder;
        juce::String error;
        bool done = false;
    };
}
