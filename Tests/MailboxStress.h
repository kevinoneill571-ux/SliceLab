// Two-thread checks of LatestValue<T> (Phase 2.2a). No JUCE, so the same code runs in the test
// suite (Tests/TestsMailbox.cpp) and in the ThreadSanitizer build (Tests/MailboxTsan.cpp).
//
// Every published value carries its sequence number and fields derived from it in different
// ways, spread over several cache lines, so a value read half from one publication and half
// from another (tearing) is seen. The reader checks what a reader of this mailbox may assume:
//  - nothing torn (a read before the first publication must return exactly T{}, not fresh);
//  - never older than the last value it read (values may be skipped);
//  - read() says "fresh" exactly when the value is newer than the last one, and "not fresh"
//    exactly when it is the same one;
//  - once the writer has stopped, the next read returns the last value published.
#pragma once
#include "../Source/LatestValue.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

namespace mailboxstress
{
    /** A payload about the size of the Request and AudioState: 192 bytes, three cache lines (the
        first version of this comment said 200 and four; the size is now checked below).
        AudioState itself is 216 bytes, four cache lines (TransportState.h): the transport tests'
        paced runs read that one from a second thread. */
    struct Payload
    {
        uint64_t seq = 0;
        uint64_t mixed = 0;               // seq * a large odd constant
        uint64_t inverted = ~0ull;        // ~seq
        uint32_t words[40] {};            // seq + i
        uint64_t tail = 0;                // seq again, last

        static Payload make (uint64_t seq)
        {
            Payload p;
            p.seq = seq;
            p.mixed = seq * 0x9E3779B97F4A7C15ull;
            p.inverted = ~seq;
            for (uint32_t i = 0; i < 40; ++i) p.words[i] = (uint32_t) seq + i;
            p.tail = seq;
            return p;
        }
        /** The mailbox's initial value, T{}: what a read returns before the first publication. */
        static bool initial (const Payload& p)
        {
            if (p.seq != 0 || p.mixed != 0 || p.inverted != ~0ull || p.tail != 0) return false;
            for (uint32_t i = 0; i < 40; ++i) if (p.words[i] != 0) return false;
            return true;
        }
        static bool whole (const Payload& p)
        {
            if (p.mixed != p.seq * 0x9E3779B97F4A7C15ull || p.inverted != ~p.seq || p.tail != p.seq) return false;
            for (uint32_t i = 0; i < 40; ++i) if (p.words[i] != (uint32_t) p.seq + i) return false;
            return true;
        }
    };
    static_assert (sizeof (Payload) == 192, "the size the reports quote");
    inline Payload make (uint64_t seq) { return Payload::make (seq); }
    inline bool whole (const Payload& p) { return Payload::whole (p); }

    /** One machine word. Its copies are plain 8-byte loads and stores, which ThreadSanitizer
        instruments; a larger struct is copied through memcpy, whose races Apple's ThreadSanitizer
        does not report (checked: a deliberate race through a struct copy goes unreported). */
    struct Word
    {
        uint64_t seq = 0;
        static Word make (uint64_t seq) { return { seq }; }
        static bool initial (const Word& w) { return w.seq == 0; }
        static bool whole (const Word&) { return true; }
    };

