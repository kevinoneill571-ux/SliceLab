#!/bin/bash
# Double-click in Finder to get the latest SliceLab, build it, test it and install it.
#
# It pulls the newest changes for the branch you have checked out, builds the VST3, AU
# and app, runs the tests, then installs the plugins in ~/Library/Audio/Plug-Ins and
# the app in /Applications. Quit Ableton Live (or rescan its plugins) afterwards to pick
# up the new version.
#
# The first run sets up CMake and Ninja in .tools/venv and takes several minutes; later
# runs only rebuild what changed.

set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"

# One id for "this source, built this way" (Tools/build-id.sh): a test pass recorded against it
# (here or by Tools/run-tests.sh) isn't repeated for the same source and configuration.
source Tools/build-id.sh

say()  { printf '\n\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\n\033[1;31m%s\033[0m\n' "$*"; read -r -p "Press Return to close." _; exit 1; }
trap 'fail "Something went wrong (see above). Nothing was installed."' ERR

if ! xcode-select -p >/dev/null 2>&1; then
  xcode-select --install || true
  fail "Apple's Command Line Tools are needed. Install them from the window that opened, then run this again."
fi

say "Getting the latest changes ($(git rev-parse --abbrev-ref HEAD))"
if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
  git status --short --untracked-files=no
  fail "You have changes of your own in these files. Commit or stash them, then run this again."
fi
git pull --ff-only
git submodule update --init --recursive

if [ ! -x .tools/venv/bin/cmake ] || [ ! -x .tools/venv/bin/ninja ]; then
  say "Setting up the build tools (first run only)"
  python3 -m venv .tools/venv
  .tools/venv/bin/pip install --quiet --upgrade pip
  .tools/venv/bin/pip install --quiet cmake ninja
fi
export PATH="$ROOT/.tools/venv/bin:$PATH"

say "Building (the first build takes a while)"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
ID=$(build_id)   # what's about to be built (an edit during the build makes the tests run next time)
# just the plugin, the app and the tests (not the calibration tool, which installing doesn't need)
cmake --build build --target SliceLab_All SliceLabTests

say "Running the tests"
trap - ERR
# a pass (here or in Tools/run-tests.sh) records which source passed; the same source: no second run
TESTS=build/SliceLabTests_artefacts/Release/SliceLabTests
if [ -f build/tests-passed-source ] && [ "$ID" = "$(cat build/tests-passed-source)" ]; then
  printf 'The tests already passed on this exact source (skipped).\n'
elif ! "$TESTS" > build/test-results.txt 2>&1; then
  rm -f build/tests-passed-source
  grep "FAIL" build/test-results.txt || true
  printf '\nSome tests failed (full list in build/test-results.txt).\n'
  read -r -p "Install anyway? Type y and press Return, or just Return to stop: " answer
  [ "$answer" = "y" ] || { read -r -p "Nothing was installed. Press Return to close." _; exit 1; }
else
  printf '%s\n' "$ID" > build/tests-passed-source
  printf 'All tests passed.\n'
fi
trap 'fail "Something went wrong (see above)."' ERR

say "Installing"
A=build/SliceLab_artefacts/Release
codesign --force --deep -s - "$A/VST3/SliceLab.vst3" "$A/AU/SliceLab.component" "$A/Standalone/SliceLab.app"
mkdir -p ~/Library/Audio/Plug-Ins/VST3 ~/Library/Audio/Plug-Ins/Components
rm -rf ~/Library/Audio/Plug-Ins/VST3/SliceLab.vst3 ~/Library/Audio/Plug-Ins/Components/SliceLab.component
ditto "$A/VST3/SliceLab.vst3" ~/Library/Audio/Plug-Ins/VST3/SliceLab.vst3
ditto "$A/AU/SliceLab.component" ~/Library/Audio/Plug-Ins/Components/SliceLab.component
rm -rf /Applications/SliceLab.app
ditto "$A/Standalone/SliceLab.app" /Applications/SliceLab.app

say "Done: SliceLab $(git rev-parse --short HEAD) is installed."
printf 'Restart Ableton Live (or rescan plugins) to load the new version.\n'
read -r -p "Press Return to close." _ || true   # (run without a terminal: nothing to wait for)
