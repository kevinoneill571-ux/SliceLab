#!/bin/bash
# Builds and runs just the tests (no plugin, no install): the quick loop while working on SliceLab.
# A pass stamps the test program, so build-and-install.command doesn't run the same tests again.
#   Tools/run-tests.sh            all tests; prints the failures and the last line
#   SLICELAB_SNAPSHOT=/path/x Tools/run-tests.sh   also writes the snapshots and sound files
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$PWD/.tools/venv/bin:$PATH"
[ -f build/build.ninja ] || cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build --target SliceLabTests | grep -E "error|FAILED" || true
TESTS=build/SliceLabTests_artefacts/Release/SliceLabTests
if "$TESTS" > build/test-results.txt 2>&1; then
  shasum -a 256 "$TESTS" | cut -d' ' -f1 > build/tests-passed.sha
  tail -1 build/test-results.txt
else
  rm -f build/tests-passed.sha
  grep -B2 "FAIL" build/test-results.txt | head -60
  tail -1 build/test-results.txt
  exit 1
fi
