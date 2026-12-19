#!/bin/bash
# Builds Tests/MailboxTsan.cpp with ThreadSanitizer and runs it: LatestValue (Phase 2.2a) must
# pass with no report, and the deliberately broken copy (selftest) must be reported.
#   Tools/mailbox-tsan.sh [build-dir]       (default build/tsan)
set -uo pipefail
cd "$(dirname "$0")/.."
OUT="${1:-build/tsan}"
mkdir -p "$OUT"
CXX="${CXX:-c++}"
if ! "$CXX" -std=c++20 -O1 -g -fsanitize=thread -fno-omit-frame-pointer Tests/MailboxTsan.cpp -o "$OUT/MailboxTsan"; then
  echo "TSAN BUILD FAILED"; exit 2
fi
export TSAN_OPTIONS="halt_on_error=0 exitcode=66 report_signal_unsafe=0"
"$OUT/MailboxTsan" > "$OUT/clean.txt" 2>&1
clean=$?
"$OUT/MailboxTsan" selftest > "$OUT/selftest.txt" 2>&1
self=$?
races=$(grep -c 'WARNING: ThreadSanitizer' "$OUT/clean.txt" || true)
selfRaces=$(grep -c 'WARNING: ThreadSanitizer' "$OUT/selftest.txt" || true)
tail -1 "$OUT/clean.txt"
echo "LatestValue: exit $clean, $races ThreadSanitizer reports"
echo "selftest (relaxed copy): exit $self, $selfRaces ThreadSanitizer reports (some expected)"
if [ "$clean" -eq 0 ] && [ "$races" -eq 0 ] && [ "$selfRaces" -gt 0 ]; then echo "TSAN PASSED"; exit 0; fi
echo "TSAN FAILED"; exit 1
