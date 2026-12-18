#!/bin/bash
# Builds and runs just the tests (no plugin, no install): the quick loop while working on SliceLab.
# A pass records which source passed (Tools/build-id.sh), so build-and-install.command doesn't run
# the same tests again.
#   Tools/run-tests.sh            all tests; prints the failures and the last line
#   SLICELAB_SNAPSHOT=/path/x Tools/run-tests.sh   also writes the snapshots and sound files
#
# A build that fails stops here (exit 2) with the compiler's errors: the tests never run on an
# older binary. A failed build or a failed run removes the pass record.
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$PWD/.tools/venv/bin:$PATH"
source Tools/build-id.sh

PASSED=build/tests-passed-source
[ -f build/build.ninja ] || cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
# the id of what's about to be built, taken first: an edit during the build or the run makes the
# next run test again
ID=$(build_id)
rm -f "$PASSED"

LOG=build/build-output.txt
if ! cmake --build build --target SliceLabTests > "$LOG" 2>&1; then
  printf '\033[1;31mBUILD FAILED\033[0m (full output in %s)\n\n' "$LOG"
  # the compiler's errors with their file and line, and the notes that go with them
  grep -E -A3 '(error|fatal error):' "$LOG" | head -60 || true
  grep -E '^FAILED:|ninja: build stopped' "$LOG" | head -10 || true
  exit 2
fi
# (warnings stay in the log; the count is enough here)
WARNINGS=$(grep -c 'warning:' "$LOG" || true)
[ "${WARNINGS:-0}" -gt 0 ] && printf '(%s compiler warnings: see %s)\n' "$WARNINGS" "$LOG"

TESTS=build/SliceLabTests_artefacts/Release/SliceLabTests
if "$TESTS" > build/test-results.txt 2>&1; then
  printf '%s\n' "$ID" > "$PASSED"
  tail -1 build/test-results.txt
else
  status=$?
  printf '\033[1;31mTESTS FAILED\033[0m (exit %s; full output in build/test-results.txt)\n\n' "$status"
  grep -B2 "FAIL" build/test-results.txt | head -60 || true
  tail -3 build/test-results.txt
  exit 1
fi
