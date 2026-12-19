// LatestValue<T>, the one-writer, one-reader mailbox of Phase 2.2a (Source/LatestValue.h, where
// the correctness argument is). These tests check it alone (the processor's use of it, since 2.2b, is checked in the transport tests):
// single-threaded sequences (all of them up to a length), the review's Rec -> Stop -> reads
// regression, and two real threads at different rates, each direction on its own.
// SLICELAB_MAILBOX_SOAK=<seconds> lengthens the two-thread runs (default: about 1 s in all).
#include "TestCommon.h"
#include "MailboxStress.h"

namespace
{
    // What the transport request will look like, in miniature (2.3a): the outcome of every
    // command so far. Only for these tests.
    enum class Want : uint8_t { stopped, playing, recording };
    struct MiniRequest { uint64_t op = 0; Want want = Want::stopped; };

    /** The mailbox the review warned about (R7): it swaps the slot on every read, fresh or not.
        Test-only, kept to show the counterexample the real one rules out. */
    template <typename T>
    struct SwapEveryRead
    {
        std::array<T, 3> b {};
        std::atomic<uint32_t> slot { 1 };
        uint32_t back = 2, front = 0;
        void publish (const T& v) { b[back] = v; back = slot.exchange (back, std::memory_order_acq_rel); }
        T read() { front = slot.exchange (front, std::memory_order_acq_rel); return b[front]; }
    };

    template <typename T>
    bool permutation (const LatestValue<T>& box)
    {
        const auto o = box.ownersForTest();
        return o.writer < 3 && o.slot < 3 && o.reader < 3 && o.writer != o.slot && o.slot != o.reader && o.writer != o.reader;
    }

    void initialState()
    {
        LatestValue<MiniRequest> box;
        MiniRequest r { 99, Want::recording };
        const bool fresh = box.read (r);
        CHECK (! fresh && r.op == 0 && r.want == Want::stopped, "mailbox: a read before any publication returns the initial value (T{}) and says nothing new arrived");
        const auto o = box.ownersForTest();
        CHECK (o.reader == 0 && o.slot == 1 && o.writer == 2 && ! o.fresh, "mailbox: at first the reader owns buffer 0, the slot holds 1, the writer owns 2; nothing is fresh");
        LatestValue<MiniRequest> given ({ 5, Want::playing });
        CHECK (given.read().op == 5 && given.read().want == Want::playing, "mailbox: a given initial value is what the first reads return");
        int same = 0;
        for (int i = 0; i < 100; ++i) same += box.read (r) ? 0 : (r.op == 0 ? 1 : 0);
        CHECK (same == 100 && permutation (box), "mailbox: 100 reads with no publication: the same value, never fresh, the buffers still one each");
        CHECK (std::atomic<uint32_t>::is_always_lock_free && std::atomic<uint32_t>{}.is_lock_free(),
               "mailbox: its 32-bit atomic is lock-free on this target (a static_assert also stops the build where it is not)");
    }

    /** A plain value whose default constructor does something (it counts itself): trivially
        copyable all the same. The 2.2a review's point: the mailbox must not run it on a read into
        storage that already exists. */
    struct CountsItself
    {
        static inline int made = 0;
        uint64_t v = 0;
        CountsItself() noexcept { ++made; }
    };
    static_assert (std::is_trivially_copyable_v<CountsItself> && ! std::is_trivially_default_constructible_v<CountsItself>);

    void constructionOnReads()
    {
        LatestValue<CountsItself> box;
        const int atStart = CountsItself::made;   // the three buffers, and the initial value they are given
        CountsItself in, out;
        CountsItself::made = 0;
        uint64_t sum = 0;
        for (uint64_t i = 1; i <= 1000; ++i) { in.v = i; box.publish (in); box.read (out); box.read (out); sum += out.v; }
        CHECK (atStart == 4 && CountsItself::made == 0 && sum == 500500,
               "mailbox: 1,000 publications and 2,000 reads into storage that already exists run no constructor of the payload (making the mailbox ran it 4 times: 3 buffers and the initial value)");
        const auto got = box.read();
        CHECK (CountsItself::made == 1 && got.v == 1000,
               "mailbox: the read() that returns a value makes one first (its default constructor runs, once): so a real-time reader uses read (out), as the processor does");
    }

    void recThenStop()
    {
        // The review's R7: repeated reads after Stop must never bring Rec back.
        {
            SwapEveryRead<MiniRequest> naive;
            naive.publish ({ 1, Want::recording });
            const auto a = naive.read();
            naive.publish ({ 2, Want::stopped });
            const auto b = naive.read();
            const auto c = naive.read();
            CHECK (a.want == Want::recording && b.want == Want::stopped && c.want == Want::recording,
                   "mailbox, counterexample (a test-only mailbox that swaps on every read): Rec, read, Stop, read, read again -> Rec comes back");
        }
        LatestValue<MiniRequest> box;
        box.publish ({ 1, Want::recording });
        MiniRequest r;
        CHECK (box.read (r) && r.want == Want::recording, "mailbox: Rec published, read: Rec, fresh");
        box.publish ({ 2, Want::stopped });
        CHECK (box.read (r) && r.want == Want::stopped && r.op == 2, "mailbox: Stop published, read: Stop, fresh");
        int stopped = 0;
        for (int i = 0; i < 1000; ++i) stopped += (! box.read (r) && r.want == Want::stopped && r.op == 2) ? 1 : 0;
        CHECK (stopped == 1000, "mailbox: 1,000 more reads after Stop: Stop every time, never fresh, Rec never comes back");
        // the same with Rec and Stop published before any read, and with Rec read twice first
        LatestValue<MiniRequest> burst;
        burst.publish ({ 1, Want::recording });
        burst.publish ({ 2, Want::stopped });
        int ok = burst.read().want == Want::stopped ? 1 : 0;
        for (int i = 0; i < 10; ++i) ok += burst.read().want == Want::stopped ? 1 : 0;
        CHECK (ok == 11, "mailbox: Rec and Stop both published before a read: Stop, and only Stop, from then on (Rec superseded, never seen)");
        LatestValue<MiniRequest> twice;
        twice.publish ({ 1, Want::recording });
        twice.read(); twice.read();
        twice.publish ({ 2, Want::stopped });
        ok = 0;
        for (int i = 0; i < 10; ++i) ok += twice.read().want == Want::stopped ? 1 : 0;
        CHECK (ok == 10 && permutation (twice), "mailbox: Rec read twice, then Stop: Stop from then on");
    }

