// LatestValue<T> under ThreadSanitizer (Phase 2.2a). Not part of the normal build: it has no
// JUCE, so it builds by hand in a few seconds (see Tools/mailbox-tsan.sh).
//   MailboxTsan            runs the two-thread checks on LatestValue; exit 0 and no TSan report
//   MailboxTsan selftest   runs them on a deliberately broken copy (relaxed exchanges), which
//                          TSan must report: proof that the tool sees this kind of race here.
// Apple's TSan does not report races in struct copies (memcpy), so the payload that matters for
// race detection here is the one-word one; the 200-byte one checks tearing and order.
#include "MailboxStress.h"
#include <cstdio>
#include <cstring>

namespace
{
    /** LatestValue with its exchanges relaxed: the payload copies are then unordered with the other
        thread's, a data race TSan should find. For the self-test only. */
    template <typename T>
    struct Relaxed
    {
        std::array<T, 3> b {};
        std::atomic<uint32_t> state { 1u };
        uint32_t back = 2, front = 0;
        void publish (const T& v) { b[back] = v; back = state.exchange (back | 4u, std::memory_order_relaxed) & 3u; }
        bool read (T& out)
        {
            bool fresh = false;
            if (state.load (std::memory_order_relaxed) & 4u) { front = state.exchange (front, std::memory_order_relaxed) & 3u; fresh = true; }
            out = b[front];
            return fresh;
        }
    };

    template <typename Box, typename P>
    int all()
    {
        using namespace mailboxstress;
        int failed = 0;
        const Pace paces[] = { Pace::flatOut, Pace::bursts, Pace::alternating, Pace::stalls };
        uint64_t seed = 1;
        for (const auto w : paces)
            for (const auto r : paces)
            {
                const auto res = run<Box, P> (20000, w, r, seed++);
                if (! res.ok()) { ++failed; std::printf ("FAIL writer %d reader %d\n", (int) w, (int) r); }
            }
        if (! readerParked<Box, P> (200000).ok()) { ++failed; std::printf ("FAIL reader parked\n"); }
        if (! writerParked<Box, P> (20000).ok()) { ++failed; std::printf ("FAIL writer parked\n"); }
        return failed;
    }
}

int main (int argc, char** argv)
{
    const bool selftest = argc > 1 && std::strcmp (argv[1], "selftest") == 0;
    using namespace mailboxstress;
    // the 200-byte payload checks tearing and order; the one-word payload is what ThreadSanitizer
    // can see on this platform (see Word in MailboxStress.h)
    const int failed = selftest ? all<Relaxed<Word>, Word>()
                                : all<slicelab::LatestValue<Payload>, Payload>() + all<slicelab::LatestValue<Word>, Word>();
    std::printf ("%s: %d of %d runs failed their checks\n", selftest ? "relaxed copy (self-test, one word)" : "LatestValue (200 bytes and one word)",
                 failed, selftest ? 18 : 36);
    return failed == 0 ? 0 : 1;
}
