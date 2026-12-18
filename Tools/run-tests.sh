#!/bin/bash
# Builds and runs just the tests (no plugin, no install): the quick loop while working on SliceLab.
# A pass records which source passed, so build-and-install.command doesn't run the same tests again.
#   Tools/run-tests.sh            all tests; prints the failures and the last line
#   SLICELAB_SNAPSHOT=/path/x Tools/run-tests.sh   also writes the snapshots and sound files
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$PWD/.tools/venv/bin:$PATH"
# The source as it is now (tracked and new files, not ignored ones), as one git tree id: the same
# whether or not it's been committed yet, so tests run before a commit count for the install after it.
source_id() {
  local idx; idx=$(mktemp)
  cp "$(git rev-parse --git-dir)/index" "$idx"
  GIT_INDEX_FILE="$idx" git add -A >/dev/null 2>&1
  GIT_INDEX_FILE="$idx" git write-tree
  rm -f "$idx"
}
[ -f build/build.ninja ] || cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build --target SliceLabTests | grep -E "error|FAILED" || true
TESTS=build/SliceLabTests_artefacts/Release/SliceLabTests
if "$TESTS" > build/test-results.txt 2>&1; then
  source_id > build/tests-passed-source
  tail -1 build/test-results.txt
else
  rm -f build/tests-passed-source
  grep -B2 "FAIL" build/test-results.txt | head -60
  tail -1 build/test-results.txt
  exit 1
fi
