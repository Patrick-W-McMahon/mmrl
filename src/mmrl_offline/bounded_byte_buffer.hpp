// bounded_byte_buffer.hpp: (1) bounded in-memory byte buffer, strong failure guarantee.
// C++17. R6 revision of the R4 file (preimage SHA-256 42cc7097... in OFFLINE_CORE_MANIFEST.md).
// Internal offline byte storage; no external I/O or runtime wiring.
//
// Contract:
//  - Storage is allocated once, at construction, with nothrow new. No call
//    after that allocates, so no call can fail half way.
//  - R6 hard ceiling: capacity must be 1..kMaxBoundedBufferCapacity (64 MiB).
//    A larger capacity is refused with LimitExceeded before any allocation is
//    attempted; capacity 0 is refused with InvalidArgument. The ceiling is a
//    compile-time constant shared by every buffer; it limits each buffer, not
//    the total held by all buffers in the process.
//  - Every call checks all of its arguments and limits before it writes. A
//    call that returns anything but Ok leaves status(), size(), capacity(),
//    contents and mutation_count() exactly as they were (strong guarantee).
//  - A source or destination range that overlaps this buffer's own storage
//    (anywhere in [data(), data() + capacity()), not only the used part) is
//    refused with Overlap, so no copy ever reads bytes it is moving and no
//    output is ever written into the buffer's own storage. R6: this includes
//    byte_at()'s one-byte output.
//  - R6 storage bytes: the constructor zeroes the storage. erase(),
//    consume_front() and clear() zero the bytes they vacate, so the bytes in
//    [size(), capacity()) are always zero. Readers must still stay within
//    size().
//  - Caller precondition on paths that reach a memory access: non-null ranges
//    must be valid for their full read/write length and must not alias this
//    buffer object (including its bookkeeping). The allocation overlap checks
//    below do not validate arbitrary pointers. A zero length accesses no range;
//    deliberately excessive lengths may be refused before accessing memory.
//  - data() is a non-owning view valid until move or destruction, with readable
//    bytes limited by size() for application use; no caller mutation through it.
//  - Overlap detection assumes a conventional flat uintptr_t address space.
//  - Not thread safe.
//
// R6 statistics contract (replaces the R4 sentence, which said refusals left
// "statistics exactly as they were" while refused_count() did count them):
//  - refused_count() grows by exactly one (saturating at UINT64_MAX) for every
//    call that returns a status other than Ok. That includes const calls
//    (copy_out, byte_at), clear(), and every call on a buffer whose status()
//    is not Ok (failed construction, or moved-from). A refusal changes nothing
//    else.
//  - mutation_count() grows by exactly one (saturating) for every call that
//    returns Ok and changes size or contents. An Ok call with nothing to do
//    (len 0, clear() on an empty buffer) changes neither counter.
//  - The constructor counts nothing, even when it fails.
//  - The move constructor carries both counters to the new object. The
//    moved-from buffer keeps its counters, reports status InvalidArgument,
//    size 0, capacity 0, and refuses (and counts) every later status-returning
//    operation. Queries retain empty semantics; equals(nullptr, 0) is true.
//  - status(), size(), capacity(), remaining(), data(), equals() and the
//    counter getters are queries: they never change any counter.
//
// R6 check order (first failing check decides the status):
//  - every status-returning operation: status() != Ok -> that status.
//  - insert/append: null src with len > 0 -> InvalidArgument; pos > size ->
//    OutOfRange; size + len overflows -> Overflow; size + len > capacity ->
//    CapacityExceeded; src range inside storage -> Overlap.
//  - erase: pos > size or len > size - pos -> OutOfRange.
//  - consume_front: null dst with len > 0 -> InvalidArgument; len > size ->
//    OutOfRange; dst range inside storage -> Overlap.
//  - copy_out: null dst with len > 0 -> InvalidArgument; range beyond size ->
//    OutOfRange; dst range inside storage -> Overlap.
//  - byte_at: null out -> InvalidArgument; pos >= size -> OutOfRange; out
//    inside storage -> Overlap.
//  - clear: only the status check.
#ifndef MMRL_OFFLINE_BOUNDED_BYTE_BUFFER_HPP
#define MMRL_OFFLINE_BOUNDED_BYTE_BUFFER_HPP
#include <cstddef>
#include <cstdint>

namespace mmrl_offline {

// R6: hard ceiling for any one buffer. The workload config caps buffer.bytes
// at 16 MiB, so the ceiling leaves headroom without allowing unbounded sizes.
constexpr std::size_t kMaxBoundedBufferCapacity = std::size_t{64} * 1024u * 1024u;

enum class BufferStatus : std::uint8_t {
  Ok = 0,
  AllocationFailed,  // the constructor could not get storage; every status-returning operation refuses
  InvalidArgument,   // null pointer with a nonzero length, capacity 0, or moved-from
  Overlap,           // a source or destination lies inside this buffer's storage
  OutOfRange,        // position or length beyond the current size
  CapacityExceeded,  // the result would not fit
  Overflow,          // a length sum does not fit in size_t
  LimitExceeded      // R6, appended so earlier values keep their numbers:
                     // capacity above kMaxBoundedBufferCapacity
};

const char* buffer_status_name(BufferStatus s) noexcept;

class BoundedByteBuffer {
 public:
  explicit BoundedByteBuffer(std::size_t capacity) noexcept;
  ~BoundedByteBuffer();
  BoundedByteBuffer(const BoundedByteBuffer&) = delete;
  BoundedByteBuffer& operator=(const BoundedByteBuffer&) = delete;
  BoundedByteBuffer(BoundedByteBuffer&& other) noexcept;
  BoundedByteBuffer& operator=(BoundedByteBuffer&&) = delete;

  BufferStatus status() const noexcept { return status_; }
  std::size_t size() const noexcept { return size_; }
  std::size_t capacity() const noexcept { return capacity_; }
  std::size_t remaining() const noexcept { return capacity_ - size_; }
  const std::uint8_t* data() const noexcept { return bytes_; }
  static constexpr std::size_t max_capacity() noexcept { return kMaxBoundedBufferCapacity; }

  BufferStatus append(const void* src, std::size_t len) noexcept;
  BufferStatus insert(std::size_t pos, const void* src, std::size_t len) noexcept;
  BufferStatus erase(std::size_t pos, std::size_t len) noexcept;
  // Copies `len` bytes from the front into dst and removes them.
  BufferStatus consume_front(void* dst, std::size_t len) noexcept;
  // Copies `len` bytes at `pos` into dst; the buffer does not change.
  BufferStatus copy_out(std::size_t pos, void* dst, std::size_t len) const noexcept;
  // R6: refuses with Overlap when `out` points into this buffer's storage.
  BufferStatus byte_at(std::size_t pos, std::uint8_t* out) const noexcept;
  // R6: returns a status (was void). Refuses on a buffer whose status is not
  // Ok; Ok with no change on an empty buffer.
  BufferStatus clear() noexcept;

  bool equals(const void* src, std::size_t len) const noexcept;
  std::uint64_t mutation_count() const noexcept { return mutations_; }
  std::uint64_t refused_count() const noexcept { return refused_; }

 private:
  BufferStatus refuse(BufferStatus s) const noexcept;
  bool inside(const void* p, std::size_t len) const noexcept;

  std::uint8_t* bytes_ = nullptr;
  std::size_t capacity_ = 0;
  std::size_t size_ = 0;
  BufferStatus status_ = BufferStatus::Ok;
  std::uint64_t mutations_ = 0;
  mutable std::uint64_t refused_ = 0;  // statistics only; not part of the contents
};

}  // namespace mmrl_offline
#endif
