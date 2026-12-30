// chunk_sequence_assembler.cpp: implementation of chunk_sequence_assembler.hpp. C++17.
// Internal offline synthetic records; no external I/O.
#include "mmrl_offline/chunk_sequence_assembler.hpp"

#include <cstring>
#include <new>

#include "mmrl_offline/checked_math.hpp"

namespace mmrl_offline {

const char* assembler_status_name(AssemblerStatus s) noexcept {
  switch (s) {
    case AssemblerStatus::Ok: return "Ok";
    case AssemblerStatus::InvalidConfig: return "InvalidConfig";
    case AssemblerStatus::AllocationFailed: return "AllocationFailed";
    case AssemblerStatus::InvalidArgument: return "InvalidArgument";
    case AssemblerStatus::RecordInProgress: return "RecordInProgress";
    case AssemblerStatus::NoRecord: return "NoRecord";
    case AssemblerStatus::WrongRecord: return "WrongRecord";
    case AssemblerStatus::IndexOutOfRange: return "IndexOutOfRange";
    case AssemblerStatus::TooManyChunks: return "TooManyChunks";
    case AssemblerStatus::ChunkTooLarge: return "ChunkTooLarge";
    case AssemblerStatus::RecordTooLarge: return "RecordTooLarge";
    case AssemblerStatus::Conflict: return "Conflict";
    case AssemblerStatus::Incomplete: return "Incomplete";
    case AssemblerStatus::BufferTooSmall: return "BufferTooSmall";
    case AssemblerStatus::AlreadyAssembled: return "AlreadyAssembled";
    case AssemblerStatus::StaleRecord: return "StaleRecord";
  }
  return "?";
}

ChunkSequenceAssembler::ChunkSequenceAssembler(const ChunkAssemblerLimits& limits) noexcept
    : limits_(limits) {
  if (limits.max_chunks == 0 || limits.max_chunks > kMaxChunksPerRecord || limits.max_chunk_bytes == 0 ||
      limits.max_record_bytes < limits.max_chunk_bytes || limits.max_record_bytes > kMaxAssemblerRecordBytes) {
    status_ = AssemblerStatus::InvalidConfig;
    return;
  }
  arena_ = new (std::nothrow) std::uint8_t[limits.max_record_bytes]();
  slots_ = new (std::nothrow) Slot[limits.max_chunks];
  if (arena_ == nullptr || slots_ == nullptr) {
    delete[] arena_; delete[] slots_;
    arena_ = nullptr; slots_ = nullptr;
    status_ = AssemblerStatus::AllocationFailed;
  }
}

ChunkSequenceAssembler::~ChunkSequenceAssembler() {
  delete[] arena_;
  delete[] slots_;
}

AssemblerStatus ChunkSequenceAssembler::refuse(AssemblerStatus s) noexcept {
  saturating_increment(&stats_.refused);
  if (s == AssemblerStatus::Conflict) saturating_increment(&stats_.conflicts);
  return s;
}

void ChunkSequenceAssembler::reset_record() noexcept {
  if (arena_used_ != 0) std::memset(arena_, 0, arena_used_);
  for (std::uint32_t i = 0; i < total_; ++i) slots_[i] = Slot{};
  open_ = false;
  record_id_ = 0;
  total_ = 0;
  received_ = 0;
  highest_index_seen_ = 0;
  any_seen_ = false;
  arena_used_ = 0;
}

AssemblerStatus ChunkSequenceAssembler::begin_record(std::uint64_t record_id, std::uint32_t total_chunks) noexcept {
  if (status_ != AssemblerStatus::Ok) return refuse(status_);
  if (open_) return refuse(AssemblerStatus::RecordInProgress);
  if (record_id == 0 || total_chunks == 0) return refuse(AssemblerStatus::InvalidArgument);
  if (total_chunks > limits_.max_chunks) return refuse(AssemblerStatus::TooManyChunks);
  if (record_id <= last_admitted_id_) return refuse(AssemblerStatus::StaleRecord);
  open_ = true;
  record_id_ = record_id;
  last_admitted_id_ = record_id;
  total_ = total_chunks;
  return AssemblerStatus::Ok;
}

AssemblerStatus ChunkSequenceAssembler::add_chunk(std::uint64_t record_id, std::uint32_t index,
                                                  const void* data, std::size_t len,
                                                  ChunkOutcome* outcome) noexcept {
  if (outcome != nullptr) *outcome = ChunkOutcome::None;
  if (status_ != AssemblerStatus::Ok) return refuse(status_);
  if (data == nullptr && len != 0) return refuse(AssemblerStatus::InvalidArgument);
  if (!open_) return refuse(AssemblerStatus::NoRecord);
  if (record_id != record_id_) return refuse(AssemblerStatus::WrongRecord);
  if (index >= total_) return refuse(AssemblerStatus::IndexOutOfRange);
  Slot& slot = slots_[index];
  if (slot.present) {
    if (slot.length == len && (len == 0 || std::memcmp(arena_ + slot.offset, data, len) == 0)) {
      saturating_increment(&stats_.duplicates);
      if (outcome != nullptr) *outcome = ChunkOutcome::DuplicateIgnored;
      return AssemblerStatus::Ok;
    }
    return refuse(AssemblerStatus::Conflict);
  }
  if (len > limits_.max_chunk_bytes) return refuse(AssemblerStatus::ChunkTooLarge);
  if (len > limits_.max_record_bytes - arena_used_) return refuse(AssemblerStatus::RecordTooLarge);
  // Every check passed: commit.
  if (len != 0) std::memcpy(arena_ + arena_used_, data, len);
  slot.present = true;
  slot.offset = arena_used_;
  slot.length = len;
  arena_used_ += len;
  received_ += 1;
  if (any_seen_ && index < highest_index_seen_) saturating_increment(&stats_.reordered);
  if (!any_seen_ || index > highest_index_seen_) highest_index_seen_ = index;
  any_seen_ = true;
  saturating_increment(&stats_.accepted);
  if (outcome != nullptr)
    *outcome = (received_ == total_) ? ChunkOutcome::AcceptedCompletes : ChunkOutcome::Accepted;
  return AssemblerStatus::Ok;
}

AssemblerStatus ChunkSequenceAssembler::missing(std::uint32_t* out, std::uint32_t cap,
                                                std::uint32_t* count) const noexcept {
  if (status_ != AssemblerStatus::Ok) return status_;
  if (count == nullptr || (out == nullptr && cap != 0)) return AssemblerStatus::InvalidArgument;
  if (!open_) return AssemblerStatus::NoRecord;
  std::uint32_t n = 0;
  for (std::uint32_t i = 0; i < total_; ++i) {
    if (slots_[i].present) continue;
    if (n < cap) out[n] = i;
    ++n;
  }
  *count = n;
  return AssemblerStatus::Ok;
}

AssemblerStatus ChunkSequenceAssembler::assemble(std::uint64_t record_id, void* out, std::size_t cap,
                                                 std::size_t* required) noexcept {
  if (status_ != AssemblerStatus::Ok) return refuse(status_);
  if (required == nullptr || (out == nullptr && cap != 0)) return refuse(AssemblerStatus::InvalidArgument);
  if (!open_) return refuse(AssemblerStatus::NoRecord);
  if (record_id != record_id_) return refuse(AssemblerStatus::WrongRecord);
  if (received_ != total_) return refuse(AssemblerStatus::Incomplete);
  *required = arena_used_;
  if (cap < arena_used_) return refuse(AssemblerStatus::BufferTooSmall);
  std::uint8_t* dst = static_cast<std::uint8_t*>(out);
  std::size_t at = 0;
  for (std::uint32_t i = 0; i < total_; ++i) {
    const Slot& s = slots_[i];
    if (s.length != 0) std::memcpy(dst + at, arena_ + s.offset, s.length);
    at += s.length;
  }
  saturating_increment(&stats_.records_assembled);
  reset_record();
  return AssemblerStatus::Ok;
}

AssemblerStatus ChunkSequenceAssembler::abandon() noexcept {
  if (status_ != AssemblerStatus::Ok) return status_;
  if (!open_) return AssemblerStatus::Ok;
  saturating_increment(&stats_.records_abandoned);
  reset_record();
  return AssemblerStatus::Ok;
}

}  // namespace mmrl_offline