    void everySequence()
    {
        // Every sequence of publications (P) and reads (R) up to 14 operations, on one thread: a read
        // returns exactly the newest value, says fresh exactly when one arrived since the last read,
        // and the three buffers stay one each throughout.
        int sequences = 0, wrong = 0, notPermutation = 0;
        for (int length = 1; length <= 14; ++length)
            for (uint32_t bits = 0; bits < (1u << length); ++bits)
            {
                LatestValue<MiniRequest> box;
                uint64_t newest = 0, lastRead = 0;
                for (int i = 0; i < length; ++i)
                {
                    if ((bits >> i) & 1u) box.publish ({ ++newest, Want::playing });
                    else
                    {
                        MiniRequest r;
                        const bool fresh = box.read (r);
                        if (r.op != newest || fresh != (newest != lastRead)) ++wrong;
                        lastRead = r.op;
                    }
                    if (! permutation (box)) ++notPermutation;
                }
                ++sequences;
            }
        CHECK (wrong == 0 && notPermutation == 0 && sequences == 32766,
               "mailbox: all " + juce::String (sequences) + " sequences of up to 14 publications and reads: every read is the newest value, fresh exactly when new, buffers one each");

        // many rotations: a million publications, each read at once, and a million unread
        LatestValue<mailboxstress::Payload> box;
        int bad = 0;
        for (uint64_t i = 1; i <= 1000000; ++i)
        {
            box.publish (mailboxstress::make (i));
            mailboxstress::Payload p;
            if (! box.read (p) || p.seq != i || ! mailboxstress::whole (p)) ++bad;
        }
        for (uint64_t i = 1000001; i <= 2000000; ++i) box.publish (mailboxstress::make (i));
        mailboxstress::Payload p;
        const bool fresh = box.read (p);
        CHECK (bad == 0 && fresh && p.seq == 2000000 && mailboxstress::whole (p) && permutation (box),
               "mailbox: a million publish-and-read rotations, then a burst of a million unread: every read exact, the burst's last value delivered");
        CHECK (! box.read (p) && p.seq == 2000000, "mailbox: and the next read returns the same value, not fresh");
    }

    void twoThreads()
    {
        using namespace mailboxstress;
        double seconds = 1.0;
        if (const char* asked = std::getenv ("SLICELAB_MAILBOX_SOAK")) seconds = juce::jlimit (0.2, 600.0, juce::String (asked).getDoubleValue());
        // sizes chosen so the default run takes about a second on the Mac
        const auto scaled = [seconds] (uint64_t n) { return (uint64_t) ((double) n * seconds); };
        struct Case { const char* name; uint64_t n; Pace writer, reader; };
        const Case cases[] = {
            // message thread -> audio thread (the request): commands come in bursts, the audio thread reads every callback
            { "request direction: commands in bursts, read flat out", scaled (200000), Pace::bursts, Pace::flatOut },
            // audio thread -> message thread (the state): published every callback, the message thread stalls
            { "state direction: published flat out, the reader stalling 1-5 ms", scaled (2000000), Pace::flatOut, Pace::stalls },
            { "both flat out", scaled (2000000), Pace::flatOut, Pace::flatOut },
            { "alternating rates on both sides", scaled (20000), Pace::alternating, Pace::alternating },
            { "a slow writer and a fast reader", scaled (12000), Pace::alternating, Pace::flatOut },
            { "the writer stalling, the reader in bursts", scaled (1000000), Pace::stalls, Pace::bursts },
        };
        uint64_t seed = 1;
        for (const auto& c : cases)
        {
            const auto r = run<LatestValue<Payload>> (juce::jmax ((uint64_t) 1000, c.n), c.writer, c.reader, seed++);
            CHECK (r.ok(), juce::String ("mailbox, two threads, ") + c.name + ": nothing torn, never older, fresh exactly when newer, the last value delivered once the writer stops");
            std::cout << "  note mailbox, " << c.name << ": " << r.published << " published, " << r.reads << " reads, "
                      << r.distinctSeen << " distinct values seen; torn " << r.torn << ", older " << r.backwards
                      << ", wrong fresh " << r.wrongFresh << ", last delivered " << (r.finalDelivered ? "yes" : "no") << "\n";
        }
        const auto parked = readerParked<LatestValue<Payload>> (scaled (1000000));
        CHECK (parked.ok() && parked.reads == 1,
               "mailbox: a reader that never reads while " + juce::String ((juce::int64) parked.published) + " values are published: every publication completes, and its first read gets the last one");
        const auto stalledWriter = writerParked<LatestValue<Payload>> (100000);
        CHECK (stalledWriter.ok(), "mailbox: a writer that stops after one publication: 100,000 reads return it, only the first says fresh");
    }
}

void testMailbox()
{
    std::cout << "\nThe one-writer, one-reader mailbox (LatestValue, Phase 2.2a)\n";
    initialState();
    constructionOnReads();
    recThenStop();
    everySequence();
    twoThreads();
}