    /** A tiny deterministic random source (each thread has its own). */
    struct Rng
    {
        uint64_t s;
        explicit Rng (uint64_t seed) : s (seed * 2654435761u + 1) {}
        uint32_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t) s; }
        bool oneIn (uint32_t n) { return next() % n == 0; }
    };

    /** How a side paces itself. */
    enum class Pace
    {
        flatOut,      // no pause at all
        bursts,       // runs of 1 to 200 operations, then a pause of up to 200 us
        alternating,  // switches between flat out and slow (50 us a step) every 2,000 operations
        stalls        // mostly flat out, with stalls of 1 to 5 ms
    };
    inline void pace (Pace p, Rng& r, uint64_t i)
    {
        using namespace std::chrono;
        switch (p)
        {
            case Pace::flatOut: break;
            case Pace::bursts:
                if (r.oneIn (100)) std::this_thread::sleep_for (microseconds (r.next() % 200));
                break;
            case Pace::alternating:
                if ((i / 2000) % 2 == 1) std::this_thread::sleep_for (microseconds (50));
                break;
            case Pace::stalls:
                if (r.oneIn (3000)) std::this_thread::sleep_for (milliseconds (1 + r.next() % 5));
                break;
        }
    }

    struct Result
    {
        uint64_t published = 0, reads = 0, freshReads = 0, distinctSeen = 0;
        uint64_t torn = 0, backwards = 0, wrongFresh = 0;
        uint64_t finalSeq = 0;
        bool finalDelivered = false;
        bool ok() const { return published > 0 && torn == 0 && backwards == 0 && wrongFresh == 0 && finalDelivered; }
    };

    /** One writer publishes 1..n with `writerPace`, one reader reads with `readerPace` until the
        writer has finished, then once more. `Box` is LatestValue<Payload> (or, for the
        ThreadSanitizer self-test, a deliberately broken copy with the same interface). */
    template <typename Box, typename P = Payload>
    Result run (uint64_t n, Pace writerPace, Pace readerPace, uint64_t seed)
    {
        Box box;
        Result result;
        std::atomic<bool> done { false };
        std::thread writer ([&]
        {
            Rng r (seed);
            for (uint64_t i = 1; i <= n; ++i)
            {
                box.publish (P::make (i));
                pace (writerPace, r, i);
            }
            result.published = n;
            done.store (true, std::memory_order_release);
        });
        std::thread reader ([&]
        {
            Rng r (seed + 99);
            uint64_t last = 0;
            P p;
            auto check = [&]
            {
                const bool fresh = box.read (p);
                ++result.reads;
                if (last == 0 && P::initial (p)) { if (fresh) ++result.wrongFresh; return; }   // read before the first publication: T{}, not fresh
                if (! P::whole (p)) { ++result.torn; return; }
                if (p.seq < last) ++result.backwards;
                if (fresh != (p.seq > last)) ++result.wrongFresh;
                if (fresh) { ++result.freshReads; ++result.distinctSeen; }
                last = p.seq;
            };
            for (uint64_t i = 0; ! done.load (std::memory_order_acquire); ++i)
            {
                check();
                pace (readerPace, r, i);
            }
            check();   // the writer has finished: this read must return its last value
            result.finalSeq = last;
            result.finalDelivered = last == n;
            // and reading again changes nothing
            check();
            result.finalDelivered = result.finalDelivered && last == n;
        });
        writer.join();
        reader.join();
        return result;
    }

    /** The writer publishes `n` values while the reader is parked and does nothing: publication
        must never depend on the reader. Then the reader wakes and must get the last value. */
    template <typename Box, typename P = Payload>
    Result readerParked (uint64_t n)
    {
        Box box;
        Result result;
        std::atomic<bool> written { false };
        std::thread reader ([&]
        {
            while (! written.load (std::memory_order_acquire)) std::this_thread::sleep_for (std::chrono::milliseconds (1));
            P p;
            const bool fresh = box.read (p);
            result.reads = 1;
            result.torn = P::whole (p) ? 0 : 1;
            result.finalSeq = p.seq;
            result.finalDelivered = fresh && p.seq == n;
        });
        for (uint64_t i = 1; i <= n; ++i) box.publish (P::make (i));
        result.published = n;
        written.store (true, std::memory_order_release);
        reader.join();
        return result;
    }

    /** The writer publishes once and then stops; the reader reads `n` times. Every read must return
        that one value, and only the first may say "fresh". */
    template <typename Box, typename P = Payload>
    Result writerParked (uint64_t n)
    {
        Box box;
        Result result;
        std::atomic<bool> written { false };
        std::thread writer ([&]
        {
            box.publish (P::make (7));
            result.published = 1;
            written.store (true, std::memory_order_release);
        });
        writer.join();
        std::thread reader ([&]
        {
            while (! written.load (std::memory_order_acquire)) {}
            P p;
            for (uint64_t i = 0; i < n; ++i)
            {
                const bool fresh = box.read (p);
                ++result.reads;
                if (! P::whole (p)) ++result.torn;
                if (p.seq != 7) ++result.backwards;
                if (fresh != (i == 0)) ++result.wrongFresh;
            }
            result.finalSeq = p.seq;
            result.finalDelivered = p.seq == 7;
        });
        reader.join();
        return result;
    }
}
