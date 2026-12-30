// bounded_byte_buffer.cpp: implementation of bounded_byte_buffer.hpp. C++17.
// R6 revision of the R4 file (preimage SHA-256 09ea860a... in OFFLINE_CORE_MANIFEST.md).
// Internal offline byte storage; no external I/O or runtime wiring.
#include "mmrl_offline/bounded_byte_buffer.hpp"

#include <cstring>
#include <new>

#include "mmrl_offline/checked_math.hpp"

namespace mmrl_offline {

const char* buffer_status_name(BufferStatus s) noexcept {
  switch (s) {
    case BufferStatus::Ok: return "Ok";
    case BufferStatus::AllocationFailed: return "AllocationFailed";
    case BufferStatus::InvalidArgument: return "InvalidArgument";
    case BufferStatus::Overlap: return "Overlap";
    case BufferStatus::OutOfRange: return "OutOfRange";
    case BufferStatus::CapacityExceeded: return "CapacityExceeded";
    case BufferStatus::Overflow: return "Overflow";
    case BufferStatus::LimitExceeded: return "LimitExceeded";
  }
  return "?";
}

BoundedByteBuffer::BoundedByteBuffer(std::size_t capacity) noexcept {
  if (capacity == 0) {
    status_ = BufferStatus::InvalidArgument;
    return;
  }
  if (capacity > kMaxBoundedBufferCapacity) {  // R6: refused before any allocation
    status_ = BufferStatus::LimitExceeded;
    return;
  }
  bytes_ = new (std::nothrow) std::uint8_t[capacity]();  // R6: value-initialized (zeroed)
  if (bytes_ == nullptr) {
    status_ = BufferStatus::AllocationFailed;
    return;
  }
  capacity_ = capacity;
}

BoundedByteBuffer::~BoundedByteBuffer() { delete[] bytes_; }

BoundedByteBuffer::BoundedByteBuffer(BoundedByteBuffer&& other) noexcept
    : bytes_(other.bytes_),
      capacity_(other.capacity_),
      size_(other.size_),
      status_(other.status_),
      mutations_(other.mutations_),
      refused_(other.refused_) {
  other.bytes_ = nullptr;
  other.capacity_ = 0;
  other.size_ = 0;
  other.status_ = BufferStatus::InvalidArgument;  // a moved-from buffer refuses every call
}

BufferStatus BoundedByteBuffer::refuse(BufferStatus s) const noexcept {
  saturating_increment(&refused_);
  return s;
}

bool BoundedByteBuffer::inside(const void* p, std::size_t len) const noexcept {
  if (p == nullptr || len == 0 || bytes_ == nullptr) return false;
  // Compare distances in the documented flat uintptr_t address space.
  // No potentially overflowing end address or out-of-range pointer is formed.
  const std::uintptr_t s = reinterpret_cast<std::uintptr_t>(p);
  const std::uintptr_t b = reinterpret_cast<std::uintptr_t>(bytes_);
  return s >= b ? s - b < capacity_ : b - s < len;
}

BufferStatus BoundedByteBuffer::append(const void* src, std::size_t len) noexcept {
  return insert(size_, src, len);
}

BufferStatus BoundedByteBuffer::insert(std::size_t pos, const void* src, std::size_t len) noexcept {
  if (status_ != BufferStatus::Ok) return refuse(status_);
  if (src == nullptr && len != 0) return refuse(BufferStatus::InvalidArgument);
  if (pos > size_) return refuse(BufferStatus::OutOfRange);
  if (len > static_cast<std::size_t>(-1) - size_) return refuse(BufferStatus::Overflow);
  if (size_ + len > capacity_) return refuse(BufferStatus::CapacityExceeded);
  if (inside(src, len)) return refuse(BufferStatus::Overlap);  // len is now bounded
  if (len == 0) return BufferStatus::Ok;  // nothing to do, nothing changed
  // Every check passed: the writes below cannot fail.
  std::memmove(bytes_ + pos + len, bytes_ + pos, size_ - pos);
  std::memcpy(bytes_ + pos, src, len);
  size_ += len;
  saturating_increment(&mutations_);
  return BufferStatus::Ok;
}

BufferStatus BoundedByteBuffer::erase(std::size_t pos, std::size_t len) noexcept {
  if (status_ != BufferStatus::Ok) return refuse(status_);
  if (pos > size_ || len > size_ - pos) return refuse(BufferStatus::OutOfRange);
  if (len == 0) return BufferStatus::Ok;
  std::memmove(bytes_ + pos, bytes_ + pos + len, size_ - pos - len);
  std::memset(bytes_ + size_ - len, 0, len);  // R6: vacated tail is zero
  size_ -= len;
  saturating_increment(&mutations_);
  return BufferStatus::Ok;
}

BufferStatus BoundedByteBuffer::consume_front(void* dst, std::size_t len) noexcept {
  if (status_ != BufferStatus::Ok) return refuse(status_);
  if (dst == nullptr && len != 0) return refuse(BufferStatus::InvalidArgument);
  if (len > size_) return refuse(BufferStatus::OutOfRange);
  if (inside(dst, len)) return refuse(BufferStatus::Overlap);
  if (len == 0) return BufferStatus::Ok;
  std::memcpy(dst, bytes_, len);
  std::memmove(bytes_, bytes_ + len, size_ - len);
  std::memset(bytes_ + size_ - len, 0, len);  // R6: vacated tail is zero
  size_ -= len;
  saturating_increment(&mutations_);
  return BufferStatus::Ok;
}

BufferStatus BoundedByteBuffer::copy_out(std::size_t pos, void* dst, std::size_t len) const noexcept {
  if (status_ != BufferStatus::Ok) return refuse(status_);
  if (dst == nullptr && len != 0) return refuse(BufferStatus::InvalidArgument);
  if (pos > size_ || len > size_ - pos) return refuse(BufferStatus::OutOfRange);
  if (inside(dst, len)) return refuse(BufferStatus::Overlap);
  if (len != 0) std::memcpy(dst, bytes_ + pos, len);
  return BufferStatus::Ok;
}

BufferStatus BoundedByteBuffer::byte_at(std::size_t pos, std::uint8_t* out) const noexcept {
  if (status_ != BufferStatus::Ok) return refuse(status_);
  if (out == nullptr) return refuse(BufferStatus::InvalidArgument);
  if (pos >= size_) return refuse(BufferStatus::OutOfRange);
  if (inside(out, 1)) return refuse(BufferStatus::Overlap);  // R6: never write into own storage
  *out = bytes_[pos];
  return BufferStatus::Ok;
}

BufferStatus BoundedByteBuffer::clear() noexcept {
  if (status_ != BufferStatus::Ok) return refuse(status_);  // R6: refusal is reported and counted
  if (size_ == 0) return BufferStatus::Ok;
  std::memset(bytes_, 0, size_);  // R6: vacated bytes are zero
  size_ = 0;
  saturating_increment(&mutations_);
  return BufferStatus::Ok;
}

bool BoundedByteBuffer::equals(const void* src, std::size_t len) const noexcept {
  if (len != size_) return false;
  if (len == 0) return true;
  return src != nullptr && std::memcmp(bytes_, src, len) == 0;
}

}  // namespace mmrl_offline
