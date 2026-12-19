// LatestValue<T>: a mailbox that hands the latest value of a small plain struct from one thread
// to one other thread, without either of them waiting (Phase 2, step 2.2a).
//
// It is standalone on purpose: no JUCE, no other SliceLab header. Nothing uses it yet; 2.2b and
// 2.3a will use one each way between the message thread and the audio thread.
//
// ---------------------------------------------------------------------------------------------
// What it promises
//  - One writer thread and one reader thread per mailbox. Not two writers, not two readers.
//  - publish (v) always succeeds, whatever the reader is doing (stalled, slow, gone).
//  - read() returns the newest value published before it, or a value published later than that
//    still; never one older than a value it already returned. With no publication since the last
//    read it returns that same value again (it never goes back: see "Why reads never go back").
//  - Values can be skipped: a reader that reads less often than the writer publishes sees only
//    some of them. The mailbox carries state, not events.
//  - Both sides do a fixed, small amount of work: a copy of T and at most one atomic exchange
//    (the reader also does one atomic load). No loop, no retry, no lock, no allocation.
//
// Three buffers
// Each of buffers[0..2] belongs at every moment to exactly one of:
//  - the writer (`back`): only the writer touches it, and fills it with the next value;
//  - the exchange slot (the index held in `state`): nobody touches its contents;
//  - the reader (`front`): only the reader touches it, and copies the latest value out of it.
// `back`, the slot and `front` are always the three different indices 0, 1, 2.
//
// Transitions (the only two places ownership changes):
//  publish: the writer fills buffers[back], then exchanges `state` <- (back | fresh). It now owns
//           the buffer that was in the slot, which becomes its new `back`.
//  read:    if `state` has `fresh` set, the reader exchanges `state` <- (front, not fresh). It now
//           owns the buffer that was in the slot (the newest value), which becomes its new `front`.
//           If `fresh` is clear, it keeps its own `front`, which already holds the newest value
//           it can see.
//
// Freshness and the slot's identity are one atomic word, so no reader can see "fresh" with the
// wrong buffer, or a buffer with a stale "fresh".
//
// Why reads never go back (the review's R7)
// A mailbox that swapped on every read, fresh or not, would hand the reader the buffer it gave
// back the time before: publish Rec, read (Rec), publish Stop, read (Stop), read again -> the
// slot now holds Rec's buffer, so Rec comes back. Repeated reads after Stop would resurrect Rec.
// Here only the writer sets `fresh`, and only the reader clears it. So once the reader sees
// `fresh`, it stays set until the reader's own exchange: that exchange always takes a buffer the
// writer filled after the reader's last take. Without `fresh` the reader does not exchange.
//
// Memory ordering
//  - The writer's exchange is a release: everything it wrote into the buffer it gives away
//    happens before a reader that takes that buffer (whose exchange is an acquire) copies it.
//  - The reader's exchange is a release too: its copying out of the buffer it gives back happens
//    before the writer's next exchange (an acquire) hands that buffer to the writer to overwrite.
//    That is what makes reusing a buffer safe: the writer never fills a buffer the reader is
//    still reading, and the two are ordered for the memory model, not only by index.
//  - Both exchanges are therefore acq_rel. The reader's first load of `state` (to look at
//    `fresh`) can be relaxed: it decides only whether to exchange, and the exchange itself
//    acquires. If that load sees `fresh` clear while a publication is on its way, the read
//    returns the previous value and the next read gets the new one.
//  - Every exchange is a read-modify-write on the one word, so whichever thread exchanges next
//    reads the value the other one wrote last (release sequence), whatever the interleaving.
//
// Bounded work, real-time use
//  - The atomic is a 32-bit unsigned integer, which must be lock-free (static_assert below; true
//    on arm64 and x86-64, the Mac and the Pi). T must be trivially copyable, so a copy is a plain
//    memory copy: no constructor, no allocation, no string.
//  - Neither side ever waits for the other. A stalled reader leaves the writer overwriting the
//    slot; a stalled writer leaves the reader returning its last value.
//
// Initial state
// All three buffers hold the initial value (T{} by default). `front` = 0, slot = 1, `back` = 2,
// `fresh` clear. A read before any publication returns the initial value and reports nothing new.
// ---------------------------------------------------------------------------------------------
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <type_traits>

namespace slicelab
{
template <typename T>
class LatestValue
{
    static_assert (std::is_trivially_copyable_v<T>, "LatestValue holds plain values: a copy must be a memory copy");
    static_assert (std::is_default_constructible_v<T>, "LatestValue needs an initial value");
    static_assert (std::atomic<uint32_t>::is_always_lock_free, "LatestValue needs a lock-free 32-bit atomic on this target");

public:
    explicit LatestValue (const T& initial = T{}) noexcept
    {
        for (auto& b : buffers) b.value = initial;
    }
    LatestValue (const LatestValue&) = delete;
    LatestValue& operator= (const LatestValue&) = delete;

    /** The writer's side. Always succeeds; never waits. */
    void publish (const T& value) noexcept
    {
        buffers[back].value = value;
        back = state.exchange (back | freshBit, std::memory_order_acq_rel) & indexMask;
    }

    /** The reader's side: copies the newest value into `out`. Returns true if it is newer than the
        value the previous read returned (a publication arrived since), false if it is the same. */
    bool read (T& out) noexcept
    {
        bool fresh = false;
        if ((state.load (std::memory_order_relaxed) & freshBit) != 0)
        {
            front = state.exchange (front, std::memory_order_acq_rel) & indexMask;
            fresh = true;
        }
        out = buffers[front].value;
        return fresh;
    }
    T read() noexcept { T out; read (out); return out; }

    /** For tests: the three owners' buffer indices (writer, slot, reader) and whether the slot is
        fresh. Only meaningful when neither side is running. */
    struct Owners { uint32_t writer, slot, reader; bool fresh; };
    Owners ownersForTest() const noexcept
    {
        const uint32_t s = state.load (std::memory_order_acquire);
        return { back, s & indexMask, front, (s & freshBit) != 0 };
    }

private:
    static constexpr uint32_t indexMask = 3u, freshBit = 4u;

    // each buffer on its own cache line, so the two threads never share one by accident
    struct alignas (64) Buffer { T value; };
    std::array<Buffer, 3> buffers {};
    alignas (64) std::atomic<uint32_t> state { 1u };   // the slot: buffer 1, not fresh
    alignas (64) uint32_t back = 2;                     // the writer's own
    alignas (64) uint32_t front = 0;                    // the reader's own
};
}
