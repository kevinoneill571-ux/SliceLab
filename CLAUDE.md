# Working on SliceLab

## The quick loop: test, then install
- **While working:** `Tools/run-tests.sh` builds and runs only the tests (about 50 s; a change to one
  test file rebuilds in a couple of seconds). It prints the failures and the last line (`ALL PASSED`).
  A pass is recorded against the source as it was built plus the build configuration
  (`Tools/build-id.sh`: a git tree id, so it still counts after you commit). A failed build stops the
  run (exit 2, the compiler's errors shown) and never runs an older test binary.
- **After every fix the user will try:** commit, push, then install in the background:
  `printf '\n\n\n' | ./Tools/build-and-install.command` (the Returns answer its prompts). It builds only
  the plugin and the tests and skips the tests when they already passed on the same source: about
  20 s. Check `Done: SliceLab <commit> is installed.` and the time on
  `~/Library/Audio/Plug-Ins/VST3/SliceLab.vst3/Contents/MacOS/SliceLab`, then tell the user to restart
  Live (or rescan plugins). The status line shows the build's commit when the plugin opens.
- CMake and Ninja are in `.tools/venv/bin` (put it on `PATH` to run them by hand); the build is `build/`.

## Keep builds fast
- **Never put a value that changes (the time, the commit) in a compile definition or other compiler
  flag.** It changes every file's command line and rebuilds everything, JUCE included (that made each
  install take ~10 minutes). The build stamp is generated into `build/generated/BuildInfo.cpp` from
  `Source/BuildInfo.cpp.in` and read through `Source/BuildInfo.h`.
- New source files go in `CMakeLists.txt` (the engine's or the UI's library list); SliceBox builds
  those same libraries, so it picks them up.

## Where things are
- The processor is three files: `PluginProcessor.cpp` (audio, voices, undo, saving),
  `ProcessorPatterns.cpp` (recording takes, the Drums / Tracks / Bass pages' working patterns, erase,
  sequencer events) and `ProcessorLibrary.cpp` (tracks, pulling parts, programs, the library);
  `ProcessorDetail.h` has helpers two of them share.
- The three pages' working patterns share one set of operations (`Work`, `emptyWork`, `loadWorkFrom`,
  `captureWork` in `ProcessorPatterns.cpp`): fix them there once, not per page.
- Tests are by area: `Tests/TestsEngine`, `TestsProcessor`, `TestsSampling`, `TestsBass`, `TestsDrums`,
  `TestsStems`, `TestsEditor`, `TestsTransport` (`.cpp`), sharing `Tests/TestCommon.h` (`CHECK`,
  test-sound helpers); `CoreTests.cpp` runs them in order. Add a test to its area's file.
  The test binary also runs named areas alone (`SliceLabTests transport`), for a quick look.
- `TestsTransport` characterizes Play, Stop and Rec (Phase 2). A check whose text starts `today:`
  pins a known defect: flip or remove it in the change that fixes the defect, never before.
  `SLICELAB_TRANSPORT_SOAK=<seconds>` lengthens its paced recording measurement (default 2 s a run);
  `SLICELAB_TRANSPORT_SOAK_VARY=1` varies its hits and callback sizes (profiling only).
- `TestsMailbox` checks `Source/LatestValue.h`, the one-writer, one-reader mailbox (Phase 2.2a):
  `SliceLabTests mailbox`; `SLICELAB_MAILBOX_SOAK=<seconds>` lengthens its two-thread runs.
  `Tools/mailbox-tsan.sh` runs the same checks under ThreadSanitizer (no JUCE, a few seconds).
- `Source/TransportState.h` (Phase 2.2b) is what each audio callback publishes about itself
  (`AudioState`: counters, the sequencer as the last callback that ran left it, the sampler's
  capture) and the `TransportSnapshot` the message thread hands out (`transportSnapshot()`, message
  thread only). It is for display: never read it to decide what is in the project, and add no lock,
  allocation or wait where it is published (`publishAudioState`, at both ways out of `processBlock`).
  The transport tests look at it after every callback they make (`Rig::checkSnapshot`).
- `SLICELAB_SNAPSHOT=/path/prefix Tools/run-tests.sh` also writes the editor snapshots (PNG) and test
  sounds (WAV) some tests make, for a visual or listening check.

## SliceBox
SliceBox has SliceLab as a submodule at `external/SliceLab`, pinned to a
commit. After SliceLab changes it needs a submodule bump to get them; build and run its tests
(`-DSLICEBOX_TESTS=ON`) before committing the bump. `system/mac/install.sh` there rebuilds the Mac
app and installs it in Applications.
